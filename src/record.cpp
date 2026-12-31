// SPDX-License-Identifier: GPL-3.0-or-later
#include "record.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>

#include "buildfiles.h"
#include "buildsystem.h"
#include "coverage.h"
#include "pytest.h"
#include "results.h"
#include "version.h"

namespace rsnr {
namespace {

struct Listed {  // one test as a binary reports it
    Framework framework = Framework::Unknown;
    std::string name;
    std::string file;
    int line = 0;
    std::string where;  // Catch2 v2: "path:line" with other words around it and no spaces
    bool off = false;
    bool inSource = false;  // a test in the source was found for it
    bool inCTest = false;
    bool offInCTest = false;
    bool ran = false;          // started by an entry, and no log says that it skipped itself
    std::string skipped;       // what the log says otherwise
};

struct BoostUnit {  // a case or a suite of Boost.Test, in the order of the program
    std::string name;                // a/b
    std::size_t parent = 0;          // where it is in the list. The first one is the program itself
    std::vector<std::size_t> needs;  // what has to pass first
};

struct Binary {
    std::string path;  // relative to the build directory
    bool gtest = false;
    bool catch2 = false;
    bool doctest = false;
    bool boost = false;
    std::string error;  // why it could not be listed
    std::string step;   // the custom target or command that starts it, if CTest does not
    std::vector<std::string> empty;  // the filters in CTest that select nothing
    std::optional<bool> knowsCommas;  // doctest: does it read \, in a filter as a comma?
    std::optional<bool> knowsEscapes;  // Catch2: does it read a backslash in a spec? 2.9.2 does not.
    std::vector<Listed> tests;
    std::vector<BoostUnit> units;
};

struct Object {
    std::vector<std::string> reads;  // files inside the source tree
    bool readsGtest = false;
    bool readsCatch = false;
    bool readsDoctest = false;
    std::set<std::string> precompiled;  // directories of the precompiled headers it uses
    std::set<Framework> forced;         // frameworks in those headers
};

struct CTestEntry {
    std::string name;
    std::vector<std::string> command;
    Environment env;
    std::string cwd;
    bool disabled = false;
};

std::string cacheValue(const std::string& cache, const std::string& key) {
    for (const auto& l : splitLines(cache))
        if (startsWith(l, key + ":"))
            if (auto e = l.find('='); e != l.npos) return l.substr(e + 1);
    return "";
}

// Writes the directories of --exclude and --include as scanTree() spells them.
void nameInSource(const fs::path& source, ScanOptions& scan, std::vector<std::string>& notes) {
    for (auto* dirs : {&scan.exclude, &scan.include})
        for (auto& dir : *dirs) {
#ifdef _WIN32
            const bool exact = false;  // it may be written in another case
#else
            const bool exact = fs::path(dir).is_relative();
#endif
            std::error_code ec;
            if (!fs::is_directory(source / dir, ec) || (!exact && relativeInside(source / dir, source).empty())) notes.push_back((dirs == &scan.exclude ? "--exclude " : "--include ") + dir + " names no directory in " + source.string() + ", so it changes nothing");
            else if (!exact) dir = relativeInside(source / dir, source);
        }
}

std::string unescapeXml(std::string s) {
    static const std::pair<const char*, const char*> map[] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
    for (auto [from, to] : map)
        for (std::size_t p = 0; (p = s.find(from, p)) != s.npos; ++p) s.replace(p, std::string(from).size(), to);
    return s;
}

std::string between(const std::string& s, std::size_t from, std::size_t to, const std::string& tag) {
    auto a = s.find("<" + tag + ">", from);
    if (a == s.npos || a >= to) return "";
    a += tag.size() + 2;
    auto b = s.find("</" + tag + ">", a);
    return b == s.npos || b > to ? "" : s.substr(a, b - a);
}

std::string noBackslash(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), '\\'), s.end());
    return s;
}

// a/b/c.cpp: a/b and a. The root counts only for a file that is right in it.
std::vector<std::string> directoriesOf(const std::string& file) {
    std::vector<std::string> v;
    for (auto slash = file.rfind('/'); slash != file.npos && slash > 0; slash = file.rfind('/', slash - 1)) v.push_back(file.substr(0, slash));
    if (v.empty()) v.emplace_back();
    return v;
}

// One entry of CTest's ENVIRONMENT_MODIFICATION, "NAME=operation:value".
// before: what ENVIRONMENT says.
void modify(Environment& env, const std::string& entry, const Environment& before = {}) {
#ifdef _WIN32
    const std::string sep = ";";
#else
    const std::string sep = ":";
#endif
    const auto e = entry.find('='), c = entry.find(':', e == entry.npos ? 0 : e);
    if (e == entry.npos || c == entry.npos) return;
    const std::string name = entry.substr(0, e), op = entry.substr(e + 1, c - e - 1), value = entry.substr(c + 1);
    std::optional<std::string> now;
    if (const char* v = std::getenv(name.c_str())) now = v;
    for (const auto& [k, v] : env) if (k == name) now = v;
    const std::string old = now.value_or("");
    if (op == "set") now = value;
    else if (op == "unset") now.reset();
    else if (op == "reset") {
        now.reset();
        if (const char* v = std::getenv(name.c_str())) now = v;
        for (const auto& [k, v] : before) if (k == name) now = v;
    }
    else if (op == "string_append") now = old + value;
    else if (op == "string_prepend") now = value + old;
    else if (op == "path_list_append") now = old.empty() ? value : old + sep + value;
    else if (op == "path_list_prepend") now = old.empty() ? value : value + sep + old;
    else if (op == "cmake_list_append") now = old.empty() ? value : old + ";" + value;
    else if (op == "cmake_list_prepend") now = old.empty() ? value : value + ";" + old;
    else return;
    env.emplace_back(name, now);
}

// "env A=1 --unset=B prog" and "cmake -E env ... prog": the changes before word number end.
void readWrappers(const std::vector<std::string>& words, std::size_t end, Environment& env) {
    for (std::size_t i = 0; i < end; ++i) {
        const std::string own = fs::path(slashes(words[i])).stem().string();
        const bool cmake = own == "cmake" && i + 2 < end && words[i + 1] == "-E" && words[i + 2] == "env";
        if (!cmake && own != "env") continue;
        for (i += cmake ? 3 : 1; i < end; ++i) {
            const std::string& w = words[i];
            const auto eq = w.find('=');
            if (startsWith(w, "--unset=")) env.emplace_back(w.substr(8), std::nullopt);
            else if (cmake && w == "--modify" && i + 1 < end) modify(env, words[++i]);
            else if (!cmake && (w == "-u" || w == "--unset") && i + 1 < end) env.emplace_back(words[++i], std::nullopt);
            else if (!cmake && (w == "-C" || w == "--chdir")) ++i;
            else if (startsWith(w, "-")) continue;
            else if (eq != w.npos && eq > 0) env.emplace_back(w.substr(0, eq), w.substr(eq + 1));
            else break;
        }
        --i;  // this word may be a wrapper too
    }
}

// The commands in a script for a shell, as words. "" stands for a word that only the shell knows.
std::vector<std::vector<std::string>> shellCommands(const std::string& s) {
    std::vector<std::vector<std::string>> all(1);
    std::string word;
    bool any = false, unknown = false, file = false;  // the word: is there one, has it a variable, is it that of a redirection
    auto endWord = [&] {
        if (any && !file) all.back().push_back(unknown ? "" : word);
        if (any) file = false;
        word.clear();
        any = unknown = false;
    };
    char quote = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == quote) { quote = 0; continue; }
        if (quote != '\'' && (c == '$' || c == '`')) unknown = any = true;
        if (quote) {
            if (quote == '"' && c == '\\' && i + 1 < s.size() && std::string_view("\"\\$`").find(s[i + 1]) != std::string_view::npos) word += s[++i];
            else word += c;
        } else if (c == '"' || c == '\'') { quote = c; any = true; }
        else if (c == '\\' && i + 1 < s.size()) { if (s[++i] != '\n') { word += s[i]; any = true; } }
        else if (c == ' ' || c == '\t' || c == '\r') endWord();
        else if (c == '>' || c == '<') {  // 2> file, >> file, 2>&1
            if (word.find_first_not_of("0123456789") == word.npos) { word.clear(); any = false; }
            endWord();
            while (i + 1 < s.size() && std::string_view("<>&").find(s[i + 1]) != std::string_view::npos) ++i;
            file = true;
        } else if (std::string_view("&|;()\n").find(c) != std::string_view::npos) {
            endWord();
            file = false;
            if (!all.back().empty()) all.emplace_back();
        } else { word += c; any = true; }
    }
    endWord();
    return all;
}

// ctest empties the log of the last test run, even if it only lists the tests. Without a log it makes the directories.
class KeptLog {
public:
    explicit KeptLog(const fs::path& build) : log_(build / "Testing/Temporary/LastTest.log"), aside_(build / "Testing/Temporary/LastTest.log.rsneverran") {
        std::error_code ec;
        for (const fs::path& d : {build / "Testing/Temporary", build / "Testing"}) if (!fs::exists(d, ec)) new_.push_back(d);
        there_ = fs::exists(log_, ec);
        // An earlier call may have been stopped before it could put the log back. Then this one is only that of a list.
        const bool left = fs::exists(aside_, ec) && (!there_ || readFile(log_).find(" Testing: ") == std::string::npos);
        ec.clear();
        if (there_ && !left) fs::rename(log_, aside_, ec);
        there_ |= left;
        if (ec) throw CannotCheck("cannot put " + log_.string() + " aside: " + ec.message());
    }
    ~KeptLog() {
        std::error_code ec;
        fs::remove(fs::path(log_) += ".tmp", ec);  // if ctest was stopped
        if (there_) fs::rename(aside_, log_, ec);
        else fs::remove(log_, ec);
        for (const auto& d : new_) fs::remove(d, ec);  // only if it is empty
    }
    KeptLog(const KeptLog&) = delete;
    KeptLog& operator=(const KeptLog&) = delete;

private:
    Pending pending_;
    fs::path log_, aside_;
    std::vector<fs::path> new_;  // directories that ctest will make
    bool there_ = false;
};

class Recorder {
public:
    explicit Recorder(RecordOptions o) : opt_(std::move(o)) {}

    const fs::path& source() const { return source_; }
    const ScanOptions& scan() const { return opt_.scan; }

    Record go() {
        openBuild();
        builder_->requireFinished({});
        opt_.scan.skip = build_;
        nameInSource(source_, opt_.scan, notes_);
        tree_ = scanTree(source_, opt_.scan);
        readGraph();
        readCTest();
        for (const auto& l : opt_.logs) if (!readLog(l)) throw CannotCheck(l.string() + " has no test run of CTest in it");
        for (auto& b : binaries_) list(b);
        for (const auto& d : opt_.direct) {
            std::string all;
            int n = 0;
            for (const auto& b : binaries_) if (isDirect(d, b)) { ++n; all += " " + b.path; }
            if (n > 1) notes_.push_back("--direct " + d + " names several programs:" + all + ". If CI does not start all of them, name one with its path");
        }

        Record r;
        r.job = opt_.job;
        r.system = system_;
        r.usesCTest = !ctest_.empty();
        r.hasLog = !logs_.empty();
        r.skippedDirs = tree_.skippedDirs;
        r.targets.assign(targets_.begin(), targets_.end());
        r.cmakeFiles = cmakeFiles_;
        r.addedOutside = addedOutside_;
        for (const auto& [name, f] : tree_.files) {
            if (f.tests.empty()) continue;
            r.hashes[name] = f.hash;
            for (const auto& t : f.tests) r.tests.push_back(judge(t));
        }
        readChecks(r);
        nameUnseen();
        if (ctest_.empty() && !usesTesting()) notes_.push_back("CTest lists no tests in this build, so the CTest check was skipped");
        for (const auto& n : notes_)
            if (std::find(r.notes.begin(), r.notes.end(), n) == r.notes.end()) r.notes.push_back(n);
        return r;
    }

private:
    void openBuild() {
        std::error_code ec;
        build_ = fs::canonical(opt_.build, ec);
        if (ec) throw CannotCheck("no build directory at " + opt_.build.string());
        if (!fs::exists(build_ / "CMakeCache.txt")) throw CannotCheck(build_.string() + " has no CMakeCache.txt; only CMake builds can be recorded");
        const std::string cache = readFile(build_ / "CMakeCache.txt");
        source_ = fs::canonical(opt_.source.empty() ? fs::path(cacheValue(cache, "CMAKE_HOME_DIRECTORY")) : opt_.source, ec);
        if (ec) throw CannotCheck("source directory not found");
        if (const fs::path top = fs::canonical(cacheValue(cache, "CMAKE_HOME_DIRECTORY"), ec); !ec && !relativeInside(source_, top).empty())
            notes_.push_back("--source is below " + top.string() + ", the top directory of the CMake project. Files that only a CMake file above it names are reported as named in no build file");
        named_ = cacheValue(cache, "CMAKE_CACHEFILE_DIR");
        const std::string cmake = cacheValue(cache, "CMAKE_COMMAND");
        builder_ = openBuildSystem({build_, named_.generic_string(), cacheValue(cache, "CMAKE_GENERATOR"), cacheValue(cache, "CMAKE_MAKE_PROGRAM"), cmake, opt_.configuration});
        cmakeModules_ = fs::canonical(cacheValue(cache, "CMAKE_ROOT"), ec);
        compiler_ = cacheValue(cache, "CMAKE_CXX_COMPILER");
        ctestProgram_ = cacheValue(cache, "CMAKE_CTEST_COMMAND");
        if (ctestProgram_.empty()) ctestProgram_ = (fs::path(cmake).parent_path() / "ctest").string();
        system_ = systemName();
    }

