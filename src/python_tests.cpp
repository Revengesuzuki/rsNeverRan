// SPDX-License-Identifier: GPL-3.0-or-later
// Finds the test functions in the Python files of a project and what the runs of pytest did with them.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>

#include "pytest.h"
#include "python.h"

namespace rsnr {
namespace {

std::string baseName(const std::string& p) { return p.substr(p.rfind('/') + 1); }
std::string dirName(const std::string& p) { return p.substr(0, p.rfind('/') == p.npos ? 0 : p.rfind('/')); }
std::string joined(const std::string& dir, const std::string& p) { return dir.empty() ? p : dir + "/" + p; }
bool below(const std::string& p, const std::string& dir) { return dir.empty() || p == dir || startsWith(p, dir + "/"); }

std::string dotted(std::string p) {
    p.resize(p.size() - 3);  // .py
    std::replace(p.begin(), p.end(), '/', '.');
    return p;
}

// "a.b.c" -> a.b and c
std::pair<std::string, std::string> lastPart(const std::string& s) {
    const auto dot = s.rfind('.');
    return dot == s.npos ? std::pair<std::string, std::string>{"", s} : std::pair{s.substr(0, dot), s.substr(dot + 1)};
}

std::vector<std::string> parts(const std::string& s, char by) {
    std::vector<std::string> v;
    for (std::size_t from = 0; !s.empty() && from <= s.size();) {
        const auto end = std::min(s.find(by, from), s.size());
        v.push_back(s.substr(from, end - from));
        from = end + 1;
    }
    return v;
}

// fnmatch_ex() of pytest: a pattern without a slash is for the name alone, any other for the whole path. Directories
// above the source have no name here.
bool pathMatch(const std::string& pattern, const std::string& path) {
    return pattern.find('/') == pattern.npos ? fileNameMatch(pattern, baseName(path)) : fileNameMatch("*/" + pattern, "/././././" + path);
}

// A pattern of testpaths. A * stays inside one directory, and ** does not.
bool globFits(const std::vector<std::string>& pattern, const std::vector<std::string>& path, std::size_t p = 0, std::size_t i = 0) {
    for (; p < pattern.size(); ++p, ++i) {
        if (pattern[p] == "**") {
            for (; i <= path.size(); ++i) if (globFits(pattern, path, p + 1, i)) return true;
            return false;
        }
        if (i == path.size() || !fileNameMatch(pattern[p], path[i])) return false;
    }
    return i == path.size();
}

bool nameFits(const std::vector<std::string>& options, const std::string& name) {
    return std::any_of(options.begin(), options.end(), [&](const std::string& o) {
        return startsWith(name, o) || (o.find_first_of("*?[") != o.npos && fileNameMatch(o, name));
    });
}

// "pytest.mark.slow(1)" -> pytest.mark.slow
std::string called(const std::string& decorator) { return trim(std::string_view(decorator).substr(0, decorator.find('('))); }

// The strings in a conftest.py that may name something for collect_ignore, without what an f-string puts in front.
std::vector<std::string> stringsIn(const std::string& text) {
    std::vector<std::string> v;
    const bool globs = text.find("collect_ignore_glob") != text.npos;
    for (const auto& l : splitLines(text))
        for (std::size_t i = 0; (i = l.find_first_of("\"'", i)) != l.npos; ++i) {
            const auto end = l.find(l[i], i + 1);
            if (end == l.npos) break;
            std::string s = l.substr(i + 1, end - i - 1);
            s.erase(0, s.rfind('}') + 1);
            while (startsWith(s, "./") || startsWith(s, "/")) s.erase(0, s.find('/') + 1);
            while (endsWith(s, "/")) s.pop_back();
            if (!s.empty() && (globs || s.find('*') == s.npos)) v.push_back(std::move(s));
            i = end;
        }
    return v;
}

struct Def {
    std::vector<int> bases;      // classes, by their place in classes_
    bool unknownBase = false;    // one that is not in the source
    bool ran = false, skipped = false;
    std::string why;
    int replacedBy = -1;         // a later one in the same place with the same name
    int derived = 0;             // classes with this one as a base
};

struct Module {
    std::string file, hash;
    PythonFile py;
    std::vector<Def> defs;       // one for each name in py
    std::map<std::pair<int, std::string>, std::vector<int>> byName;  // class around it, name
    const PytestSettings* settings = nullptr;
    bool fits = false;           // its name fits python_files
    bool named = false;          // a result has the file, maybe only a doctest in it
    bool collected = false, broken = false, skipped = false;
    std::string why;
    std::string leftOut;         // the setting that leaves it out
};

struct Place { Module* module; int def; };
bool operator<(const Place& a, const Place& b) { return std::pair(a.module, a.def) < std::pair(b.module, b.def); }

class PythonTests {
public:
    PythonTests(const fs::path& source, const RecordOptions& options, Record& r) : source_(source), opt_(options), r_(r) {}