    void readGraph() {
        const BuildGraph graph = builder_->graph();
        std::map<std::string, Object> objects;
        for (const auto& [path, made] : graph.objects) {
            if (const auto e = path.find(".dir/"); e != path.npos)  // some/dir/CMakeFiles/NAME.dir/file.o
                targets_.insert(path.substr(0, e).substr(path.substr(0, e).rfind('/') + 1));
            if (!made.built) {
                for (const auto& f : made.inputs) {
                    if (auto rel = insideTree(f); !rel.empty()) notBuilt_.emplace(rel, path);
                    // A unity file stands for the sources it includes.
                    if (std::error_code ec; f.find("/Unity/unity_") != f.npos && fs::is_regular_file(build_ / f, ec))
                        for (const auto& i : scanText(f, readFile(build_ / f)).includes) if (auto rel = insideTree(i); !rel.empty()) notBuilt_.emplace(rel, path);
                }
                continue;
            }
            Object& o = objects[path];
            for (const auto* files : {&made.reads, &made.inputs})
                for (const auto& f : *files) if (const auto name = f.rfind("/cmake_pch."); name != f.npos) o.precompiled.insert(inBuild(f.substr(0, name)));
            for (const auto& f : made.reads) {
                if (endsWith(f, "gtest/gtest.h")) o.readsGtest = true;
                if (f.find("catch2/") != f.npos || endsWith(f, "catch.hpp") || endsWith(f, "catch_amalgamated.hpp")) o.readsCatch = true;
                if (endsWith(f, "/doctest.h") || endsWith(f, "/doctest_fwd.h")) o.readsDoctest = true;
            }
            // Visual C++ lists what a source file includes, but not the source file.
            std::set<std::string> known;
            for (const auto* files : {&made.reads, &made.inputs})
                for (const auto& f : *files)
                    if (const std::string rel = insideTree(f); !rel.empty() && tree_.files.count(rel) && known.insert(rel).second) o.reads.push_back(rel);
        }
        for (const auto& f : graph.cmakeFiles) {
            const auto rel = insideTree(f);
            const bool module = endsWith(f, ".cmake");
            if (endsWith(rel, "CMakeLists.txt") || (module && !rel.empty())) cmakeFiles_.push_back(rel);
            // report does not see modules outside the project or in third-party directories.
            const bool seen = !rel.empty() && relativeInside(build_ / f, build_).empty() && std::none_of(tree_.skippedDirs.begin(), tree_.skippedDirs.end(), [&](const std::string& d) { return startsWith(rel, d + "/"); });
            if (!module || seen || !relativeInside(build_ / f, cmakeModules_).empty() || !fs::is_regular_file(build_ / f)) continue;
            for (auto& d : directoriesAddedBy(readFile(build_ / f))) addedOutside_.insert(std::move(d));
        }

        // An object with a precompiled header lists that and not what is inside. Its maker, in the
        // same directory, does.
        std::map<std::string, const Object*> makers;
        for (const auto& [path, o] : objects) if (const auto name = path.rfind("/cmake_pch."); name != path.npos) makers[foldCase(path.substr(0, name))] = &o;
        for (auto& [path, o] : objects)
            for (const auto& d : o.precompiled)
                if (const auto it = makers.find(d); it != makers.end()) {
                    o.readsGtest |= it->second->readsGtest;
                    o.readsCatch |= it->second->readsCatch;
                    o.readsDoctest |= it->second->readsDoctest;
                    if (it->second->readsGtest) o.forced.insert(Framework::GoogleTest);
                    if (it->second->readsCatch) o.forced.insert(Framework::Catch2);
                    if (it->second->readsDoctest) o.forced.insert(Framework::Doctest);
                }

        std::map<std::string, std::set<Framework>> forced;  // the same by directory of the tests
        for (auto& [path, o] : objects) {
            bool bearing = false;
            for (const auto& f : o.reads) {
                compiled_.insert(f);
                for (auto& t : tree_.files.at(f).tests) {
                    if (t.framework == Framework::Unknown) {  // the compiler knows better than our include search
                        if (!t.suite.empty() && o.readsGtest) t.framework = Framework::GoogleTest;
                        if (t.suite.empty() && o.readsCatch) t.framework = Framework::Catch2;
                        else if (t.suite.empty() && o.readsDoctest) t.framework = Framework::Doctest;
                    }
                    if (supported(t.framework)) bearing = true;
                }
                byFile_[f].push_back(path);
                if (!o.forced.empty() && !tree_.files.at(f).tests.empty())
                    for (const auto& d : directoriesOf(f)) forced[d].insert(o.forced.begin(), o.forced.end());
            }
            if (bearing) objects_.emplace(path, o);
        }
        // A forgotten file next to those may have no include, and there is no compiler to ask.
        for (auto& [name, f] : tree_.files) {
            if (compiled_.count(name) || f.reachesOwnMacro) continue;
            auto near = forced.end();
            for (const auto& d : directoriesOf(name)) if (near == forced.end()) near = forced.find(d);
            if (near == forced.end()) continue;
            for (auto& t : f.tests) {
                if (t.framework != Framework::Unknown) continue;
                const bool catch2 = near->second.count(Framework::Catch2), doctest = near->second.count(Framework::Doctest);
                if (!t.suite.empty()) { if (near->second.count(Framework::GoogleTest)) t.framework = Framework::GoogleTest; }
                else if (catch2 != doctest) t.framework = catch2 ? Framework::Catch2 : Framework::Doctest;
            }
        }

        const auto& linked = graph.linked;
        std::vector<std::string> existing;
        for (const auto& [t, how] : linked) {
            if (how.kind != BuildGraph::Kind::Program) continue;
            if (!fs::exists(build_ / t)) missing_.insert(foldCase(t));
            Binary b;
            b.path = t;
            std::set<std::string> seen{t};
            std::deque<std::string> todo{t};
            while (!todo.empty()) {
                const auto it = linked.find(todo.front());
                todo.pop_front();
                if (it == linked.end()) continue;
                for (const auto& i : it->second.inputs) {
                    if (!seen.insert(i).second) continue;
                    if (auto o = objects_.find(i); o != objects_.end()) {
                        for (const auto& f : o->second.reads)
                            for (const auto& s : tree_.files.at(f).tests) {
                                b.gtest |= s.framework == Framework::GoogleTest;
                                b.catch2 |= s.framework == Framework::Catch2;
                                b.doctest |= s.framework == Framework::Doctest;
                                b.boost |= s.framework == Framework::BoostTest;
                            }
                    }
                    if (linked.count(i)) todo.push_back(i);
                }
            }
            if ((!b.gtest && !b.catch2 && !b.doctest && !b.boost) || !isProgram(t)) continue;
            // doctest cases may sit in the sources of an ordinary program. Do not start that one.
            if (b.doctest) b.doctest = std::any_of(seen.begin(), seen.end(), [&](const std::string& s) {
                const auto l = linked.find(s);
                return l != linked.end() && l->second.kind != BuildGraph::Kind::StaticLibrary && readFile(build_ / s).find("list-test-cases") != std::string::npos;
            });
            if (!b.gtest && !b.catch2 && !b.doctest && !b.boost) continue;
            for (const auto& s : seen) holders_[s].push_back(t);
            existing.push_back(t);
            binaries_.push_back(std::move(b));
        }
        for (const auto& [t, how] : linked)
            if (how.kind != BuildGraph::Kind::Program)
                for (const auto& i : how.inputs)
                    if (objects_.count(i)) library_[i] = {t, how.kind == BuildGraph::Kind::StaticLibrary};
        // Targets outside "all" may be present but stale.
        if (!existing.empty()) builder_->requireFinished(existing);
    }

    // Ninja also names generated .cmake files as outputs of the link step, and
    // some outputs a second time by absolute path.
    bool isProgram(const std::string& target) const {
        const fs::path p(target);
        if (p.is_absolute() && (startsWith(foldCase(target), foldCase(build_.generic_string() + "/")) || startsWith(foldCase(target), foldCase(named_.generic_string() + "/")))) return false;
        return p.extension() != ".cmake" && isExecutable(build_ / p);
    }

    // Relative to the build directory and in one case, if it is in there.
    std::string inBuild(const std::string& p) const {
        const std::string f = foldCase(p);
        for (const fs::path& b : {build_, named_}) if (const std::string in = foldCase(b.generic_string() + "/"); startsWith(f, in)) return f.substr(in.size());
        return f;
    }

    std::string insideTree(const std::string& p) {
        auto it = pathCache_.find(p);
        if (it != pathCache_.end()) return it->second;
        fs::path f(p);
        if (f.is_relative()) f = build_ / f;
        std::string rel = relativeInside(f, source_);
        if (foldCase("A") != "A" && !tree_.files.count(rel)) {  // the compiler may spell a path in another case
            if (byFoldedName_.empty()) for (const auto& [name, _] : tree_.files) byFoldedName_[foldCase(name)] = name;
            if (auto known = byFoldedName_.find(foldCase(rel)); known != byFoldedName_.end()) rel = known->second;
        }
        return pathCache_[p] = rel;
    }

    void readCTest() {
        // enable_testing() may have been called further down. Then ctest has to be started there.
        std::vector<fs::path> level{build_};
        while (!level.empty() && testDirs_.empty()) {
            std::vector<fs::path> next;
            for (const auto& d : level) {
                if (fs::exists(d / "CTestTestfile.cmake")) { testDirs_.push_back(d); continue; }
                for (const auto& e : fs::directory_iterator(d, fs::directory_options::skip_permission_denied))
                    if (const auto name = e.path().filename().string(); e.is_directory() && !e.is_symlink() && name != "CMakeFiles" && name != "_deps") next.push_back(e.path());
            }
            level = std::move(next);
        }
        for (const auto& d : testDirs_) {
            if (d != build_) notes_.push_back("CTest is switched on in " + d.lexically_relative(build_).generic_string() + " and not above it, so ctest finds tests only when started there");
            readCTest(d);
            readLog(d / "Testing/Temporary/LastTest.log");
        }
    }

    struct Log {
        fs::path path;
        fs::file_time_type time;
        std::map<std::string, Results> entries;
    };
    // CTest writes down there what the programs said when it last ran them.
    bool readLog(const fs::path& path) {
        std::error_code ec;
        const auto time = fs::last_write_time(path, ec);
        if (ec) return false;
        auto entries = readTestLog(readFile(path));
        if (entries.empty()) return false;
        logs_.push_back({path, time, std::move(entries)});
        return true;
    }

    void start(Listed& t) {
        t.inCTest = true;
        if (!logs_.empty()) started_.push_back(&t);
    }
    // What do the logs say about the tests that this entry has just started?
    void lookUp(const Binary& b, const CTestEntry& c) {
        const std::vector<Listed*> tests = std::exchange(started_, {});
        if (tests.empty()) return;
        std::error_code ec;
        const auto built = fs::last_write_time(build_ / b.path, ec);
        Results r;
        for (const auto& l : logs_) {
            const auto it = l.entries.find(c.name);
            if (it == l.entries.end()) continue;
            if (!ec && l.time < built) {
                notes_.push_back(l.path.filename().string() + " is older than " + b.path + ", so it says nothing about the tests in there. Run ctest again before record");
                continue;
            }
            r.add(it->second);
        }
        for (auto* t : tests) {
            std::string why;
            if (!r.skips(t->name, why)) t->ran = true;
            else if (t->skipped.empty()) t->skipped = "it skipped itself" + (why.empty() ? "" : ": " + brief(why));
        }
    }