    void go() {
        if (!opt_.pytestRoot.empty()) {
            std::error_code ec;
            const fs::path dir = source_ / opt_.pytestRoot;
            if (!fs::is_directory(dir, ec)) throw CannotCheck("--rootdir " + opt_.pytestRoot + " names no directory in " + source_.string());
            root_ = relativeInside(dir, source_);
        }
        read();
        for (auto& [_, m] : modules_) { findReplaced(m); findBases(m); }
        for (auto& [_, m] : modules_) for (std::size_t i = 0; i < m.defs.size(); ++i) for (const int b : m.defs[i].bases) ++at(classes_[static_cast<std::size_t>(b)]).derived;
        for (const auto& p : opt_.pytest) match(p);
        for (auto& [_, m] : modules_) findSettings(m);
        for (auto& [_, m] : modules_) judge(m);
        r_.pytest = true;
    }

private:
    static const PythonName& name(const Place& p) { return p.module->py.names[static_cast<std::size_t>(p.def)]; }
    static Def& at(const Place& p) { return p.module->defs[static_cast<std::size_t>(p.def)]; }

    void read() {
        ScanOptions o = opt_.scan;
        o.leave = [](const fs::path& p) {
            const std::string n = p.filename().string();
            std::error_code ec;
            if (p.parent_path().filename() == "build" && (startsWith(n, "lib") || startsWith(n, "bdist"))) return true;  // copies that setuptools makes
            return startsWith(n, ".") || n == "__pycache__" || n == "node_modules" || n == "site-packages" || fs::exists(p / "pyvenv.cfg", ec);
        };
        const auto skipped = walkTree(source_, o, [](const fs::path& p) { return p.extension() == ".py"; }, [&](const fs::path& p, const std::string& rel) {
            const std::string text = readFile(p);
            Module& m = modules_[rel];
            m.file = rel;
            m.hash = textHash(text);
            m.py = readPython(text);
            m.defs.resize(m.py.names.size());
            for (std::size_t i = 0; i < m.py.names.size(); ++i) m.byName[{m.py.names[i].inside, m.py.names[i].name}].push_back(static_cast<int>(i));
            if (baseName(rel) == "conftest.py" && text.find("collect_ignore") != text.npos) ignoring_[dirName(rel)] = stringsIn(text);
        });
        for (const auto& d : skipped) if (std::find(r_.skippedDirs.begin(), r_.skippedDirs.end(), d) == r_.skippedDirs.end()) r_.skippedDirs.push_back(d);
        std::sort(r_.skippedDirs.begin(), r_.skippedDirs.end());
        for (auto& [file, m] : modules_) {
            const std::string b = baseName(file);
            byStem_[b == "__init__.py" ? baseName(dirName(file)) : b.substr(0, b.size() - 3)].push_back(&m);
            for (std::size_t i = 0; i < m.py.names.size(); ++i) if (m.py.names[i].isClass) {
                placeOf_[{&m, static_cast<int>(i)}] = static_cast<int>(classes_.size());
                classes_.push_back({&m, static_cast<int>(i)});
                byClass_[m.py.names[i].name].push_back({&m, static_cast<int>(i)});
            }
            // Every end of the path may be what pytest calls the file.
            for (std::size_t from = 0; from != file.npos;) {
                bySuffix_[dotted(file.substr(from))].push_back(&m);
                from = file.find('/', from);
                if (from != file.npos) ++from;
            }
        }
    }

    // The settings that pytest reads if it starts in this directory.
    const PytestSettings& settingsOf(const std::string& dir) {
        if (const auto it = settings_.find(dir); it != settings_.end()) return it->second;
        PytestSettings s;
        for (const char* n : {"pytest.toml", ".pytest.toml", "pytest.ini", ".pytest.ini", "pyproject.toml", "tox.ini", "setup.cfg"}) {
            std::error_code ec;
            const fs::path p = source_ / dir / n;
            if (!fs::is_regular_file(p, ec)) continue;
            PytestSettings here;
            here.file = joined(dir, n);
            here.dir = dir;
            if (readPytestSettings(n, readFile(p), here)) { s = here; break; }
        }
        if (s.file.empty() && !dir.empty()) s = settingsOf(dirName(dir));
        return settings_.emplace(dir, s).first->second;
    }

    // --- names -----------------------------------------------------------------

    void findReplaced(Module& m) {
        for (const auto& [_, same] : m.byName)
            for (std::size_t i = 0; i + 1 < same.size(); ++i) {
                const auto& name = m.py.names[static_cast<std::size_t>(same[i])];
                for (std::size_t k = i + 1; k < same.size(); ++k) {
                    const auto& later = m.py.names[static_cast<std::size_t>(same[k])];
                    if (later.nested) continue;
                    // class A(A):     @a.register     @overload
                    const bool uses = (later.isClass && mentions(later.bases, name.name))
                                      || std::any_of(later.marks.begin(), later.marks.end(), [&](const std::string& d) { return mentions(d, name.name); })
                                      || std::any_of(name.marks.begin(), name.marks.end(), [](const std::string& d) { return endsWith(called(d), "overload"); });
                    if (!uses) m.defs[static_cast<std::size_t>(same[i])].replacedBy = same[k];
                    break;
                }
            }
    }