    void readCTest(const fs::path& dir) {
        std::vector<std::string> args{ctestProgram_, "--show-only=json-v1"};
        // With one configuration the name still counts for add_test(... CONFIGURATIONS ...), as in "ctest -C Release".
        if (const std::string c = builder_->configuration().empty() ? opt_.configuration : builder_->configuration(); !c.empty()) args.insert(args.end(), {"-C", c});
        args.insert(args.end(), opt_.ctestArgs.begin(), opt_.ctestArgs.end());
        const KeptLog log(dir);
        auto r = run(args, dir, std::chrono::seconds(300));
        if (!r.started) throw CannotCheck("cannot start " + ctestProgram_);
        Json j;
        try {
            // CTestCustom and friends may print before the JSON starts.
            const auto at = startsWith(r.out, "{") ? 0 : r.out.find("\n{");
            j = Json::parse(at == r.out.npos ? std::string_view(r.out) : std::string_view(r.out).substr(at));
        } catch (const std::runtime_error& e) {
            // A name with "]==]" in it is enough for a file that CMake cannot read.
            const std::string all = run(args, dir, std::chrono::seconds(300), {}, true).out;
            std::string why;
            if (const auto at = all.find("CMake Error"); at != all.npos)
                for (const auto& l : splitLines(std::string_view(all).substr(at))) {
                    if (startsWith(l, "Call Stack") || why.size() > 500) break;
                    if (!trim(l).empty()) why += (why.empty() ? "" : " ") + trim(l);
                }
            throw CannotCheck("CTest did not list its tests: " + (why.empty() ? e.what() : why));
        }
        for (const auto& t : j["tests"].items()) {
            CTestEntry c;
            c.name = t["name"].string();
            for (const auto& a : t["command"].items()) c.command.push_back(a.string());
            for (const auto& p : t["properties"].items()) {
                const auto& name = p["name"].string();
                if (name == "WORKING_DIRECTORY") c.cwd = p["value"].string();
                if (name == "DISABLED") c.disabled = p["value"].boolean();
                if (name == "ENVIRONMENT")
                    for (const auto& e : p["value"].items())
                        if (const auto eq = e.string().find('='); eq != std::string::npos) c.env.emplace_back(e.string().substr(0, eq), e.string().substr(eq + 1));
            }
            const Environment before = c.env;
            for (const auto& p : t["properties"].items())
                if (p["name"].string() == "ENVIRONMENT_MODIFICATION") for (const auto& e : p["value"].items()) modify(c.env, e.string(), before);
            // CTest leaves the command out when the program is missing. If the program belongs to a
            // target outside "all", its tests are not built. Otherwise nobody knows what is missing.
            if (c.command.empty() && !c.disabled && !startsOptionalTarget(dir, t["name"].string())) unfinished("CTest cannot find the program for its test " + t["name"].string());
            ctest_.push_back(std::move(c));
        }
    }