    static bool mentions(const std::string& text, const std::string& name) {
        auto part = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; };
        for (std::size_t p = 0; (p = text.find(name, p)) != text.npos; p += name.size())
            if ((p == 0 || !part(text[p - 1])) && (p + name.size() == text.size() || !part(text[p + name.size()]))) return true;
        return false;
    }

    // What a name stands for in a file, at its end or at the line where a class begins. Follows imports,
    // without looking where Python would find the module. More than one place if there is an if around it.
    std::vector<Place> lookUp(Module& m, const std::string& name, bool classes, int line = 0) {
        Seen seen;
        std::set<Place> found;
        find(m, name, classes, line, seen, found);
        return {found.begin(), found.end()};
    }
    using Seen = std::set<std::pair<const Module*, std::string>>;
    bool find(Module& m, const std::string& name, bool classes, int line, Seen& seen, std::set<Place>& out) {
        if (!seen.insert({&m, name}).second) return false;
        struct Bound { int line, def; const PythonImport* import; bool sure; };
        std::vector<Bound> bound;
        if (const auto it = m.byName.find({-1, name}); it != m.byName.end())
            for (const int i : it->second) bound.push_back({m.py.names[static_cast<std::size_t>(i)].line, i, nullptr, !m.py.names[static_cast<std::size_t>(i)].nested});
        for (const auto& i : m.py.imports) if (!i.name.empty() && (i.as == name || i.name == "*")) bound.push_back({i.line, -1, &i, !i.nested && i.name != "*"});
        std::stable_sort(bound.begin(), bound.end(), [](const Bound& a, const Bound& b) { return a.line > b.line; });
        bool any = false;
        for (const auto& b : bound) {
            if (line > 0 && b.line >= line) continue;
            if (b.def >= 0) {
                const int deleted = m.py.names[static_cast<std::size_t>(b.def)].deleted;
                if (deleted > 0 && (line == 0 || deleted < line)) break;
                if (m.py.names[static_cast<std::size_t>(b.def)].isClass == classes) any = out.insert({&m, b.def}).second || any;
            } else for (Module* other : modulesNamed(b.import->module, m)) if (other != &m) any |= find(*other, b.import->name == "*" ? name : b.import->name, classes, 0, seen, out);
            if (b.sure || (b.import && b.import->name == "*" && !b.import->nested && any)) break;
        }
        return any;
    }

    // The files that "a.b", ".b" or ".." can mean in an import. Where Python would look is not known, so
    // of all files with the right name those count that fit the longest part of it.
    const std::vector<Module*>& modulesNamed(const std::string& name, const Module& from) {
        const auto [known, isNew] = imports_.try_emplace({dirName(from.file), name});
        auto& v = known->second;
        if (!isNew) return v;
        std::size_t dots = name.find_first_not_of('.');
        if (dots == name.npos) dots = name.size();
        std::string path = name.substr(dots);
        std::replace(path.begin(), path.end(), '.', '/');
        if (dots > 0) {
            std::string dir = dirName(from.file);
            for (std::size_t i = 1; i < dots; ++i) dir = dirName(dir);
            const std::string whole = path.empty() ? dir : joined(dir, path);
            for (const auto& f : {whole + ".py", joined(whole, "__init__.py")}) if (const auto it = modules_.find(f); it != modules_.end()) v.push_back(&it->second);
            if (!v.empty() || path.empty()) return v;
        }
        const auto it = byStem_.find(baseName(path));
        if (it == byStem_.end()) return v;
        std::size_t most = 0;
        for (Module* m : it->second) {
            std::string own = m->file.substr(0, m->file.size() - 3), want = path;
            if (baseName(own) == "__init__") own = dirName(own);
            std::size_t n = 0;
            for (; !own.empty() && !want.empty() && baseName(own) == baseName(want); own = dirName(own), want = dirName(want)) ++n;
            if (n > most) v.clear();
            if (n >= most) v.push_back(m);
            most = std::max(most, n);
        }
        return v;
    }