    // "all" is finished here, so a program that is not there is not part of it.
    bool startsOptionalTarget(const fs::path& dir, const std::string& test) const {
        const std::string mark = "_NOT_BUILT";  // what gtest_discover_tests() and the like write before the first build
        if (endsWith(test, mark)) {
            const std::string target = test.substr(0, test.size() - mark.size()) + ".dir/";
            return std::any_of(notBuilt_.begin(), notBuilt_.end(), [&](const auto& o) { return startsWith(o.second, target) || o.second.find("/" + target) != o.second.npos; });
        }
        std::error_code ec;
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (it->path().filename() != "CTestTestfile.cmake") continue;
            for (const auto& l : splitLines(readFile(it->path())))
                for (const std::string& start : {"add_test(" + test + " \"", "add_test([=[" + test + "]=] \"", "add_test(\"" + test + "\" \""})
                    if (const std::string line = trim(l); startsWith(line, start) && missing_.count(inBuild(line.substr(start.size(), line.find('"', start.size()) - start.size())))) return true;
        }
        return false;
    }

    // Did the project call enable_testing()? Then an empty list is no plan but a question.
    bool usesTesting() const { return !testDirs_.empty(); }

    // Position of the program in a command, wrappers included. here: where the command starts.
    static std::optional<std::size_t> findBinary(const std::vector<std::string>& words, fs::path here, const std::string& full) {
        for (std::size_t i = 0; i < words.size(); ++i) {
            if (i > 1 && (words[i - 1] == "chdir" || words[i - 1] == "-C") && !words[i].empty()) here /= words[i];
            if (startsWith(words[i], "--chdir=")) here /= words[i].substr(8);
            fs::path p = slashes(words[i]);
            if (!p.has_parent_path()) continue;
            if (p.is_relative()) p = here / p;
            if (foldCase(p.lexically_normal().generic_string()) == full) return i;
            // A target with a VERSION is built as name-1.2 and started through a link called name.
            std::error_code ec;
            if (fs::is_symlink(p, ec) && fs::equivalent(p, full, ec)) return i;
        }
        return std::nullopt;
    }
    // Inside a word if there is no word of its own, as in "--exe=/b/t".
    static std::optional<std::size_t> findInside(const std::vector<std::string>& words, const std::string& full) {
        for (std::size_t i = 0; i < words.size(); ++i) {
            const std::string word = foldCase(slashes(words[i]));
            for (std::size_t p = 0; (p = word.find(full, p)) != word.npos; ++p) {
                const auto after = p + full.size();
                if (after == word.size() || !(std::isalnum(static_cast<unsigned char>(word[after])) || word[after] == '_' || word[after] == '-')) return i;
            }
        }
        return std::nullopt;
    }

    // The commands of CTest that start this program, those in scripts for a shell as entries of their own.
    void findStarts(const std::string& path, const CTestEntry& c, std::deque<CTestEntry>& found, std::vector<std::pair<const CTestEntry*, std::size_t>>& starts) const {
        auto add = [&](std::vector<std::string> words, std::size_t n, bool script) {
            CTestEntry& e = found.emplace_back(c);
            static const std::set<std::string> keywords{"{", "!", "if", "then", "elif", "else", "while", "until", "do"};
            std::size_t i = 0;
            while (script && i < n && keywords.count(words[i])) ++i;
            for (; script && i < n && words[i].find('=') != std::string::npos; ++i)
                e.env.emplace_back(words[i].substr(0, words[i].find('=')), words[i].substr(words[i].find('=') + 1));
            readWrappers(words, n, e.env);
            e.command = std::move(words);
            starts.emplace_back(&e, n);
        };
        const std::string name = foldCase(fs::path(path).filename().string());
        for (const fs::path& root : {build_, named_}) {
            const std::string full = foldCase((root / path).generic_string());
            const fs::path cwd = c.cwd.empty() ? root : fs::path(c.cwd);
            if (const auto at = findBinary(c.command, cwd, full)) { add(c.command, *at, false); return; }
            const auto before = found.size();
            for (const auto& text : c.command) {
                if (foldCase(text).find(name) == std::string::npos) continue;
                fs::path here = cwd;
                for (auto& words : shellCommands(slashes(text))) {
                    if (words.size() > 1 && words[0] == "cd") here /= words.back();
                    const auto at = findBinary(words, here, full);
                    if (!at) continue;
                    // Nobody knows what is in a variable. Without it, all tests count as started.
                    if (std::find(words.begin() + static_cast<std::ptrdiff_t>(*at), words.end(), "") != words.end()) words.resize(*at + 1);
                    add(std::move(words), *at, true);
                }
            }
            if (found.size() > before) return;
            if (const auto at = findInside(c.command, full)) { add(c.command, *at, false); return; }
        }
    }

    RunResult start(const Binary& b, const CTestEntry* like, std::vector<std::string> args, bool withErrors = false) const {
        const fs::path full = build_ / b.path;
        std::vector<std::string> argv{full.string()};
        argv.insert(argv.end(), args.begin(), args.end());
        fs::path cwd = like && !like->cwd.empty() && fs::is_directory(like->cwd) ? fs::path(like->cwd) : full.parent_path();
        Environment env = like ? like->env : Environment{};
        for (const char* name : {"GTEST_TOTAL_SHARDS", "GTEST_SHARD_INDEX"}) env.emplace_back(name, std::nullopt);  // or it lists only one part
        // A list is no test run and must not count in somebody's coverage.
        env.emplace_back("GCOV_PREFIX", (scratch_ / "gcov").string());
        env.emplace_back("LLVM_PROFILE_FILE", (scratch_ / "llvm.profraw").string());
        return run(argv, cwd, opt_.listTimeout, env, withErrors, std::size_t{1} << 28);
    }

    // --direct NAME works with and without .exe.
    static bool isDirect(const std::string& d, const Binary& b) {
        const fs::path p(b.path);
        return slashes(d) == b.path || d == p.filename().string() || (p.extension() == ".exe" && d == p.stem().string());
    }

    void list(Binary& b) {
        std::vector<std::pair<const CTestEntry*, std::size_t>> starts;
        std::deque<CTestEntry> found;
        for (const auto& c : ctest_) findStarts(b.path, c, found, starts);
        const CTestEntry* like = starts.empty() ? nullptr : starts.front().first;

        auto from = [&](Framework f) { for (auto& t : b.tests) if (t.framework == Framework::Unknown) t.framework = f; };
        if (b.gtest) listGtest(b, like);
        from(Framework::GoogleTest);
        if (b.catch2 && b.error.empty()) listCatch(b, like, {}, b.tests);
        from(Framework::Catch2);
        if (b.doctest && b.error.empty()) listDoctest(b, like);
        from(Framework::Doctest);
        if (b.boost && b.error.empty()) listBoost(b, like);
        from(Framework::BoostTest);
        if (!b.error.empty()) {
            notes_.push_back(b.path + " could not list its tests: " + b.error);
            return;
        }

        const bool direct = std::any_of(opt_.direct.begin(), opt_.direct.end(), [&](const std::string& d) { return isDirect(d, b); });
        if (starts.empty() && !direct && usesTesting()) b.step = stepOf(b.path);
        if (direct || (ctest_.empty() && !usesTesting())) {
            for (auto& t : b.tests) t.inCTest = true;
            return;
        }
        if (ctest_.empty()) return;
        // Each framework reads the command line for itself.
        const Framework all[] = {Framework::GoogleTest, Framework::Catch2, Framework::Doctest, Framework::BoostTest};
        for (const Framework f : all) {
            Binary one;
            one.path = b.path;
            one.gtest = f == Framework::GoogleTest;
            one.catch2 = f == Framework::Catch2;
            one.doctest = f == Framework::Doctest;
            one.boost = f == Framework::BoostTest;
            if (one.boost) one.units = b.units;
            const auto from = std::stable_partition(b.tests.begin(), b.tests.end(), [&](const Listed& t) { return t.framework != f; });
            if (from == b.tests.end()) continue;
            one.tests.assign(std::make_move_iterator(from), std::make_move_iterator(b.tests.end()));
            b.tests.erase(from, b.tests.end());
            credit(one, starts);
            std::move(one.tests.begin(), one.tests.end(), std::back_inserter(b.tests));
        }
    }

    // The custom target, custom command or POST_BUILD step that starts this program.
    std::string stepOf(const std::string& path) {
        if (!steps_) {
            steps_.emplace();
            for (const auto& s : builder_->customSteps())
                for (const auto& p : programsStarted(s.command)) steps_->emplace(inBuild(p), s.name);
        }
        const std::string p = foldCase(path);
        for (const std::string& name : {p, endsWith(p, ".exe") ? p.substr(0, p.size() - 4) : p})
            if (const auto it = steps_->find(name); it != steps_->end()) return it->second;
        return "";
    }
    static std::string advice(const Binary& b) {
        const std::string how = "record with --direct " + fs::path(b.path).filename().string();
        return b.step.empty() ? "if CI starts " + b.path + " itself, " + how : "the build step \"" + b.step + "\" starts " + b.path + "; if CI runs that, " + how;
    }

    struct GtestOptions {
        std::optional<std::string> filter;
        bool alsoOff = false;
        bool startsNothing = false;  // it lists, or repeats its tests zero times
        int shards = 1, shard = 0;
        std::vector<std::string> unsure;  // not every version knows these, if any
        std::vector<std::string> rest;
    };
    static GtestOptions gtestOptions(const CTestEntry* c, std::size_t at) {
        GtestOptions g;
        std::string shards, shard;
        bool lists = false, never = false;
        for (const auto& [k, v] : c->env) {
            if (k == "GTEST_FILTER") g.filter = v;
            if (k == "GTEST_ALSO_RUN_DISABLED_TESTS") g.alsoOff = v && *v != "0";
            if (k == "GTEST_REPEAT") never = v == "0";
            if (k == "GTEST_TOTAL_SHARDS") shards = v.value_or("");
            if (k == "GTEST_SHARD_INDEX") shard = v.value_or("");
        }
        if (!shards.empty() || !shard.empty()) {
            g.shards = std::atoi(shards.c_str());
            g.shard = std::atoi(shard.c_str());
            // It stops with an error if only one is set, or the index is too high.
            if (shards.empty() || shard.empty() || g.shard < 0 || g.shard >= g.shards) g.startsNothing = true;
        }
        // Bazel's variable is the filter if there is no other.
        if (!g.filter) for (const auto& [k, v] : c->env) if (k == "TESTBRIDGE_TEST_ONLY") g.filter = v;
        static const std::set<std::string> switches{"break_on_failure", "catch_exceptions", "print_time", "shuffle", "throw_on_failure"}, values{"color", "death_test_style", "output", "random_seed"};
        static constexpr const char* kPrefixes[] = {"--gtest_", "--gtest-", "-gtest_", "-gtest-", "/gtest_", "/gtest-"};
        std::vector<std::string> args;
        std::set<std::size_t> fromFile;
        for (std::size_t i = at + 1; i < c->command.size(); ++i) {
            args.push_back(c->command[i]);
            const std::string option = "--gtest_flagfile=";
            if (!startsWith(args.back(), option)) continue;
            g.startsNothing |= args.back() == option;
            std::string text;
            try {
                text = readFile(fs::path(c->cwd) / args.back().substr(option.size()));
            } catch (const CannotCheck&) { g.startsNothing = true; }  // GoogleTest stops too
#ifdef _WIN32
            text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
#endif
            std::istringstream lines(text);
            for (std::string l; std::getline(lines, l); args.push_back(l)) fromFile.insert(args.size());
        }
        for (std::size_t i = 0; i < args.size(); ++i) {
            const auto& a = args[i];
            const auto eq = a.find('=');
            const std::string key = a.substr(0, eq), value = eq == a.npos ? "" : a.substr(eq + 1);
            const bool yes = value.empty() || std::string_view("0fF").find(value[0]) == std::string_view::npos;
            if (key == "--gtest_filter" && eq != a.npos) g.filter = value;
            else if (key == "--gtest_also_run_disabled_tests") g.alsoOff = yes;
            else if (key == "--gtest_list_tests") lists = yes;
            else if (key == "--gtest_repeat" && eq != a.npos) never = value == "0";
            else if (!fromFile.count(i)) {  // the program is asked about a file as a whole
                g.rest.push_back(a);
                const std::string name = startsWith(a, "--gtest_") ? key.substr(8) : "";
                const bool old = switches.count(name) || (values.count(name) && eq != a.npos);
                if (a == "-h" || a == "-?" || a == "/?" || (!old && std::any_of(std::begin(kPrefixes), std::end(kPrefixes), [&](const char* p) { return startsWith(a, p); }))) g.unsure.push_back(a);
            }
        }
        g.startsNothing |= lists || never;
        return g;
    }
    // GoogleTest takes an option it does not know, or one without its value, for a question.
    std::string onlyShowsHelp(const Binary& b, const CTestEntry* c, const std::vector<std::string>& options) const {
        for (const auto& o : options)
            if (const auto r = start(b, c, {o, "--gtest_output=", "--gtest_list_tests"}); r.started && !r.timedOut && r.code == 0 && r.out.find("This program contains tests written using Google Test") != r.out.npos) return o;
        return "";
    }

    void credit(Binary& b, const std::vector<std::pair<const CTestEntry*, std::size_t>>& starts) {
        std::map<std::string, std::vector<Listed*>> byName;
        for (auto& t : b.tests) byName[b.catch2 ? lower(t.name) : noBackslash(t.name)].push_back(&t);
        auto mark = [this](Listed& t, bool disabled, bool alsoOff) {
            if (disabled) t.offInCTest = true;
            else { start(t); if (alsoOff) t.off = false; }
        };
        std::map<std::vector<std::string>, std::string> helps;  // GoogleTest: options, and the one that makes it show its help
        std::chrono::steady_clock::duration asked{};  // time spent on asking the program what a filter means
        auto selectsNothing = [&](const CTestEntry* c, const std::string& filter) {
            if (!c->disabled) b.empty.push_back(filter);
        };
        const CTestEntry* before = nullptr;
        auto next = [&](const CTestEntry* c) {
            if (before) lookUp(b, *before);
            before = c;
        };
        for (const auto& [c, at] : starts) {
            next(c);
            const GtestOptions g = b.gtest ? gtestOptions(c, at) : GtestOptions{};
            std::vector<std::string> rest = b.gtest ? g.rest : std::vector<std::string>(c->command.begin() + static_cast<std::ptrdiff_t>(at) + 1, c->command.end());
            if (b.catch2) rest = oneByOne(rest);
            // Asked for help or for a list, no program runs a test.
            const auto end = b.boost ? std::find(rest.begin(), rest.end(), "--") : rest.end();
            if (std::any_of(rest.begin(), end, [&](const std::string& a) {
                    return b.boost ? boostOnlyAnswers(a) : a == "--help" || (!b.gtest && a == "-?") || (b.catch2 && (a == "-h" || startsWith(a, "--list-")));
                })) continue;
            if (b.gtest) {
                if (g.startsNothing) continue;
                if (!g.unsure.empty() && asked < opt_.listTimeout) {
                    auto [it, isNew] = helps.try_emplace(g.unsure);
                    if (isNew) {
                        const auto begin = std::chrono::steady_clock::now();
                        it->second = onlyShowsHelp(b, c, g.unsure);
                        asked += std::chrono::steady_clock::now() - begin;
                    }
                    if (!it->second.empty()) {
                        if (!c->disabled) notes_.push_back(b.path + ": CTest starts it with " + brief(it->second) + ", which its GoogleTest does not understand. It shows its help, runs no test and calls that a pass");
                        continue;
                    }
                }
                std::vector<Listed*> chosen;
                if (!g.filter) for (auto& t : b.tests) chosen.push_back(&t);
                else if (!g.filter->empty() && g.filter->find_first_of("*?:-") == std::string::npos) {
                    if (const auto it = byName.find(noBackslash(*g.filter)); it != byName.end()) std::copy_if(it->second.begin(), it->second.end(), std::back_inserter(chosen), [&](const Listed* t) { return t->name == *g.filter; });
                } else for (auto& t : b.tests) if (gtestFilterMatches(*g.filter, t.name)) chosen.push_back(&t);
                if (chosen.empty() && g.filter && std::none_of(rest.begin(), rest.end(), [](const std::string& a) { return startsWith(a, "--gtest_fail_if_no_test_selected"); })) selectsNothing(c, "--gtest_filter=" + *g.filter);
                // The program deals the tests it would run to the shards, one after the other.
                int n = 0;
                for (auto* t : chosen) {
                    const bool off = !g.alsoOff && disabledByName(t->name);
                    if (off || n++ % g.shards == g.shard) mark(*t, c->disabled, g.alsoOff);
                }
                continue;
            }
            if (b.doctest) {
                if (const std::string none = creditDoctest(b, c, rest, asked); !none.empty()) selectsNothing(c, none);
                continue;
            }
            if (b.boost) {
                creditBoost(b, c, rest);
                continue;
            }
            const auto spec = b.catch2 ? catchSpec(rest) : std::vector<std::string>{};
            if (spec.empty()) {
                for (auto& t : b.tests) mark(t, c->disabled, false);
                continue;
            }
            const bool shard = std::any_of(spec.begin(), spec.end(), [](const std::string& a) { return startsWith(a, "--shard-"); });
            const auto name = spec.size() == 1 && !shard ? plainCatchName(spec[0]) : std::nullopt;
            const auto named = name ? byName.find(lower(*name)) : byName.end();
            const bool escaped = name && *name != spec[0];
            if (named != byName.end() && (!escaped || b.knowsEscapes.value_or(false))) {
                for (auto* t : named->second) mark(*t, c->disabled, true);
                continue;
            }
            // A tag, a wildcard or a name that is not escaped: let Catch2 resolve its own spec.
            std::vector<Listed> chosen;
            const bool ask = asked < opt_.listTimeout;
            if (ask) {
                const auto begin = std::chrono::steady_clock::now();
                listCatch(b, c, spec, chosen);
                asked += std::chrono::steady_clock::now() - begin;
            }
            if (!ask || !b.error.empty()) {
                b.error.clear();
                notes_.push_back(b.path + ": some CTest entries use a test spec that could not be resolved; all its tests are counted as started");
                for (auto& t : b.tests) mark(t, c->disabled, false);
                continue;
            }
            if (named != byName.end() && escaped) b.knowsEscapes = !chosen.empty();
            if (chosen.empty() && !shard) selectsNothing(c, spec.back());
            for (const auto& x : chosen)
                if (auto it = byName.find(lower(x.name)); it != byName.end()) for (auto* t : it->second) mark(*t, c->disabled, true);
        }
        next(nullptr);
        if (b.empty.empty()) return;
        std::string why;
        if (b.knowsCommas == false) why = ". Before version 2.4.7 it cannot select a test with a comma in its name";
        bool split = false, joined = false, cut = false;
        for (const auto& f : b.empty) {
            const std::string asks = f.substr(b.catch2 ? 0 : f.find('=') + 1);
            split |= b.gtest && asks.find_first_of(":-") != asks.npos && byName.count(noBackslash(asks));
            joined |= asks.find(';') != asks.npos && asks.find_first_of("[]") < asks.find(';');
            cut |= std::any_of(b.tests.begin(), b.tests.end(), [&](const Listed& t) { return startsWith(t.name, asks + ";"); });
        }
        if (split) why += ". It reads \":\" and \"-\" in the name of a test as parts of the filter";
        if (joined) why += ". CMake took several names for one, because a square bracket in the first has no partner";  // "in [0, 1)"
        if (cut) why += ". CMake cut the name of a test at a semicolon";
        const std::size_t shown = std::min<std::size_t>(b.empty.size(), 5);
        for (std::size_t i = 1; i < shown; ++i) why += (i == 1 ? ". The same goes for " : i + 1 == b.empty.size() ? " and " : ", ") + brief(b.empty[i]);
        if (shown < b.empty.size()) why += " and " + std::to_string(b.empty.size() - shown) + " more";
        // Catch2 fails then since version 3.
        notes_.push_back(b.path + ": CTest starts it with " + brief(b.empty[0]) + ", which selects no test" + (b.gtest ? ", and GoogleTest calls that a pass" : b.doctest ? ", and doctest calls that a pass" : "") + why);
    }

    static std::string brief(const std::string& s) {
        std::size_t n = 100;
        while (n < s.size() && (s[n] & 0xC0) == 0x80) --n;  // not in the middle of a letter
        return n < s.size() ? s.substr(0, n) + "..." : s;
    }

    // The name in a spec of Catch2 that is nothing but a name, with everything special escaped.
    static std::optional<std::string> plainCatchName(const std::string& spec) {
        std::string name;
        for (std::size_t i = 0; i < spec.size(); ++i) {
            if (spec[i] == '\\' ? ++i == spec.size() : std::string_view("[],\"~*").find(spec[i]) != std::string_view::npos) return std::nullopt;
            name += spec[i];
        }
        if (name.empty() || startsWith(name, "exclude:") || trim(name) != name) return std::nullopt;
        return name;
    }

    // doctest: --test-case=a,b*  --test-suite-exclude=x  -tc=... and the same with dt- in front.
    // Gives back a filter that selects no test, if there is one.
    std::string creditDoctest(Binary& b, const CTestEntry* c, const std::vector<std::string>& args, std::chrono::steady_clock::duration& asked) {
        static const std::set<std::string> filters{"tc", "test-case", "tce", "test-case-exclude", "sf", "source-file", "sfe", "source-file-exclude", "ts", "test-suite",
                                                   "tse", "test-suite-exclude", "cs", "case-sensitive", "ns", "no-skip", "ob", "order-by", "rs", "rand-seed", "f", "first", "l", "last", "c", "count"};
        static const std::set<std::string> silent{"h", "v", "version", "lr", "list-reporters"};
        std::vector<std::string> chosen;
        std::string only;
        std::optional<bool> noRun[3];
        for (const auto& a : args) {
            std::string key = a.substr(0, a.find('='));
            key.erase(0, std::min(key.size(), key.find_first_not_of('-')));
            if (startsWith(key, "dt-")) key.erase(0, 3);
            if (a.empty() || a[0] != '-') continue;
            if (a.find('=') == a.npos && (key == "ltc" || key == "list-test-cases" || key == "lts" || key == "list-test-suites")) return {};
            const std::string value = a.find('=') == a.npos ? "" : lower(a.substr(a.find('=') + 1));
            if (key == "nr" || key == "no-run") {  // with a value it counts more than without, and the long name more than the short one
                const bool yes = value == "1" || value == "true" || value == "on" || value == "yes";
                if (a.find('=') == a.npos) noRun[2] = true;
                else if (yes || value == "0" || value == "false" || value == "off" || value == "no") noRun[key == "nr"] = yes;
            }
            // No test runs with these, unless the program gives them a meaning of its own.
            if (silent.count(key)) {
                const auto r = start(b, c, {a, "--dt-list-test-cases"});
                if (r.started && !r.timedOut && r.out.find("[doctest] listing all test case names") == r.out.npos) return {};
            }
            if (!filters.count(key)) continue;
            chosen.push_back(a);
            only = key == "tc" || key == "test-case" ? a.substr(std::min(a.size(), a.find('=') + 1)) : "";
        }
        if (noRun[0].value_or(noRun[1].value_or(noRun[2].value_or(false)))) return {};
        auto start = [&](Listed& t) { if (c->disabled) t.offInCTest = true; else { this->start(t); t.off = false; } };
        if (chosen.empty()) {
            for (auto& t : b.tests) if (!t.off) start(t);
            return {};
        }
        if (chosen.size() == 1 && !only.empty() && only.find_first_of("*?") == only.npos) {
            // doctest_discover_tests() writes a comma in a name as \, but doctest reads that only since 2.4.7.
            // Any other backslash is left to doctest.
            bool comma = false, several = false;
            for (std::size_t i = 0; i < only.size(); ++i) {
                (i && only[i - 1] == '\\' ? comma : several) |= only[i] == ',';
                several |= only[i] == '\\' && (i + 1 == only.size() || only[i + 1] != ',');
            }
            bool found = false;
            if (!several && (!comma || b.knowsCommas.value_or(false)))
                for (auto& t : b.tests) if (!t.off && lower(t.name) == lower(noBackslash(only))) { start(t); found = true; }
            if (found) return {};
            if (!several && comma && b.knowsCommas == false) return chosen[0];
            if (!several && comma) {
                std::vector<Listed> some;
                const auto same = [&](const Listed& t) { return !t.off && lower(t.name) == lower(noBackslash(only)); };
                if (std::any_of(b.tests.begin(), b.tests.end(), same) && askDoctest(b, c, chosen, some)) b.knowsCommas = std::any_of(some.begin(), some.end(), same);
            }
        }
        std::vector<Listed> some;
        const auto begin = std::chrono::steady_clock::now();
        const bool answered = asked < opt_.listTimeout && askDoctest(b, c, chosen, some);
        asked += std::chrono::steady_clock::now() - begin;
        if (!answered) {
            notes_.push_back(b.path + ": some CTest entries use a test filter that could not be resolved; all its tests are counted as started");
            for (auto& t : b.tests) if (!t.off) start(t);
            return {};
        }
        for (const auto& x : some) for (auto& t : b.tests) if (t.name == x.name && t.line == x.line && t.file == x.file) start(t);
        return some.empty() ? chosen[0] : "";
    }
    static std::string lower(std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    bool askDoctest(const Binary& b, const CTestEntry* like, std::vector<std::string> args, std::vector<Listed>& out) const {
        args.insert(args.end(), {"--dt-list-test-cases", "--dt-reporters=xml"});
        const auto r = start(b, like, args);
        if (!r.started || r.timedOut) return false;
        if (r.out.find("<doctest") == r.out.npos) {
            // Before 2.3 there is no XML, and no list with files and lines before 2.3.6.
            const std::string title = "[doctest] listing all test case names";
            const auto at = r.out.find(title);
            if (at == r.out.npos) return false;
            for (const auto& l : splitLines(r.out.substr(at + title.size()))) {
                if (trim(l).empty() || startsWith(l, "[doctest]") || startsWith(l, "======")) continue;
                Listed x;
                x.name = l;
                out.push_back(std::move(x));
            }
            return true;
        }
        if (r.out.find("</doctest>") == r.out.npos) return false;  // it stopped in the middle
        for (const auto& l : splitLines(r.out)) {
            if (!startsWith(trim(l), "<TestCase ")) continue;
            auto attribute = [&](const std::string& name) {
                const auto at = l.find(" " + name + "=\"");
                if (at == l.npos) return std::string();
                const auto from = at + name.size() + 3;
                return unescapeXml(l.substr(from, l.find('"', from) - from));
            };
            Listed x;
            x.name = attribute("name");
            x.file = attribute("filename");
            x.line = std::atoi(attribute("line").c_str());
            out.push_back(std::move(x));
        }
        return true;
    }

    void listDoctest(Binary& b, const CTestEntry* like) {
        std::vector<Listed> usual, all;
        if (!askDoctest(b, like, {}, usual) || !askDoctest(b, like, {"--dt-no-skip"}, all)) {
            b.error = "it did not answer --list-test-cases";
            return;
        }
        std::set<std::tuple<std::string, std::string, int>> on;
        for (const auto& t : usual) on.emplace(t.name, t.file, t.line);
        for (auto& t : all) t.off = !on.count({t.name, t.file, t.line});
        if (all.empty()) notes_.push_back(b.path + " lists no tests at all");
        std::move(all.begin(), all.end(), std::back_inserter(b.tests));
    }

    // Is this option of Boost.Test a question? It can be shortened as long as it is clear.
    static bool boostOnlyAnswers(const std::string& a) {
        if (!startsWith(a, "--")) return a == "-?";
        const auto eq = std::min(a.find('='), a.size());
        const std::string key = a.substr(2, eq - 2), value = lower(a.substr(eq));
        if (key.empty()) return false;
        if (startsWith("help", key) || startsWith("version", key)) return true;
        if (key.size() < 6) return false;  // --list_ may be two of them
        return startsWith("list_content", key) || (startsWith("list_labels", key) && value != "=no" && value != "=n" && value != "=0" && value != "=false");
    }

    // Boost.Test: --run_test=suite/case,case2:other -t suite --run_test=a*
    void creditBoost(Binary& b, const CTestEntry* c, const std::vector<std::string>& args) {
        std::vector<std::string> filters;
        bool given = false;
        auto add = [&](const std::string& f) {
            given = true;
            for (std::size_t at = 0, to; at <= f.size(); at = to + 1) {
                to = std::min(f.size(), f.find(':', at));
                if (to > at || f.empty()) filters.push_back(f.substr(at, to - at));
            }
        };
        for (std::size_t i = 0; i < args.size() && args[i] != "--"; ++i) {
            // Every option can be shortened as long as it is clear, and --ru is.
            const auto eq = args[i].find('=');
            if (eq != args[i].npos && eq >= 4 && startsWith("--run_test", args[i].substr(0, eq))) add(args[i].substr(eq + 1));
            else if ((args[i] == "--run_test" || args[i] == "-t") && i + 1 < args.size()) add(args[++i]);
            else if (startsWith(args[i], "-t")) add(args[i].substr(args[i][2] == '=' ? 3 : 2));
        }
        // The variable is read only without the option.
        if (!given) for (const auto& [k, v] : c->env) if (k == "BOOST_TEST_RUN_FILTERS" && v) add(*v);
        auto start = [&](Listed& t) { if (c->disabled) t.offInCTest = true; else { this->start(t); t.off = false; } };
        for (const auto& f : filters)
            if (f.empty() || f.find_first_of("!+@") != f.npos) {
                notes_.push_back(b.path + ": some CTest entries use a test filter that could not be resolved; all its tests are counted as started");
                filters.clear();
                break;
            }
        if (filters.empty()) {
            for (auto& t : b.tests) if (!t.off) start(t);
            return;
        }
        // A filter names a case or a suite with everything in it, also what is disabled there. "*" stays
        // inside one level, a comma separates names in one level, and "/" alone is the whole program.
        const auto& units = b.units;
        std::vector<std::vector<std::size_t>> inside(units.size());
        for (std::size_t u = 1; u < units.size(); ++u) inside[units[u].parent].push_back(u);
        std::vector<std::size_t> todo;
        for (const auto& f : filters)
            for (std::size_t u = 0; u < units.size(); ++u) if (boostFilterMatches(f, units[u].name)) todo.push_back(u);
        // Boost.Test begins with the last one. It skips a suite that something else has switched on by then,
        // and with it all tests in there that nothing else selects.
        std::vector<bool> on(units.size());
        auto visit = [&](std::size_t u) {
            on[u] = true;
            for (const auto n : units[u].needs) if (!on[n]) todo.push_back(n);
        };
        while (!todo.empty()) {
            const std::size_t at = todo.back();
            todo.pop_back();
            if (on[at]) continue;
            for (std::vector<std::size_t> below{at}; !below.empty();) {
                const std::size_t u = below.back();
                below.pop_back();
                visit(u);
                below.insert(below.end(), inside[u].rbegin(), inside[u].rend());
            }
            for (std::size_t p = units[at].parent; p != 0; p = units[p].parent) visit(p);
        }
        std::set<std::string> chosen;
        for (std::size_t u = 0; u < units.size(); ++u) if (on[u]) chosen.insert(units[u].name);
        for (auto& t : b.tests) if (chosen.count(t.name)) start(t);
    }

    // Does the filter name this case or suite itself, not only something above it?
    static bool boostFilterMatches(const std::string& filter, const std::string& name) {
        auto split = [](const std::string& s, char by) {
            std::vector<std::string> v;
            for (std::size_t at = 0, to; at < s.size(); at = to + 1) {
                to = std::min(s.size(), s.find(by, at));
                if (to > at) v.push_back(s.substr(at, to - at));
            }
            return v;
        };
        const auto want = split(filter, '/'), have = split(name, '/');
        if (want.size() != have.size() || (want.empty() && filter.find('/') == filter.npos)) return false;
        for (std::size_t i = 0; i < want.size(); ++i) {
            const auto names = split(want[i], ',');
            // A "*" anywhere but at the start or the end is an ordinary character.
            if (std::none_of(names.begin(), names.end(), [&](std::string n) {
                    const std::string& h = have[i];
                    const bool front = n[0] == '*', back = n.back() == '*';
                    if (n == "*") return true;
                    if (n == "**") return false;  // that is how it is
                    n = n.substr(front, n.size() - front - back);
                    return front && back ? h.find(n) != h.npos : front ? endsWith(h, n) : back ? startsWith(h, n) : h == n;
                })) return false;
        }
        return true;
    }

    void listBoost(Binary& b, const CTestEntry* like) {
        const auto r = start(b, like, {"--list_content=DOT"}, true);
        const auto at = r.out.find("digraph G {");
        int open = 0;  // braces, each on a line of its own
        if (at != r.out.npos) for (const auto& l : splitLines(std::string_view(r.out).substr(at))) open += l == "{" || startsWith(l, "digraph G {") ? 1 : l == "}" ? -1 : 0;
        if (!r.started || r.timedOut || at == r.out.npos || open > 0) {
            b.error = "it did not answer --list_content=DOT";
            return;
        }
        // tu3[...,color=green,label="name|file(line)|labels: @x"];  then  tu2 -> tu3;
        // tu3 -> tu4[color=red,style=dotted,constraint=false];  tu3 depends on tu4
        struct Unit { Listed test; std::string parent; bool suite = false; std::vector<std::string> needs; };
        std::map<std::string, Unit> units;
        std::vector<std::string> ids;  // in the order of the program
        std::set<std::string> known;
        for (const auto& l : splitLines(std::string_view(r.out).substr(at))) {
            if (const auto arrow = l.find(" -> "); startsWith(l, "tu") && arrow != l.npos && l.find('[') == l.npos) {
                const std::string from = l.substr(0, arrow), to = trim(l.substr(arrow + 4, l.rfind(';') - arrow - 4));
                units[to].parent = from;
                units[from].suite = true;
                continue;
            }
            const auto open = l.find('['), label = l.find(",label=\"");
            if (const auto arrow = l.find(" -> "); startsWith(l, "tu") && arrow < open && label == l.npos) {
                units[l.substr(0, arrow)].needs.push_back(l.substr(arrow + 4, open - arrow - 4));
                continue;
            }
            if (!startsWith(l, "tu") || open == l.npos || label == l.npos) continue;
            const std::string id = l.substr(0, open);
            if (known.insert(id).second) ids.push_back(id);
            Listed& x = units[id].test;
            const std::string text = l.substr(label + 8, l.rfind('"') - label - 8);
            const auto bar = text.find('|');
            x.name = text.substr(0, bar);
            x.off = l.find(",color=green,") == l.npos;
            if (bar == text.npos) continue;
            const std::string place = text.substr(bar + 1, text.find('|', bar + 1) - bar - 1);
            const auto paren = place.rfind('(');
            if (paren == place.npos) continue;
            x.file = place.substr(0, paren);
            x.line = std::atoi(place.c_str() + paren + 1);
        }
        // The first unit is the program itself and not part of a filter.
        auto path = [&](const Unit& u) {
            std::string name = u.test.name;
            for (auto p = units.find(u.parent); p != units.end() && !p->second.parent.empty(); p = units.find(p->second.parent)) name = p->second.test.name + "/" + name;
            return name;
        };
        // A case that depends on something disabled is never started, nor is what depends on that case.
        std::map<std::string, std::vector<std::string>> inside, dependents;
        std::vector<std::string> todo;
        for (const auto& id : ids) {
            std::size_t above = 0;
            for (auto p = units.find(id); p != units.end() && !p->second.parent.empty(); p = units.find(p->second.parent))
                if (++above > 1000) { b.error = "its answer to --list_content=DOT has a suite inside itself"; return; }
            inside[units[id].parent].push_back(id);
            for (const auto& n : units[id].needs) dependents[n].push_back(id);
        }
        std::set<std::string> waits;
        for (const auto& id : ids) if (units[id].test.off) for (const auto& d : dependents[id]) if (waits.insert(d).second) todo.push_back(d);
        while (!todo.empty()) {
            const std::string id = todo.back();
            todo.pop_back();
            for (const auto* next : {&inside[id], &dependents[id]}) for (const auto& n : *next) if (waits.insert(n).second) todo.push_back(n);
        }
        for (const auto& id : ids) {
            const Unit& u = units[id];
            if (u.suite || u.parent.empty() || u.test.line == 0) continue;
            Listed x = u.test;
            x.name = path(u);
            x.off = x.off || waits.count(id) > 0;
            b.tests.push_back(std::move(x));
        }
        std::map<std::string, std::size_t> number;
        for (std::size_t i = 0; i < ids.size(); ++i) number.emplace(ids[i], i);
        for (const auto& id : ids) {
            const Unit& u = units[id];
            BoostUnit& x = b.units.emplace_back();
            if (u.parent.empty()) continue;
            x.name = path(u);
            if (const auto p = number.find(u.parent); p != number.end()) x.parent = p->second;
            for (const auto& n : u.needs) if (const auto it = number.find(n); it != number.end()) x.needs.push_back(it->second);
        }
        if (b.tests.empty()) notes_.push_back(b.path + " lists no tests at all");
    }

    // Catch2 reads -sr as -s -r.
    static std::vector<std::string> oneByOne(const std::vector<std::string>& args) {
        std::vector<std::string> v;
        for (const auto& a : args) {
            if (a.size() > 2 && a[0] == '-' && a[1] != '-' && a.find_first_of(" :=") == a.npos) for (const char c : a.substr(1)) v.push_back({'-', c});
            else v.push_back(a);
        }
        return v;
    }

    // The test specs in a Catch2 command line, without options and their values.
    static std::vector<std::string> catchSpec(const std::vector<std::string>& args) {
        static const std::set<std::string> takesValue{"-o", "--out", "-r", "--reporter", "-n", "--name", "-x", "--abortx", "-w", "--warn", "-d", "--durations",
                                                      "-D", "--min-duration", "-f", "--input-file", "-c", "--section", "-v", "--verbosity", "--order", "--rng-seed",
                                                      "--colour-mode", "--use-colour", "--wait-for-keypress", "--shard-count", "--shard-index", "--benchmark-samples",
                                                      "--benchmark-resamples", "--benchmark-confidence-interval", "--benchmark-warmup-time",
                                                      "-g", "--generator-index", "-p", "--path-filter", "--premature-exit-guard-file"};
        // The list has only the tests of its shard. Without a fixed order that is a matter of chance since version 3.9.
        std::vector<std::string> spec, shard, fromFile;  // the last: --input-file, a file with specs
        bool sharded = false, fixed = false;
        bool namesAsTags = false;  // adds the tag [#file] to each test, which the spec may ask for
        for (std::size_t i = 0; i < args.size(); ++i) {
            const bool value = takesValue.count(args[i]) && i + 1 < args.size();
            const std::string key = args[i].substr(0, args[i].find_first_of(" :=")), given = value ? args[i + 1] : args[i].substr(std::min(args[i].size(), key.size() + 1));
            sharded |= startsWith(key, "--shard-");
            fixed |= (key == "--order" && !startsWith(given, "rand")) || (key == "--rng-seed" && !given.empty() && std::isdigit(static_cast<unsigned char>(given[0])));
            if (startsWith(key, "--shard-") || key == "--order" || key == "--rng-seed") {
                shard.push_back(args[i]);
                if (value) shard.push_back(given);
            }
            if (key == "-f" || key == "--input-file") {
                fromFile.push_back(args[i]);
                if (value) fromFile.push_back(given);
            }
            if (value) ++i;
            else if (args[i] == "-#" || args[i] == "--filenames-as-tags") namesAsTags = true;
            else if (!args[i].empty() && args[i][0] != '-') spec.push_back(args[i]);
        }
        spec.insert(spec.begin(), fromFile.begin(), fromFile.end());
        if (namesAsTags && !spec.empty()) spec.insert(spec.begin(), "-#");
        if (sharded && fixed) spec.insert(spec.begin(), shard.begin(), shard.end());
        return spec;
    }

    static bool disabledByName(const std::string& listed) {
        const std::string plain = plainGtestName(listed);
        return startsWith(plain, "DISABLED_") || plain.find(".DISABLED_") != plain.npos;
    }

    void listGtest(Binary& b, const CTestEntry* like) {
        const fs::path tmp = scratch_ / "list.json";
        std::error_code ec;
        fs::remove(tmp, ec);
        auto r = start(b, like, {"--gtest_list_tests", "--gtest_filter=*", "--gtest_output=json:" + tmp.string()});
        if (!whyNotListed(b, r)) return;
        if (r.out.find("[==========]") != r.out.npos) { b.error = "it ran its tests instead of listing them"; return; }
        if (fs::exists(tmp)) {
            try {
                const Json j = Json::parse(readFile(tmp));
                for (const auto& s : j["testsuites"].items())
                    for (const auto& t : s["testsuite"].items()) {
                        Listed l;
                        l.name = s["name"].string() + "." + t["name"].string();
                        l.file = t["file"].string();
                        l.line = t["line"].integer();
                        l.off = disabledByName(l.name);
                        b.tests.push_back(std::move(l));
                    }
            } catch (const std::runtime_error&) {
                b.tests.clear();
            }
            fs::remove(tmp, ec);
        }
        if (!b.tests.empty()) return;
        std::string suite;  // older GoogleTest: names only
        for (const auto& l : splitLines(r.out)) {
            std::string t = l.substr(0, l.find("  #"));
            if (startsWith(t, "  ") && !suite.empty()) {
                Listed x;
                x.name = suite + trim(t);
                x.off = disabledByName(x.name);
                b.tests.push_back(std::move(x));
            } else if (endsWith(trim(t), ".") && t.find(' ') == t.npos) suite = trim(t);
        }
        if (b.tests.empty()) notes_.push_back(b.path + " lists no tests at all");
    }

    static bool whyNotListed(Binary& b, const RunResult& r) {
        if (!r.started) b.error = "it could not be started";
        else if (r.timedOut) b.error = "it did not answer in time";
        else if (r.code != 0) b.error = "exit code " + std::to_string(r.code);
        return b.error.empty();
    }

    void listCatch(Binary& b, const CTestEntry* like, std::vector<std::string> spec, std::vector<Listed>& out) {
        auto xml = [&](const std::vector<std::string>& s, bool hidden) {
            auto args = s;
            args.insert(args.end(), {"--list-tests", "--reporter", "xml"});
            auto r = start(b, like, args);
            if (r.out.find("<MatchingTests") == r.out.npos) {
                // The line above the totals. A main() of the project may ignore its arguments.
                if (r.out.find(std::string(79, '=')) == r.out.npos) return false;
                b.error = "it ran its tests instead of listing them";
                return true;
            }
            if (r.out.find("</MatchingTests>") == r.out.npos && r.out.find("<MatchingTests/>") == r.out.npos) { b.error = "it stopped in the middle of its list"; return true; }
            const auto& x = r.out;
            for (std::size_t p = 0; (p = x.find("<TestCase>", p)) != x.npos;) {
                auto e = x.find("</TestCase>", p);
                if (e == x.npos) break;
                Listed l;
                l.name = unescapeXml(between(x, p, e, "Name"));
                l.file = unescapeXml(between(x, p, e, "File"));
                l.line = std::atoi(between(x, p, e, "Line").c_str());
                l.off = hidden;
                out.push_back(std::move(l));
                p = e;
            }
            return true;
        };
        if (xml(spec, false)) {
            if (spec.empty() && b.error.empty()) xml({"[.]"}, true);
            return;
        }
        if (!listCatch2v2(b, like, spec, false, out) || !spec.empty()) return;
        const bool none = out.empty();
        if (listCatch2v2(b, like, {"[.]"}, true, out) && none && out.empty()) notes_.push_back(b.path + " lists no tests at all");
    }

    bool listCatch2v2(Binary& b, const CTestEntry* like, const std::vector<std::string>& spec, bool hidden, std::vector<Listed>& out) {
        auto ask = [&](std::vector<std::string> options) {
            options.insert(options.begin(), spec.begin(), spec.end());
            return start(b, like, options);
        };
        const auto r = ask({"--list-test-names-only"});
        // The exit code is the number of tests listed.
        if (!r.started || r.timedOut) { whyNotListed(b, r); return false; }
        std::vector<Listed> found;
        for (const auto& l : splitLines(r.out))
            if (!trim(l).empty()) {
                Listed x;
                x.name = trim(l);
                x.off = hidden;
                found.push_back(std::move(x));
            }
        // The long list has files and lines, but wraps them at 80 columns.
        const auto full = ask({"--list-tests", "--verbosity", "high"}).out;
        if (full.find("test case") == full.npos && ask({"--list-tests"}).out.find("test case") == std::string::npos) {
            b.error = "it did not answer --list-tests";
            return false;
        }
        std::vector<std::string> blocks;
        for (const auto& l : splitLines(full)) {
            if (startsWith(l, "  ") && l.size() > 2 && l[2] != ' ') blocks.emplace_back();
            else if (startsWith(l, "    ") && !blocks.empty()) blocks.back() += trim(l);
        }
        if (blocks.size() == found.size())
            for (std::size_t i = 0; i < found.size(); ++i) {
                found[i].where = std::move(blocks[i]);
                found[i].where.erase(std::remove(found[i].where.begin(), found[i].where.end(), ' '), found[i].where.end());
            }
        std::move(found.begin(), found.end(), std::back_inserter(out));
        return true;
    }

    // Macros are not expanded, so a test made by a macro of the project is not found in the source.
    // The programs know it all the same, and where it is.
    void nameUnseen() {
        if (ctest_.empty()) return;
        std::set<std::string> started;
        std::vector<std::pair<const Binary*, std::vector<std::string>>> lost;
        for (const auto& b : binaries_) {
            std::vector<std::string> names;
            for (const auto& l : b.tests) {
                const std::string file = l.inSource || l.off || l.file.empty() ? "" : insideTree(slashes(l.file));
                if (!tree_.files.count(file) || startsWith(l.name, "GoogleTestVerification.")) continue;
                const std::string name = (b.gtest ? plainGtestName(l.name) : l.name) + " at " + file + ":" + std::to_string(l.line);
                if (l.inCTest || l.offInCTest) started.insert(name);
                else if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
            }
            lost.emplace_back(&b, std::move(names));
        }
        for (auto& [b, names] : lost) {
            names.erase(std::remove_if(names.begin(), names.end(), [&](const std::string& n) { return started.count(n) > 0; }), names.end());
            if (names.empty()) continue;
            std::string all;
            const std::size_t shown = std::min<std::size_t>(names.size(), 5);
            for (std::size_t i = 0; i < shown; ++i) all += (i ? ", " : "") + brief(names[i]);
            if (shown < names.size()) all += " and " + std::to_string(names.size() - shown) + " more";
            notes_.push_back(b->path + " has tests that CTest does not start and that are not counted here, probably because a macro or RegisterTest() makes them: " + all);
        }
    }

    RecordedTest judge(const SourceTest& t) {
        RecordedTest r;
        r.file = t.file;
        r.line = t.line;
        r.name = t.fullName();
        r.framework = t.framework;
        if (!supported(t.framework)) {
            r.state = State::Unclear;
            r.evidence = "no include leads to GoogleTest, Catch2, doctest or Boost.Test";
            return r;
        }
        auto set = [&](State s, std::string why) {
            if (s < r.state) { r.state = s; r.evidence = std::move(why); }
        };
        if (auto it = notBuilt_.find(t.file); it != notBuilt_.end()) set(State::NotBuilt, "target object " + it->second + " was not built");
        if (!compiled_.count(t.file)) {
            if (r.state == State::NotCompiled) {
                r.evidence = "no target of this build reads the file";
                const auto& by = includedBy(t.file);
                for (const auto& i : by) if (auto it = notBuilt_.find(i); it != notBuilt_.end()) set(State::NotBuilt, "included by " + i + ", but " + it->second + " was not built");
                for (const auto& i : by) if (compiled_.count(i)) set(State::CompiledOut, i + " includes it, but not in this build");
            }
            return r;
        }

        bool undecided = false;
        for (auto& b : binaries_) {
            for (auto& l : b.tests) {
                if (!sameTest(t, l, b)) continue;
                l.inSource = true;
                if (l.off) set(State::Off, "switched off in " + b.path);
                else if (l.inCTest && !l.ran && !l.skipped.empty()) set(State::Skipped, l.skipped);
                else if (l.inCTest) set(State::Runs, b.path);
                else if (ctest_.empty()) {
                    if (r.state <= State::NotInCTest) continue;
                    r.state = State::Unclear;
                    r.evidence = "CTest is switched on but lists no tests; " + advice(b);
                    undecided = true;
                } else if (l.offInCTest) set(State::Off, "CTest has it with DISABLED set");
                else set(State::NotInCTest, "in " + b.path + ", which CTest does not start for this test" + (b.step.empty() ? "" : "; " + advice(b)));
            }
        }
        if (undecided || r.state <= State::NotInCTest) return r;
        if (t.switchedOff() && t.framework == Framework::Catch2 && t.guard.empty()) { set(State::Off, "hidden by its tags " + t.tags); return r; }

        // The same name in the other branch of an #if is this test's twin, not this test.
        if (!t.guard.empty())
            for (const auto& b : binaries_)
                for (const auto& l : b.tests)
                    if (l.line > 0 && isFile(t.file, l.file) && plainGtestName(l.name) == plainGtestName(t.fullName())) {
                        set(State::CompiledOut, "line " + t.guard + "; the build has the one at line " + std::to_string(l.line));
                        return r;
                    }

        // Compiled, but no binary lists it. Look into the objects.
        bool present = false;
        for (const auto& o : byFile_[t.file]) {
            if (!inObject(t, o)) continue;
            present = true;
            const auto lib = library_.find(o);
            const auto held = holders_.find(o);
            if (held == holders_.end()) {
                if (lib != library_.end() && !lib->second.second) set(State::Unclear, "in " + lib->second.first + ", a shared library no test binary links");
                else if (lib != library_.end()) set(State::NotLinked, o + " is in " + lib->second.first + ", which no test binary links");
                else set(State::Unclear, o + " is in no test binary that was built");
                continue;
            }
            const auto broken = std::find_if(held->second.begin(), held->second.end(), [&](const std::string& p) { return !errorOf(p).empty(); });
            if (broken != held->second.end()) set(State::Unclear, *broken + " could not list its tests: " + errorOf(*broken));
            else if (t.needsInstance() && !(lib != library_.end() && lib->second.second && leftOut(t, held->second.front())))
                set(State::Unclear, "compiled into " + held->second.front() + " but not listed; probably never instantiated");
            else if (lib != library_.end() && lib->second.second) set(State::NotLinked, held->second.front() + " links " + lib->second.first + " but does not contain " + fs::path(o).filename().string());
            else set(State::Unclear, "in " + held->second.front() + " but the binary does not list it");
        }
        if (present) return r;
        if (!t.guard.empty()) set(State::CompiledOut, "line " + t.guard);
        else if (t.framework == Framework::Doctest && t.literalName) set(State::CompiledOut, t.needsInstance() ? "a template that nothing instantiates" : "the object does not have it, probably because of DOCTEST_CONFIG_DISABLE");
        else set(State::Unclear, t.literalName ? "file compiled, test not found in the object" : "test name is built by a macro");
        return r;
    }

    // Which checks in the tests did a run reach? A build with --coverage leaves next to each object
    // a .gcno from the compiler and a .gcda from the program. gcov only reads them.
    void readChecks(Record& r) {
        LineCounts lines;
        std::size_t unused = 0, old = 0;
        std::string wrong;
        bool useless = false;           // the program that reads the data does not work at all
        std::set<std::string> unread;  // files with data that nobody could read. They may say that a line was reached
        std::vector<std::string> gcov = opt_.gcov;
        for (const auto& [object, o] : objects_) {
            stopIfAsked();
            const auto matters = [&](const std::string& f) { return !tree_.files.at(f).checks.empty(); };
            if (std::none_of(o.reads.begin(), o.reads.end(), matters)) continue;
            const fs::path at = build_ / object;
            std::error_code ec;
            if (!fs::is_regular_file(fs::path(at).replace_extension(".gcno"), ec)) continue;
            const fs::path data = fs::path(at).replace_extension(".gcda");
            const auto ran = fs::last_write_time(data, ec);
            if (ec) { ++unused; continue; }
            const auto skip = [&] { std::copy_if(o.reads.begin(), o.reads.end(), std::inserter(unread, unread.end()), matters); };
            if (const auto built = fs::last_write_time(at, ec); ec || ran < built) { ++old; skip(); continue; }
            if (useless) { skip(); continue; }
            if (gcov.empty()) gcov = gcovOf(compiler_);
            if (gcov.empty()) { wrong = "there is no gcov next to " + compiler_ + ". Name one with --gcov"; break; }
            std::vector<std::string> argv = gcov;
            argv.insert(argv.end(), {"--stdout", data.string()});
            const auto said = run(argv, scratch_.path(), std::chrono::seconds(300), {}, true);
            if (!said.started || said.timedOut) { wrong = gcov[0] + (said.started ? " took too long" : " could not be started"); useless = true; skip(); continue; }
            LineCounts of;
            std::string why = readGcov(said.out, build_, of);
            if (why.empty() && said.code != 0) why = splitLines(said.out).empty() ? "exit code " + std::to_string(said.code) : splitLines(said.out).front();
            if (why.empty() && of.empty()) why = "nothing";
            if (!why.empty()) { wrong = gcov[0] + " says: " + brief(why) + ". It has to be of the version of the compiler. Name another one with --gcov"; skip(); continue; }
            for (const auto& [file, counts] : of)
                if (const auto rel = insideTree(file); tree_.files.count(rel)) for (const auto& [n, yes] : counts) covered_[rel][n] |= yes;
        }
        if (!wrong.empty()) notes_.push_back("The coverage could not be read, so some checks that nothing reaches are not noticed: " + wrong);
        if (old) notes_.push_back("The coverage of " + std::to_string(old) + (old == 1 ? " object is older than the object" : " objects is older than the objects") + " and was not read. Run ctest again before record");
        if (unused && covered_.empty() && !old && wrong.empty()) notes_.push_back("This build writes coverage, but no test has run yet. Run ctest before record to find checks that nothing reaches");
        r.hasCoverage = !covered_.empty();
        std::map<std::string, std::vector<const RecordedTest*>> tests;
        for (const auto& t : r.tests) tests[t.file].push_back(&t);
        for (const auto& [file, counts] : covered_) {
            const auto& f = tree_.files.at(file);
            for (const auto& c : f.checks) {
                const auto& t = f.tests.at(c.test);
                // The line of TEST() itself also counts when the program registers the test.
                if (tests[file].at(c.test)->state != State::Runs || !anyRan(counts, t.endLine + 1, t.bodyEnd)) continue;
                // GCC may count the end of the loop around it at the last line of a check.
                const auto at = counts.lower_bound(c.line);
                if (at == counts.end() || at->first > c.endLine) continue;  // no code, for example in an #if
                if (at->second) r.checks[file].reached.insert(c.line);
                else if (!unread.count(file)) r.checks[file].missed.insert(c.line);
            }
        }
    }
    static bool anyRan(const std::map<int, bool>& counts, int first, int last) {
        for (auto l = counts.lower_bound(first); l != counts.end() && l->first <= last; ++l) if (l->second) return true;
        return false;
    }

    // Does an object of this file go into the program? In doubt, yes.
    bool mayHold(const Binary& b, const std::string& file) const {
        bool known = false;
        if (const auto objects = byFile_.find(file); objects != byFile_.end())
            for (const auto& o : objects->second)
                if (const auto held = holders_.find(o); held != holders_.end()) {
                    if (std::find(held->second.begin(), held->second.end(), b.path) != held->second.end()) return true;
                    known = true;
                }
        return !known;
    }

    // Is this the file that a program names? The path of one may be the end of that of another.
    bool isFile(const std::string& file, const std::string& listed) {
        const std::string there = insideTree(slashes(listed));
        return isHere(listed) ? there == file : samePath(file, listed);
    }
    // Is the file where the program says? If not, it was built from somewhere else, and only the end of the path counts.
    bool isHere(const std::string& listed) {
        const auto [it, isNew] = here_.try_emplace(listed);
        if (isNew) {
            const std::string there = insideTree(slashes(listed));
            std::error_code ec;
            it->second = !there.empty() && (compiled_.count(there) || fs::is_regular_file(source_ / there, ec));
        }
        return it->second;
    }

    // Every file that includes this one, directly or through others.
    const std::vector<std::string>& includedBy(const std::string& file) {
        auto [it, isNew] = includers_.try_emplace(file);
        if (!isNew) return it->second;
        std::set<std::string> seen{file};
        std::deque<std::string> todo{file};
        while (!todo.empty()) {
            const std::string f = todo.front();
            todo.pop_front();
            for (const auto& i : includersOf(tree_, f))
                if (seen.insert(i).second) { it->second.push_back(i); todo.push_back(i); }
        }
        return it->second;
    }

    std::string errorOf(const std::string& path) const {
        for (const auto& b : binaries_) if (b.path == path) return b.error;
        return "";
    }

    // Does the long list of Catch2 v2 name this test's file and line?
    static bool pointsAt(const Listed& l, const SourceTest& t) {
        std::string base = "/" + t.file.substr(t.file.rfind('/') + 1);
        base.erase(std::remove(base.begin(), base.end(), ' '), base.end());
        const std::string where = slashes(l.where);
        for (int n = t.line; n <= t.endLine; ++n)
            for (const std::string& end : {":" + std::to_string(n), "(" + std::to_string(n) + ")"})  // the second is Visual C++
                if (const auto p = where.find(base + end); p != where.npos) {
                    const auto after = p + base.size() + end.size();
                    if (after >= where.size() || !std::isdigit(static_cast<unsigned char>(where[after]))) return true;
                }
        return false;
    }

    // Two files may use one Catch2 name if they are linked into different programs.
    bool namesakePointsAt(const Listed& l, const SourceTest& t) {
        if (l.where.empty() || pointsAt(l, t)) return false;
        if (catchByName_.empty())
            for (const auto& [_, f] : tree_.files) for (const auto& u : f.tests) if (u.suite.empty()) catchByName_[u.name].push_back(&u);
        const auto it = catchByName_.find(t.name);
        return it != catchByName_.end() && std::any_of(it->second.begin(), it->second.end(), [&](const SourceTest* u) { return u != &t && pointsAt(l, *u); });
    }

    static std::string asciiOnly(std::string s) {
        s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == '?' || static_cast<unsigned char>(c) >= 128; }), s.end());
        return s;
    }

    static bool sameName(const SourceTest& t, const std::string& listed) {
        const bool g = t.framework == Framework::GoogleTest;
        if (t.framework == Framework::Doctest) {
            // Names without a place, from versions before 2.3.6: "  Scenario: x", "x<int>"
            const std::string bare = trim(listed), name = trim(t.name);
            return bare == name || (t.macro.find("_TEMPLATE") != t.macro.npos && startsWith(bare, name + "<"));
        }
        if (listed == t.fullName() || (!g && listed == trim(t.name))) return true;
        if (!g && !t.pattern.empty() && wildcardMatch(t.pattern, listed)) return true;
        return !g && t.parametrised() && startsWith(listed, t.name + " - ");
    }

    // Several tests may begin in one line. The name decides then, if it is that of one of them.
    bool isOfNeighbour(const SourceTest& t, const Listed& l, const std::string& listed) {
        if (sameName(t, listed)) return false;
        const auto& all = tree_.files.at(t.file).tests;
        return std::any_of(all.begin(), all.end(), [&](const SourceTest& u) { return l.line >= u.line && l.line <= u.endLine && sameName(u, listed); });
    }

    bool sameTest(const SourceTest& t, const Listed& l, const Binary& b) {
        const bool g = t.framework == Framework::GoogleTest;
        const std::string listed = g ? plainGtestName(l.name) : l.name;
        if (!l.file.empty() && l.line > 0) {
            const bool here = l.line >= t.line && l.line <= t.endLine;
            if (here && isFile(t.file, l.file)) return !isOfNeighbour(t, l, listed);
            // Letters outside ASCII reach the list in another encoding, or as question marks.
            if (here && !isHere(l.file) && samePath(asciiOnly(t.file), asciiOnly(l.file)) && asciiOnly(listed) == asciiOnly(g ? t.fullName() : t.name)) return true;
            // doctest reports the line, and the file, that instantiates a template.
            if (t.framework == Framework::Doctest && t.needsInstance()) return (startsWith(listed, t.name + "<") || startsWith(listed, "  " + t.name + "<")) && mayHold(b, t.file);
            // Older GoogleTest reports the INSTANTIATE line for TEST_P.
            return g && t.parametrised() && listed == t.fullName() && mayHold(b, t.file);
        }
        return (g || !namesakePointsAt(l, t)) && sameName(t, listed) && mayHold(b, t.file);
    }

    bool inObject(const SourceTest& t, const std::string& object) {
        auto it = bytes_.find(object);
        if (it == bytes_.end()) {
            if (bytes_.size() > 64) bytes_.clear();
            it = bytes_.emplace(object, readFile(build_ / object)).first;
        }
        const std::string& s = it->second;
        if (t.framework == Framework::BoostTest) return namesBoostCase(s, t);
        if (t.framework != Framework::GoogleTest) {
            if (!t.literalName) return false;
            // The whole literal, not a piece of a file name or a longer message. Some versions
            // put "Scenario: " in front or " - " with the type behind it in the same literal.
            for (std::size_t p = 0; (p = s.find(t.name, p)) != s.npos; ++p) {
                const std::size_t end = p + t.name.size();
                if (end >= s.size() || (s[end] != '\0' && !(t.parametrised() && s.compare(end, 3, " - ") == 0))) continue;
                if (p == 0 || !std::isprint(static_cast<unsigned char>(s[p - 1])) || startsWith(t.name, "Scenario: ")) return true;
            }
            return false;
        }
        return namesClass(s, t.suite + "_" + t.name + "_Test");
    }

    // Every case is a class with a function test_method, inside one namespace per suite.
    static bool namesBoostCase(const std::string& s, const SourceTest& t) {
        std::string gcc, msvc = "@";
        const std::string whole = t.name + (t.macro.find("_DATA_") != t.macro.npos ? "case" : "");
        for (std::size_t from = 0; from <= whole.size();) {
            const std::string part = whole.substr(from, whole.find('/', from) - from);
            gcc += std::to_string(part.size()) + part;
            msvc = "@" + part + msvc;
            from += part.size() + 1;
        }
        for (const std::string& name : {gcc + "11test_method", gcc + "I", "test_method" + msvc, "?$" + msvc.substr(1)}) if (s.find(name) != s.npos) return true;
        return t.macro.find("_DATA_") != t.macro.npos && s.find(msvc) != s.npos;
    }

    // Is a mangled name of this class in the object or program?
    static bool namesClass(const std::string& s, const std::string& cls) {
        // Visual C++: ?TestBody@Suite_Name_Test@@ and .?AVSuite_Name_Test@@
        for (const char* before : {"@", ".?AV"}) if (s.find(before + cls + "@") != s.npos) return true;
        const std::string sized = std::to_string(cls.size()) + cls;
        const std::string_view unnamed = "_GLOBAL__N_1";  // an unnamed namespace ends in a digit of its own
        for (std::size_t p = 0; (p = s.find(sized, p)) != s.npos; ++p) {
            if (p == 0 || !std::isdigit(static_cast<unsigned char>(s[p - 1]))) return true;
            if (p >= unnamed.size() && std::string_view(s).substr(p - unnamed.size(), unnamed.size()) == unnamed) return true;
        }
        return false;
    }

    // A TEST_P that is not listed was never instantiated, or the linker dropped it. In the
    // second case the program does not know the class, although it knows those of other tests.
    bool leftOut(const SourceTest& t, const std::string& program) const {
        if (t.framework != Framework::GoogleTest) return false;
        const std::string s = readFile(build_ / program);
        if (namesClass(s, t.suite + "_" + t.name + "_Test")) return false;
        for (const auto& b : binaries_) {
            if (b.path != program) continue;
            for (const auto& l : b.tests) {
                std::string cls = plainGtestName(l.name);
                if (const auto dot = cls.find('.'); dot != cls.npos) cls[dot] = '_';
                if (namesClass(s, cls + "_Test")) return true;
            }
        }
        return false;
    }

    RecordOptions opt_;
    ScratchDir scratch_;
    fs::path build_, source_;
    std::vector<fs::path> testDirs_;  // where CTest has something to read
    fs::path named_;  // the build directory as CMake wrote it, symlinks included
    std::unique_ptr<BuildSystem> builder_;
    std::string ctestProgram_, system_, compiler_;
    std::vector<std::string> cmakeFiles_;
    std::set<std::string> addedOutside_;
    fs::path cmakeModules_;  // what CMake itself brings
    SourceTree tree_;
    std::vector<CTestEntry> ctest_;
    std::vector<Log> logs_;
    std::vector<Listed*> started_;  // by the entry that credit() looks at
    std::optional<std::map<std::string, std::string>> steps_;        // program -> what starts it besides CTest
    std::vector<Binary> binaries_;
    std::map<std::string, Object> objects_;                          // objects that hold tests
    std::map<std::string, std::vector<std::string>> byFile_;         // source file -> objects
    std::map<std::string, std::vector<std::string>> holders_;        // object or library -> test binaries
    std::map<std::string, std::pair<std::string, bool>> library_;    // object -> library, is it static
    std::set<std::string> missing_;                                   // programs that were not built
    std::map<std::string, std::string> notBuilt_;                    // source file -> missing object
    std::map<std::string, bool> here_;                               // files that programs name
    std::map<std::string, std::string> pathCache_, byFoldedName_, bytes_;
    std::map<std::string, std::vector<std::string>> includers_;
    std::map<std::string, std::vector<const SourceTest*>> catchByName_;
    std::set<std::string> compiled_, targets_;
    LineCounts covered_;  // by file in the source
    std::vector<std::string> notes_;
};

const std::pair<State, const char*> kStates[] = {
    {State::Runs, "runs"}, {State::Skipped, "skipped"}, {State::Off, "off"}, {State::NotInCTest, "not-in-ctest"}, {State::NotLinked, "not-linked"},
    {State::CompiledOut, "compiled-out"}, {State::Unclear, "unclear"}, {State::NotBuilt, "not-built"}, {State::NotCompiled, "not-compiled"},
    {State::Replaced, "replaced"}, {State::NoClass, "class-not-collected"}, {State::NotSelected, "not-selected"}, {State::NotRead, "not-read"}, {State::LeftOut, "left-out"}, {State::OtherName, "other-name"}};

}  // namespace

const char* stateId(State s) {
    for (auto [k, v] : kStates) if (k == s) return v;
    return "unclear";
}

State stateFromId(const std::string& id) {
    for (auto [k, v] : kStates) if (id == v) return k;
    throw CannotCheck("unknown state \"" + id + "\" in a record");
}

std::string plainGtestName(const std::string& listed) {
    auto dot = listed.find('.');
    if (dot == listed.npos) return listed;
    std::string suite = listed.substr(0, dot), name = listed.substr(dot + 1);
    if (auto s = name.find('/'); s != name.npos) name.resize(s);
    if (auto s = suite.rfind('/'); s != suite.npos && suite.find_first_not_of("0123456789", s + 1) == suite.npos) suite.resize(s);
    if (auto s = suite.rfind('/'); s != suite.npos) suite.erase(0, s + 1);
    return suite + "." + name;
}