    void findBases(Module& m) {
        for (std::size_t c = 0; c < m.defs.size(); ++c) {
            const PythonName& n = m.py.names[c];
            if (!n.isClass) continue;
            int depth = 0;
            std::string word;
            std::vector<std::string> bases;
            for (const char ch : n.bases + ",") {
                if (ch == ',' && depth == 0) { bases.push_back(trim(word)); word.clear(); continue; }
                if (ch == '(' || ch == '[' || ch == '{') ++depth;
                if (depth == 0) word += ch;
                if (ch == ')' || ch == ']' || ch == '}') --depth;
            }
            for (const auto& b : bases) {
                if (b.empty() || b == "object" || b.find('=') != b.npos) continue;
                const auto [before, last] = lastPart(b);
                std::vector<Place> found;
                if (before.empty()) {
                    // A class in the same class, then one of the file or an import.
                    if (n.inside >= 0) if (const auto it = m.byName.find({n.inside, last}); it != m.byName.end()) for (const int i : it->second) if (m.py.names[static_cast<std::size_t>(i)].isClass && static_cast<std::size_t>(i) < c) found.push_back({&m, i});
                    if (found.empty()) found = lookUp(m, last, true, n.line);
                } else {
                    std::string where = before;
                    for (const auto& i : m.py.imports) if (i.as == before && i.name != "*") where = i.name.empty() ? i.module : i.module + (endsWith(i.module, ".") ? "" : ".") + i.name;
                    for (Module* other : modulesNamed(where, m)) if (other != &m) for (const auto& p : lookUp(*other, last, true)) found.push_back(p);
                    if (found.empty()) for (const auto& p : lookUp(m, lastPart(before).second, true, n.line)) if (const auto it = p.module->byName.find({p.def, last}); it != p.module->byName.end()) for (const int i : it->second) found.push_back({p.module, i});
                }
                // In doubt every class with that name.
                if (found.empty()) if (const auto it = byClass_.find(last); it != byClass_.end()) for (const auto& p : it->second) if (p.module != &m || p.def != static_cast<int>(c)) found.push_back(p);
                if (found.empty() && !endsWith(last, "TestCase")) m.defs[c].unknownBase = true;
                for (const auto& p : found) if (name(p).isClass) m.defs[c].bases.push_back(placeOf_.at(p));
            }
        }
    }

    // Asks a class and those above it.
    bool any(const Place& p, const std::function<bool(const Place&)>& yes, std::set<Place> seen = {}) {
        std::vector<Place> todo{p};
        while (!todo.empty()) {
            const Place now = todo.back();
            todo.pop_back();
            if (!seen.insert(now).second) continue;
            if (yes(now)) return true;
            for (const int b : at(now).bases) todo.push_back(classes_[static_cast<std::size_t>(b)]);
        }
        return false;
    }
    bool isUnittest(const Place& c) {
        const auto [it, isNew] = unittest_.try_emplace(c, false);
        if (isNew) {
            const bool yes = any(c, [](const Place& p) {
                std::string word;
                for (const char ch : name(p).bases + ",") {
                    if (ch != ',' && ch != '(' && ch != ' ') { word += ch; continue; }
                    if (endsWith(word, "TestCase")) return true;
                    word.clear();
                }
                return false;
            });
            unittest_[c] = yes;
            return yes;
        }
        return it->second;
    }

    // --- results ---------------------------------------------------------------

    struct Wanted {  // tests/test_a.py::TestB::test_c, taken apart
        Module* module = nullptr;
        std::vector<std::string> classes;
        std::string root;
    };

    // Every way to read "tests.test_a.TestB".
    std::vector<Wanted> readings(const std::string& classname) {
        std::vector<Wanted> v;
        for (std::size_t end = classname.size();;) {
            if (const auto it = bySuffix_.find(classname.substr(0, end)); it != bySuffix_.end())
                for (Module* m : it->second) {
                    const std::size_t used = end + 3;
                    v.push_back({m, end == classname.size() ? std::vector<std::string>{} : parts(classname.substr(end + 1), '.'), used >= m->file.size() ? "" : m->file.substr(0, m->file.size() - used - 1)});
                }
            if (end == 0) break;
            end = classname.rfind('.', end - 1);
            if (end == classname.npos) break;
        }
        return v;
    }

    std::vector<Place> classesOf(const Wanted& w) {
        std::vector<Place> now;
        for (std::size_t i = 0; i < w.classes.size(); ++i) {
            if (i == 0) { now = lookUp(*w.module, w.classes[0], true); continue; }
            std::vector<Place> next;
            for (const auto& p : now) { std::set<Place> seen; inside(p, w.classes[i], true, next, seen); }
            now = std::move(next);
        }
        return now;
    }

    // A class or function in a class or, if it is not there, in the first base that has it.
    bool inside(const Place& c, const std::string& what, bool classes, std::vector<Place>& out, std::set<Place>& seen) {
        if (!seen.insert(c).second) return false;
        bool found = false;
        if (const auto it = c.module->byName.find({c.def, what}); it != c.module->byName.end())
            for (const int i : it->second)
                if (c.module->defs[static_cast<std::size_t>(i)].replacedBy < 0) {
                    found = true;
                    if (c.module->py.names[static_cast<std::size_t>(i)].isClass == classes) out.push_back({c.module, i});
                }
        // A name can stand for several classes, so all bases that have it get the result.
        if (!found) for (const int b : at(c).bases) found |= inside(classes_[static_cast<std::size_t>(b)], what, classes, out, seen);
        return found;
    }