bool gtestFilterMatches(const std::string& filter, const std::string& name) {
    const auto dash = filter.find('-');
    auto any = [&](std::string_view list) {
        while (true) {
            auto c = list.find(':');
            if (wildcardMatch(list.substr(0, c), name)) return true;
            if (c == list.npos) return false;
            list.remove_prefix(c + 1);
        }
    };
    const std::string pos = filter.substr(0, dash);
    if (pos.empty() ? dash == filter.npos : !any(pos)) return false;
    return dash == filter.npos || !any(std::string_view(filter).substr(dash + 1));
}

bool samePath(const std::string& sourceFile, const std::string& listedFile) {
    const std::string s = foldCase(sourceFile);
    std::string l = foldCase(listedFile);
    std::replace(l.begin(), l.end(), '\\', '/');
    while (startsWith(l, "../") || startsWith(l, "./")) l.erase(0, l.find('/') + 1);
    return l == s || endsWith(l, "/" + s) || (!l.empty() && l[0] != '/' && endsWith(s, "/" + l));
}

Record makeRecord(RecordOptions options) {
    Record r;
    fs::path source;
    if (options.build.empty()) {
        std::error_code ec;
        source = fs::canonical(options.source.empty() ? fs::path(".") : options.source, ec);
        if (ec) throw CannotCheck("no source directory at " + options.source.string());
        nameInSource(source, options.scan, r.notes);
        r.build = false;
        r.job = options.job;
        r.system = systemName();
    } else {
        Recorder recorder(options);
        r = recorder.go();
        source = recorder.source();
        options.scan = recorder.scan();
    }
    if (!options.pytest.empty()) recordPytest(source, options, r);
    return r;
}

Json Record::toJson() const {
    Json j = Json::object();
    j.set("format", 1);
    j.set("tool", std::string("rsNeverRan ") + kVersion);
    j.set("job", job);
    j.set("system", system);
    j.set("build", build);
    j.set("pytest", pytest);
    j.set("ctest", usesCTest);
    j.set("log", hasLog);
    if (hasCoverage) {
        Json all = Json::object();
        for (const auto& [file, l] : checks) {
            Json reached = Json::array(), missed = Json::array(), o = Json::object();
            for (const int n : l.reached) reached.push(n);
            for (const int n : l.missed) missed.push(n);
            o.set("reached", std::move(reached));
            o.set("missed", std::move(missed));
            all.set(file, std::move(o));
        }
        j.set("checks", std::move(all));
    }
    Json n = Json::array(), d = Json::array(), h = Json::object(), t = Json::array(), c = Json::array(), g = Json::array();
    for (const auto& x : targets) g.push(x);
    j.set("targets", std::move(g));
    for (const auto& x : cmakeFiles) c.push(x);
    j.set("cmake", std::move(c));
    Json a = Json::array();
    for (const auto& x : addedOutside) a.push(x);
    j.set("adds", std::move(a));
    for (const auto& x : notes) n.push(x);
    for (const auto& x : skippedDirs) d.push(x);
    for (const auto& [k, v] : hashes) h.set(k, v);
    for (const auto& x : tests) {
        Json o = Json::object();
        o.set("file", x.file);
        o.set("line", x.line);
        o.set("name", x.name);
        o.set("framework", frameworkName(x.framework));
        o.set("state", stateId(x.state));
        o.set("evidence", x.evidence);
        t.push(std::move(o));
    }
    j.set("notes", std::move(n));
    j.set("skipped", std::move(d));
    j.set("files", std::move(h));
    j.set("tests", std::move(t));
    return j;
}