    std::vector<Place> functions(const Wanted& w, const std::string& function) {
        if (w.classes.empty()) return lookUp(*w.module, function, false);
        std::vector<Place> v;
        for (const auto& c : classesOf(w)) { std::set<Place> seen; inside(c, function, false, v, seen); }
        return v;
    }

    static std::string functionOf(const PytestResult& t) { return t.name.substr(0, t.name.find('[')); }

    void match(const fs::path& file) {
        std::vector<PytestResult> results;
        try {
            results = readPytestResults(readFile(file));
        } catch (const CannotCheck&) {
            throw;
        } catch (const std::runtime_error& e) {
            throw CannotCheck(file.string() + " " + e.what());
        }
        if (results.empty()) throw CannotCheck(file.string() + " has no test in it, so pytest ran none");

        // Which directory are the names relative to? The one that explains most of them.
        std::map<std::string, std::size_t> score;
        std::set<std::pair<std::string, std::string>> seen;
        std::map<std::string, std::vector<Wanted>> ways;
        for (const auto& t : results) {
            const std::string where = t.classname.empty() ? t.name : t.classname;
            auto [it, isNew] = ways.try_emplace(where);
            if (isNew) it->second = readings(where);
            if (!seen.insert({t.classname, functionOf(t)}).second) continue;
            std::set<std::string> roots;
            for (const auto& w : it->second) if (t.classname.empty() ? w.classes.empty() : !functions(w, functionOf(t)).empty()) roots.insert(w.root);
            for (const auto& r : roots) ++score[r];
        }
        std::string root = root_;
        if (opt_.pytestRoot.empty()) {
            std::size_t most = 0;
            for (const auto& [_, n] : score) most = std::max(most, n);
            std::vector<std::string> best;
            for (const auto& [d, n] : score) if (n == most) best.push_back(d);
            if (!best.empty()) root = best[0];  // the shortest comes first if one is inside the other
            for (const auto& d : best)
                if (!below(d, root)) throw CannotCheck("the tests in " + file.string() + " fit " + best[0] + " as well as " + d + ". Name the directory pytest ran in with --rootdir");
                else if (d != root) r_.notes.push_back("the tests in " + file.string() + " fit " + d + " as well as " + (root.empty() ? "the top directory" : root) + ", which was taken. If that is wrong, use --rootdir " + d);
        }
        roots_.insert(root);

        std::size_t known = 0, unknown = 0;
        bool ran = false;
        std::string broken;
        std::string example;
        for (const auto& t : results) {
            const std::string where = t.classname.empty() ? t.name : t.classname;
            std::vector<Wanted> fit;
            for (const auto& w : ways[where]) if (w.root == root) fit.push_back(w);
            if (fit.empty() && opt_.pytestRoot.empty()) {  // installed in site-packages, or with --junitprefix
                for (std::size_t dot = where.find('.'); dot != where.npos && fit.empty(); dot = where.find('.', dot + 1))
                    for (auto& w : readings(where.substr(dot + 1))) if (t.classname.empty() ? w.classes.empty() : !functions(w, functionOf(t)).empty()) fit.push_back(std::move(w));
            }
            bool found = false;
            for (const auto& w : fit) {
                if (t.classname.empty()) {  // about the whole file
                    if (!w.classes.empty() || (!t.skipped && !t.broken)) continue;
                    w.module->skipped |= t.skipped;
                    w.module->broken |= t.broken;
                    if (t.broken) broken = w.module->file;
                    if (w.module->why.empty()) w.module->why = t.why;
                    w.module->collected = found = true;
                    continue;
                }
                const auto tests = functions(w, functionOf(t));
                for (const auto& p : tests) {
                    found = ran = true;
                    if (t.skipped) {
                        if (!at(p).skipped) at(p).why = t.why;
                        at(p).skipped = true;
                    } else at(p).ran = true;
                }
                w.module->collected |= !tests.empty();
            }
            // Of "tests.test_a" the first reading is tests/test_a.py, and the last a class in tests.py.
            if (!found && !fit.empty() && !t.classname.empty()) fit.front().module->named = true;
            ++(found ? known : unknown);
            if (!found && example.empty()) example = where + (t.classname.empty() ? "" : "::" + t.name);
        }
        if (known == 0) throw CannotCheck("none of the " + std::to_string(results.size()) + " tests in " + file.string() + " is in " + source_.string() + ". The first is " + example + ". Is that the right --source?");
        if (!ran && !broken.empty())  // pytest stops before the first test if it cannot import a file, unless it is told to go on
            throw CannotCheck("pytest could not import " + broken + " and ran no test. The error is in " + file.string());
        if (unknown) r_.notes.push_back(std::to_string(unknown) + " of " + std::to_string(results.size()) + " results in " + file.string() + " belong to no test function in the source, for example " + example);
    }

    // --- verdict ---------------------------------------------------------------

    void findSettings(Module& m) {
        // Below the directory where pytest ran its settings count, elsewhere those that are nearest.
        std::string dir = dirName(m.file);
        std::size_t longest = 0;
        for (const auto& r : roots_) if (below(m.file, r) && r.size() >= longest) { dir = r; longest = r.size(); }
        m.settings = &settingsOf(dir);
        m.fits = std::any_of(m.settings->files.begin(), m.settings->files.end(), [&](const std::string& p) { return pathMatch(p, m.file); });
        m.collected |= m.named && m.fits;
        if (!m.collected) m.leftOut = whatLeavesOut(m);
    }

    std::string whatLeavesOut(const Module& m) {
        const PytestSettings& s = *m.settings;
        const std::string in = " in " + s.file;
        for (const auto& [dir, strings] : ignoring_)
            if (below(m.file, dir))
                for (std::string p = m.file; below(p, dir) && p != dir; p = dirName(p))
                    // "lib/a.py", or only the end of it behind a variable. One with a * is for collect_ignore_glob.
                    if (std::any_of(strings.begin(), strings.end(), [&, d = dir](const std::string& s) { return p == s || endsWith(p, "/" + s) || (s.find('*') != s.npos && fileNameMatch(joined(d, s), p)); }))
                        return "collect_ignore in " + joined(dir, "conftest.py") + " names " + p;
        const std::string inside = s.dir.empty() || !below(m.file, s.dir) ? m.file : m.file.substr(s.dir.size() + 1);
        enum class As { Path, Glob, Anything };
        auto isBelow = [&](std::string pattern, As as) {
            while (startsWith(pattern, "./")) pattern.erase(0, 2);
            while (endsWith(pattern, "/")) pattern.pop_back();
            if (pattern.empty() || pattern == ".") return true;
            for (std::string p = inside; !p.empty(); p = dirName(p)) if (p == pattern || (as == As::Glob && globFits(parts(pattern, '/'), parts(p, '/'))) || (as == As::Anything && fileNameMatch(pattern, p))) return true;
            return false;
        };
        for (std::size_t i = 0; i < s.options.size(); ++i) {
            const auto eq = s.options[i].find('=');
            const std::string option = s.options[i].substr(0, eq);
            if (option != "--ignore" && option != "--ignore-glob") continue;
            const std::string value = eq != s.options[i].npos ? s.options[i].substr(eq + 1) : i + 1 < s.options.size() ? s.options[i + 1] : "";
            if (!value.empty() && isBelow(value, option == "--ignore" ? As::Path : As::Anything)) return "addopts" + in + " has " + option + "=" + value;
        }
        for (std::string d = dirName(inside); !d.empty(); d = dirName(d))
            for (const auto& p : s.norecurse) if (pathMatch(p, d)) return "norecursedirs " + (s.file.empty() ? "of pytest" : in.substr(1)) + " has " + p;
        if (!s.testpaths.empty() && std::none_of(s.testpaths.begin(), s.testpaths.end(), [&](const std::string& p) { return isBelow(p, As::Glob); })) {
            std::string all;
            for (const auto& p : s.testpaths) all += " " + p;
            return "testpaths" + in + " has only" + all;
        }
        return "";
    }

    bool isTest(const Module& m, int i) {
        const PythonName& n = m.py.names[static_cast<std::size_t>(i)];
        if (n.isClass) return false;
        for (const auto& d : n.marks) if (const std::string c = lastPart(called(d)).second; c == "fixture" || c == "property" || c == "cached_property" || c == "setter" || c == "yield_fixture") return false;
        return nameFits(m.settings->functions, n.name) || (n.inside >= 0 && startsWith(n.name, "test") && isUnittest({const_cast<Module*>(&m), n.inside}));
    }

    // The first base that says something about __test__, if it says False.
    std::optional<Place> offBy(const Place& p, std::set<Place>& seen, bool& said) {
        for (const int b : at(p).bases) {
            const Place base = classes_[static_cast<std::size_t>(b)];
            if (said || !seen.insert(base).second) continue;
            said = name(base).off || name(base).on;
            if (said) return name(base).off ? std::optional(base) : std::nullopt;
            if (const auto by = offBy(base, seen, said)) return by;
        }
        return std::nullopt;
    }
    std::string takesOff(const Place& p) {
        if (name(p).off || name(p).on) return "";
        std::set<Place> seen{p};
        bool said = false;
        const auto by = offBy(p, seen, said);
        return by ? "class " + name(p).name + " takes __test__ = False from " + name(*by).name + (by->module == p.module ? "" : " in " + by->module->file) + ", so pytest does not collect it" : "";
    }