Record Record::fromJson(const Json& j, const std::string& where) {
    if (!j.isObject() || j["format"].integer() != 1 || !j["tests"].isArray() || !j["files"].isObject()) throw CannotCheck(where + " is not a record this version can read");
    Record r;
    r.job = j["job"].string();
    r.system = j["system"].string();
    r.build = j["build"].boolean(true);  // 2.0.0 does not say it
    r.pytest = j["pytest"].boolean();
    r.usesCTest = j["ctest"].boolean();
    r.hasLog = j["log"].boolean();
    r.hasCoverage = j["checks"].isObject();
    for (const auto& [file, l] : j["checks"].members()) {
        for (const auto& n : l["reached"].items()) r.checks[file].reached.insert(n.integer());
        for (const auto& n : l["missed"].items()) r.checks[file].missed.insert(n.integer());
    }
    for (const auto& x : j["notes"].items()) r.notes.push_back(x.string());
    for (const auto& x : j["skipped"].items()) r.skippedDirs.push_back(x.string());
    for (const auto& x : j["cmake"].items()) r.cmakeFiles.push_back(x.string());
    for (const auto& x : j["adds"].items()) r.addedOutside.insert(x.string());
    for (const auto& x : j["targets"].items()) r.targets.push_back(x.string());
    for (const auto& [k, v] : j["files"].members()) {
        // report reads these files.
        const fs::path p(k);
        if (k.empty() || k == "." || p.has_root_path() || std::find(p.begin(), p.end(), "..") != p.end()) throw CannotCheck(where + " names a file outside the source: " + k);
        r.hashes[k] = v.string();
    }
    for (const auto& [file, _] : r.checks) if (!r.hashes.count(file)) throw CannotCheck(where + " has checks in " + file + ", which is not among its files");
    for (const auto& x : j["tests"].items()) {
        RecordedTest t;
        t.file = x["file"].string();
        t.line = x["line"].integer();
        t.name = x["name"].string();
        t.state = stateFromId(x["state"].string());
        t.evidence = x["evidence"].string();
        for (auto f : {Framework::GoogleTest, Framework::Catch2, Framework::Doctest, Framework::BoostTest, Framework::Pytest}) if (x["framework"].string() == frameworkName(f)) t.framework = f;
        r.tests.push_back(std::move(t));
    }
    return r;
}

}  // namespace rsnr