    // Why pytest does not collect a class. Empty: it does.
    std::string refused(const Module& m, int c) {
        const Place p{const_cast<Module*>(&m), c};
        const PythonName& n = name(p);
        const std::string other = refusedOtherwise(p, m, n);
        return other.empty() ? takesOff(p) : other;
    }
    std::string refusedOtherwise(const Place& p, const Module& m, const PythonName& n) {
        if (isUnittest(p) || any(p, [](const Place& q) { return at(q).unknownBase; })) return "";
        if (!nameFits(m.settings->classes, n.name)) {
            std::string all;
            for (const auto& x : m.settings->classes) all += (all.empty() ? "" : ", ") + (x.find_first_of("*?[") == x.npos ? x + "*" : x);
            return "pytest collects " + (all.empty() ? "only" : all + " and") + " children of unittest.TestCase, not a class named " + n.name;
        }
        std::string made;
        any(p, [&](const Place& q) {
            for (const char* f : {"__init__", "__new__"}) if (q.module->byName.count({q.def, f})) { made = std::string(f) + "()"; return true; }
            for (const auto& d : name(q).marks) {
                const auto [where, what] = lastPart(called(d));
                if ((what == "dataclass" || where == "attr" || where == "attrs") && d.find("init=False") == d.npos) { made = "__init__() from @" + called(d); return true; }
            }
            return false;
        });
        return made.empty() ? "" : "class " + n.name + " has " + made + ", so pytest does not collect it";
    }

    // The classes below this one.
    std::vector<Place> children(const Module& m, int c) {
        const int self = placeOf_.at({const_cast<Module*>(&m), c});
        std::vector<Place> v;
        if (derivedOf_.empty()) for (std::size_t i = 0; i < classes_.size(); ++i) for (const int b : at(classes_[i]).bases) derivedOf_[b].push_back(static_cast<int>(i));
        std::vector<int> todo{self};
        std::set<int> seen;
        while (!todo.empty()) {
            const int now = todo.back();
            todo.pop_back();
            if (!seen.insert(now).second) continue;
            if (now != self) v.push_back(classes_[static_cast<std::size_t>(now)]);
            for (const int d : derivedOf_[now]) todo.push_back(d);
        }
        return v;
    }

    static std::string marksOf(const Module& m, int i) {
        std::set<std::string> v;
        auto add = [&](const std::vector<std::string>& marks) {
            for (const auto& d : marks) {
                const auto [where, what] = lastPart(called(d));
                static const std::set<std::string> common{"parametrize", "usefixtures", "filterwarnings", "xfail", "skip", "skipif", "asyncio"};
                if (lastPart(where).second == "mark" && !common.count(what)) v.insert(what);
            }
        };
        for (; i >= 0; i = m.py.names[static_cast<std::size_t>(i)].inside) add(m.py.names[static_cast<std::size_t>(i)].marks);
        add(m.py.marks);
        std::string s;
        for (const auto& x : v) s += (s.empty() ? "" : ", ") + x;
        return s;
    }

    static std::string names(const std::vector<std::string>& v) {
        std::string s;
        for (const auto& x : v) s += (s.empty() ? "" : " ") + x;
        return s;
    }

    static std::string because(const Module& m, const std::string& marks, const std::string& otherwise) {
        if (marks.empty()) return otherwise;
        const auto& all = m.settings->options;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (startsWith(all[i], "-m") && all[i].size() + (i + 1 < all.size()) > 2) return "marked " + marks + ", and addopts in " + m.settings->file + " has -m \"" + (all[i].size() > 2 ? all[i].substr(all[i][2] == '=' ? 3 : 2) : all[i + 1]) + "\"";
        return "marked " + marks + ", and " + otherwise;
    }

    void judge(Module& m) {
        bool noted = false;
        for (std::size_t k = 0; k < m.defs.size(); ++k) {
            const int i = static_cast<int>(k);
            const PythonName& n = m.py.names[k];
            const Def& d = m.defs[k];
            if (!isTest(m, i)) continue;
            RecordedTest t;
            t.file = m.file;
            t.line = n.line;
            t.framework = Framework::Pytest;
            t.name = n.name;
            bool off = n.off || m.py.off, deleted = n.deleted > 0;
            int replaced = d.replacedBy;
            std::string no;
            int derived = 0, derivedOutside = 0;  // children of the class, and of those around it
            for (int c = n.inside; c >= 0; c = m.py.names[static_cast<std::size_t>(c)].inside) {
                const auto& cls = m.py.names[static_cast<std::size_t>(c)];
                t.name = cls.name + "::" + t.name;
                off |= cls.off;
                deleted |= cls.deleted > 0;
                if (replaced < 0) replaced = m.defs[static_cast<std::size_t>(c)].replacedBy;
                if (no.empty()) no = refused(m, c);
                (c == n.inside ? derived : derivedOutside) += m.defs[static_cast<std::size_t>(c)].derived;
            }
            const std::string marks = marksOf(m, i);
            const bool abstract = derived + derivedOutside > 0 && (off || deleted || !no.empty() || !m.fits);
            // It is a test all the same if a class that pytest collects has it from here.
            const Module* heir = nullptr;
            const std::vector<Place> below = abstract && !d.ran && !d.skipped ? children(m, n.inside) : std::vector<Place>{};
            auto rank = [](const Module& x) { return x.skipped ? 1 : x.collected ? 3 : x.leftOut.empty() ? 2 : 0; };
            std::string lost;  // why no child is collected that would have it
            for (const auto& p : below) {
                std::vector<Place> own;
                std::set<Place> seen;
                inside(p, n.name, false, own, seen);
                if (own.empty() || own.front().module != &m || own.front().def != i) continue;  // it has another one
                if (!p.module->fits || p.module->py.off || name(p).off || name(p).deleted != 0 || !refusedOtherwise(p, *p.module, name(p)).empty()) continue;
                if (const std::string why = takesOff(p); !why.empty()) lost = why;
                else if (!heir || rank(*p.module) > rank(*heir)) heir = p.module;
            }
            // Another class has a function of its own in the place of this one, which is abstract then.
            const bool placeholder = !heir && std::any_of(below.begin(), below.end(), [&](const Place& p) { return p.module->byName.count({p.def, n.name}) > 0; });
            if (d.ran) { t.state = State::Runs; t.evidence = "in the results of pytest"; }
            else if (d.skipped) { t.state = State::Skipped; t.evidence = "pytest skipped it" + (d.why.empty() ? "" : ": " + d.why); }
            else if (placeholder) t.state = State::OtherName;
            else if (heir && !n.off && replaced < 0 && heir->skipped) { t.state = State::Skipped; t.evidence = "pytest skipped the whole file " + heir->file + (heir->why.empty() ? "" : ": " + heir->why); }
            else if (heir && !n.off && replaced < 0) {
                t.state = heir->collected ? State::NotSelected : heir->leftOut.empty() ? State::NotRead : State::LeftOut;
                t.evidence = heir->collected ? "a class in " + heir->file + " has it from here, but no result has it" : heir->leftOut.empty() ? "a class in " + heir->file + " has it from here, and no result names a test of that file" : heir->leftOut;
            } else if (!lost.empty() && !n.off && replaced < 0) { t.state = State::NoClass; t.evidence = lost; }
            else if (!m.fits && !m.collected) {
                t.state = State::OtherName;
                if (no.empty() && !noted && !isImported(m) && besideTests(m)) { t.evidence = names(m.settings->files); noted = true; }
            } else if (off || deleted) { t.state = State::Off; t.evidence = "it has __test__ = False or is deleted again"; }
            else if (!m.leftOut.empty()) { t.state = State::LeftOut; t.evidence = m.leftOut; }
            else if (replaced >= 0) { t.state = State::Replaced; t.evidence = "line " + std::to_string(m.py.names[static_cast<std::size_t>(replaced)].line) + " defines " + m.py.names[static_cast<std::size_t>(replaced)].name + " again"; }
            else if (!no.empty() && derivedOutside == 0) { t.state = State::NoClass; t.evidence = no; }
            else if (m.skipped) { t.state = State::Skipped; t.evidence = "pytest skipped the whole file" + (m.why.empty() ? "" : ": " + m.why); }
            else if (m.collected) {
                t.state = State::NotSelected;
                t.evidence = m.broken ? "pytest could not import the file" : because(m, marks, "other tests of the file are in the results");
            } else { t.state = State::NotRead; t.evidence = because(m, marks, "no result names a test of this file"); }
            r_.tests.push_back(std::move(t));
            r_.hashes[m.file] = m.hash;
        }
    }

    bool isImported(const Module& m) {
        if (imported_.empty())
            for (const auto& [_, x] : modules_)
                for (const auto& i : x.py.imports) { imported_.insert(lastPart(i.module).second); imported_.insert(i.name); }
        return imported_.count(lastPart(dotted(m.file)).second) > 0;
    }
    bool besideTests(const Module& m) {
        if (withTests_.empty()) for (const auto& [file, x] : modules_) if (x.collected) withTests_.insert(dirName(file));
        return withTests_.count(dirName(m.file)) > 0;
    }

    fs::path source_;
    const RecordOptions& opt_;
    Record& r_;
    std::map<std::string, Module> modules_;
    std::map<std::string, std::vector<Module*>> byStem_, bySuffix_;
    std::map<std::string, std::vector<Place>> byClass_;
    std::vector<Place> classes_;
    std::map<Place, int> placeOf_;
    std::map<Place, bool> unittest_;
    std::map<int, std::vector<int>> derivedOf_;
    std::map<std::string, PytestSettings> settings_;
    std::map<std::string, std::vector<std::string>> ignoring_;  // directory -> the strings in its conftest.py, if that has a collect_ignore
    std::string root_;  // of --rootdir
    std::set<std::string> roots_, imported_, withTests_;
    std::map<std::pair<std::string, std::string>, std::vector<Module*>> imports_;  // what modulesNamed() found, by directory
};

}  // namespace

void recordPytest(const fs::path& source, const RecordOptions& options, Record& r) { PythonTests(source, options, r).go(); }

}  // namespace rsnr
