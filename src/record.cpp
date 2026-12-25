// SPDX-License-Identifier: GPL-3.0-or-later
#include "record.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <optional>

#include "version.h"

namespace rsnr {
namespace {

struct Listed {  // one test as a binary reports it
    std::string name;
    std::string file;
    int line = 0;
    std::string where;  // Catch2 v2: "path:line" with other words around it and no spaces
    bool off = false;
    bool inCTest = false;
    bool offInCTest = false;
};

struct Binary {
    std::string path;  // as Ninja names it
    bool gtest = false;
    bool catch2 = false;
    std::string error;  // why it could not be listed
    std::vector<Listed> tests;
};

struct Object {
    std::string path;
    std::vector<std::string> reads;  // files inside the source tree
    bool readsGtest = false;
    bool readsCatch = false;
};

struct CTestEntry {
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

// One entry of CTest's ENVIRONMENT_MODIFICATION, "NAME=operation:value".
void modify(Environment& env, const std::string& entry) {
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
    else if (op == "string_append") now = old + value;
    else if (op == "string_prepend") now = value + old;
    else if (op == "path_list_append") now = old.empty() ? value : old + sep + value;
    else if (op == "path_list_prepend") now = old.empty() ? value : value + sep + old;
    else if (op == "cmake_list_append") now = old.empty() ? value : old + ";" + value;
    else if (op == "cmake_list_prepend") now = old.empty() ? value : value + ";" + old;
    else return;
    env.emplace_back(name, now);
}

class Recorder {
public:
    explicit Recorder(RecordOptions o) : opt_(std::move(o)) {}

    Record go() {
        openBuild();
        requireFinished({});
        opt_.scan.skip = build_;
        tree_ = scanTree(source_, opt_.scan);
        readGraph();
        readCTest();
        for (auto& b : binaries_) list(b);

        Record r;
        r.job = opt_.job;
        r.system = system_;
        r.usesCTest = !ctest_.empty();
        r.skippedDirs = tree_.skippedDirs;
        r.targets.assign(targets_.begin(), targets_.end());
        for (const auto& [_, in] : inputs({"build.ninja"}))
            for (const auto& f : in)
                if (auto rel = insideTree(f); endsWith(rel, "CMakeLists.txt") || endsWith(rel, ".cmake")) r.cmakeFiles.push_back(rel);
        for (const auto& [name, f] : tree_.files) {
            if (f.tests.empty()) continue;
            r.hashes[name] = f.hash;
            for (const auto& t : f.tests) r.tests.push_back(judge(t));
        }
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
        const std::string generator = cacheValue(cache, "CMAKE_GENERATOR");
        if (generator != "Ninja") throw CannotCheck("this build uses the \"" + generator + "\" generator; only \"Ninja\" can be recorded");
        source_ = fs::canonical(opt_.source.empty() ? fs::path(cacheValue(cache, "CMAKE_HOME_DIRECTORY")) : opt_.source, ec);
        if (ec) throw CannotCheck("source directory not found");
        named_ = cacheValue(cache, "CMAKE_CACHEFILE_DIR");
        ninja_ = cacheValue(cache, "CMAKE_MAKE_PROGRAM");
        cmake_ = cacheValue(cache, "CMAKE_COMMAND");
        ctestProgram_ = cacheValue(cache, "CMAKE_CTEST_COMMAND");
        if (ctestProgram_.empty()) ctestProgram_ = (fs::path(cmake_).parent_path() / "ctest").string();
        system_ = systemName();
    }

    std::string ninja(std::vector<std::string> args) const {
        args.insert(args.begin(), ninja_);
        auto r = run(args, build_, std::chrono::seconds(300));
        if (!r.started) throw CannotCheck("cannot start " + ninja_);
        if (r.code != 0) throw CannotCheck("ninja " + args[1] + " failed in " + build_.string());
        return slashes(std::move(r.out));
    }

    // A half-finished build looks exactly like tests lost by the linker, so refuse it.
    void requireFinished(const std::vector<std::string>& targets) const {
        std::vector<std::string> args{"-n"};
        fs::path copy;
        if (fs::exists(build_ / "CMakeFiles/VerifyGlobs.cmake")) {
            // With CONFIGURE_DEPENDS globs, a dry run always stops at "Re-running CMake".
            // Check the globs ourselves, then ask Ninja through a copy of the manifest,
            // which it does not try to regenerate.
            requireFreshConfigure();
            copy = scratch_ / "copy.ninja";
            writeFile(copy, readFile(build_ / "build.ninja"));
            args = {"-f", copy.string(), "-n"};
        }
        args.insert(args.end(), targets.begin(), targets.end());
        const std::string out = ninja(args);
        std::error_code ec;
        if (!copy.empty()) fs::remove(copy, ec);
        if (out.find("ninja: no work to do.") != out.npos) return;
        // Custom targets run every time. Only compiling, linking and configuring count.
        std::vector<std::string> pending;
        bool external = false, custom = false;
        for (const auto& l : splitLines(out)) {
            const auto c = l.find("] ");
            if (!startsWith(l, "[") || c == l.npos) continue;
            const std::string step = l.substr(c + 2);
            const bool compile = startsWith(step, "Building ") && step.find(" object ") != step.npos;
            if (startsWith(step, "Re-running CMake")) unfinished(step);
            if (compile || startsWith(step, "Linking ")) pending.push_back(step);
            else if (step.find(" step for '") != step.npos || startsWith(step, "Completed '")) external = true;
            else custom = true;
        }
        // ExternalProject_Add updates its project every time, so Ninja always wants to link
        // what depends on it. In that case look at the times of the files instead.
        for (const auto& step : pending)
            if (!external || custom || !newerThanInputs(step.substr(step.rfind(' ') + 1))) unfinished(step);
    }
    bool newerThanInputs(const std::string& output) const {
        std::error_code ec;
        const auto made = fs::last_write_time(build_ / output, ec);
        if (ec) return false;
        std::vector<std::string> in;
        for (const auto& [_, files] : inputs({output})) in.insert(in.end(), files.begin(), files.end());
        for (const auto& l : splitLines(ninja({"-t", "deps", output}))) if (startsWith(l, "    ")) in.push_back(trim(l));
        return std::none_of(in.begin(), in.end(), [&](const std::string& f) {
            const auto t = fs::last_write_time(build_ / f, ec);
            return !ec && t > made;  // a missing input is a name without a file
        });
    }
    [[noreturn]] static void unfinished(const std::string& why) {
        throw CannotCheck("the build is not finished, so nothing was recorded. Still to do: " + why);
    }
    void requireFreshConfigure() const {
        run({cmake_, "-P", "CMakeFiles/VerifyGlobs.cmake"}, build_);  // touches a stamp if a glob changed
        const auto made = fs::last_write_time(build_ / "build.ninja");
        for (const auto& [_, in] : inputs({"build.ninja"}))
            for (const auto& f : in) {
                std::error_code ec;
                const auto t = fs::last_write_time(build_ / f, ec);
                if (ec || t > made) unfinished("run CMake again, " + f + (ec ? " is gone" : " changed"));
            }
    }

    void readGraph() {
        std::map<std::string, std::string> rule;
        for (const auto& l : splitLines(ninja({"-t", "targets", "all"})))
            if (auto c = l.rfind(": "); c != l.npos) rule[l.substr(0, c)] = l.substr(c + 2);

        std::map<std::string, Object> objects;
        std::vector<std::string> unbuilt, linked;
        for (const auto& [t, r] : rule) {
            if (startsWith(r, "CXX_COMPILER__") || startsWith(r, "CUDA_COMPILER__") || startsWith(r, "OBJCXX_COMPILER__")) objects[t].path = t;
            else if (r.find("_LINKER__") != r.npos) linked.push_back(t);
        }
        for (const auto& [t, _] : objects)  // some/dir/CMakeFiles/NAME.dir/file.o
            if (const auto e = t.find(".dir/"); e != t.npos) targets_.insert(t.substr(0, e).substr(t.substr(0, e).rfind('/') + 1));
        // Which files each object read, from the compiler's own dependency output.
        std::set<std::string> valid;
        Object* cur = nullptr;
        for (const auto& l : splitLines(ninja({"-t", "deps"}))) {
            if (l.empty()) { cur = nullptr; continue; }
            if (l[0] != ' ') {
                cur = nullptr;
                auto c = l.find(": #deps ");
                if (c == l.npos || !endsWith(l, "(VALID)")) continue;
                auto it = objects.find(l.substr(0, c));
                if (it == objects.end() || !fs::exists(build_ / it->first)) continue;
                valid.insert(it->first);
                cur = &it->second;
                continue;
            }
            if (!cur) continue;
            const std::string f = trim(l);
            if (endsWith(f, "gtest/gtest.h")) cur->readsGtest = true;
            if (f.find("catch2/") != f.npos || endsWith(f, "catch.hpp") || endsWith(f, "catch_amalgamated.hpp")) cur->readsCatch = true;
            const std::string rel = insideTree(f);
            if (!rel.empty() && tree_.files.count(rel)) cur->reads.push_back(rel);
        }
        for (const auto& [t, _] : objects) if (!valid.count(t)) unbuilt.push_back(t);
        for (const auto& [o, in] : inputs(unbuilt))
            for (const auto& f : in)
                if (auto rel = insideTree(f); !rel.empty()) notBuilt_.emplace(rel, o);

        // Visual C++ lists what a source file includes, but not the source file.
        for (const auto& [o, in] : inputs({valid.begin(), valid.end()}))
            for (const auto& f : in)
                if (auto rel = insideTree(f); !rel.empty() && tree_.files.count(rel))
                    if (auto& reads = objects[o].reads; std::find(reads.begin(), reads.end(), rel) == reads.end()) reads.push_back(rel);

        for (auto& [path, o] : objects) {
            bool bearing = false;
            for (const auto& f : o.reads) {
                compiled_.insert(f);
                for (auto& t : tree_.files.at(f).tests) {
                    if (t.framework == Framework::Unknown) {  // the compiler knows better than our include search
                        if (!t.suite.empty() && o.readsGtest) t.framework = Framework::GoogleTest;
                        if (t.suite.empty() && o.readsCatch) t.framework = Framework::Catch2;
                    }
                    if (t.framework == Framework::GoogleTest || t.framework == Framework::Catch2) bearing = true;
                }
                byFile_[f].push_back(path);
            }
            if (bearing) objects_.emplace(path, o);
        }

        const auto in = inputs(linked);
        std::vector<std::string> existing;
        for (const auto& t : linked) {
            if (rule[t].find("_EXECUTABLE_LINKER__") == rule[t].npos) continue;
            Binary b;
            b.path = t;
            std::set<std::string> seen{t};
            std::deque<std::string> todo{t};
            while (!todo.empty()) {
                auto it = in.find(todo.front());
                todo.pop_front();
                if (it == in.end()) continue;
                for (const auto& i : it->second) {
                    if (!seen.insert(i).second) continue;
                    if (auto o = objects_.find(i); o != objects_.end()) {
                        for (const auto& f : o->second.reads)
                            for (const auto& s : tree_.files.at(f).tests) {
                                b.gtest |= s.framework == Framework::GoogleTest;
                                b.catch2 |= s.framework == Framework::Catch2;
                            }
                    }
                    if (in.count(i)) todo.push_back(i);
                }
            }
            if ((!b.gtest && !b.catch2) || !isProgram(t)) continue;
            for (const auto& s : seen) holders_[s].push_back(t);
            existing.push_back(t);
            binaries_.push_back(std::move(b));
        }
        for (const auto& t : linked)
            if (rule[t].find("_EXECUTABLE_LINKER__") == rule[t].npos)
                if (auto it = in.find(t); it != in.end())
                    for (const auto& i : it->second)
                        if (objects_.count(i)) library_[i] = {t, rule[t].find("_STATIC_LIBRARY_LINKER__") != rule[t].npos};
        // Targets outside "all" may be present but stale.
        if (!existing.empty()) requireFinished(existing);
    }

    // Ninja also names generated .cmake files as outputs of the link step, and
    // some outputs a second time by absolute path.
    bool isProgram(const std::string& target) const {
        const fs::path p(target);
        if (p.is_absolute() && (startsWith(foldCase(target), foldCase(build_.generic_string() + "/")) || startsWith(foldCase(target), foldCase(named_.generic_string() + "/")))) return false;
        return p.extension() != ".cmake" && isExecutable(build_ / p);
    }

    // Direct inputs, without order-only ones.
    std::map<std::string, std::vector<std::string>> inputs(const std::vector<std::string>& targets) const {
        std::map<std::string, std::vector<std::string>> m;
        for (std::size_t i = 0; i < targets.size();) {
            std::vector<std::string> args{"-t", "query"};
            // Windows allows 32767 characters in a command line.
            for (std::size_t length = 0; i < targets.size() && length < 24000; ++i) {
                args.push_back(targets[i]);
                length += targets[i].size() + 3;
            }
            std::string at;
            bool in = false;
            for (const auto& l : splitLines(ninja(args))) {
                if (l.empty()) continue;
                if (l[0] != ' ') { at = l.substr(0, l.size() - 1); in = false; }
                else if (startsWith(l, "  input:")) in = true;
                else if (startsWith(l, "    ") && in) {
                    std::string f = l.substr(4);
                    if (startsWith(f, "|| ")) continue;
                    if (startsWith(f, "| ")) f = f.substr(2);
                    m[at].push_back(f);
                } else in = false;
            }
        }
        return m;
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
        }
    }

    void readCTest(const fs::path& dir) {
        std::vector<std::string> args{ctestProgram_, "--show-only=json-v1"};
        args.insert(args.end(), opt_.ctestArgs.begin(), opt_.ctestArgs.end());
        auto r = run(args, dir, std::chrono::seconds(300));
        if (!r.started) throw CannotCheck("cannot start " + ctestProgram_);
        Json j;
        try {
            // CTestCustom and friends may print before the JSON starts.
            const auto at = startsWith(r.out, "{") ? 0 : r.out.find("\n{");
            j = Json::parse(at == r.out.npos ? std::string_view(r.out) : std::string_view(r.out).substr(at));
        } catch (const std::runtime_error& e) {
            throw CannotCheck(std::string("CTest did not list its tests: ") + e.what());
        }
        for (const auto& t : j["tests"].items()) {
            CTestEntry c;
            for (const auto& a : t["command"].items()) c.command.push_back(a.string());
            for (const auto& p : t["properties"].items()) {
                const auto& name = p["name"].string();
                if (name == "WORKING_DIRECTORY") c.cwd = p["value"].string();
                if (name == "DISABLED") c.disabled = p["value"].boolean();
                if (name == "ENVIRONMENT")
                    for (const auto& e : p["value"].items())
                        if (const auto eq = e.string().find('='); eq != std::string::npos) c.env.emplace_back(e.string().substr(0, eq), e.string().substr(eq + 1));
            }
            for (const auto& p : t["properties"].items())
                if (p["name"].string() == "ENVIRONMENT_MODIFICATION") for (const auto& e : p["value"].items()) modify(c.env, e.string());
            // CTest leaves the command out when the program is missing. It fails on such a
            // test itself, so this is a half-built tree and not a lost test.
            if (c.command.empty() && !c.disabled) unfinished("CTest cannot find the program for its test " + t["name"].string());
            ctest_.push_back(std::move(c));
        }
    }

    // Did the project call enable_testing()? Then an empty list is no plan but a question.
    bool usesTesting() const { return !testDirs_.empty(); }

    // Position of the binary in a CTest command, wrappers included.
    static std::optional<std::size_t> findBinary(const CTestEntry& c, const std::string& full) {
        for (std::size_t i = 0; i < c.command.size(); ++i) {
            const std::string word = foldCase(slashes(c.command[i]));
            if (word == full) return i;
            // A target with a VERSION is built as name-1.2 and started through a link called name.
            std::error_code ec;
            if (fs::is_symlink(c.command[i], ec) && fs::equivalent(c.command[i], full, ec)) return i;
            auto p = word.find(full);
            if (p == std::string::npos) continue;
            auto after = p + full.size();
            if (after == word.size() || !(std::isalnum(static_cast<unsigned char>(word[after])) || word[after] == '_' || word[after] == '-')) return i;
        }
        return std::nullopt;
    }

    RunResult start(const Binary& b, const CTestEntry* like, std::vector<std::string> args) const {
        const fs::path full = build_ / b.path;
        std::vector<std::string> argv{full.string()};
        argv.insert(argv.end(), args.begin(), args.end());
        fs::path cwd = like && !like->cwd.empty() && fs::is_directory(like->cwd) ? fs::path(like->cwd) : full.parent_path();
        return run(argv, cwd, opt_.listTimeout, like ? like->env : Environment{});
    }

    void list(Binary& b) {
        std::vector<std::pair<const CTestEntry*, std::size_t>> starts;
        for (const auto& c : ctest_) {
            auto at = findBinary(c, foldCase((build_ / b.path).generic_string()));
            if (!at) at = findBinary(c, foldCase((named_ / b.path).generic_string()));
            if (at) starts.emplace_back(&c, *at);
        }
        const CTestEntry* like = starts.empty() ? nullptr : starts.front().first;

        if (b.gtest) listGtest(b, like);
        if (b.catch2 && b.error.empty()) listCatch(b, like, {}, b.tests);
        if (!b.error.empty()) {
            notes_.push_back(b.path + " could not list its tests: " + b.error);
            return;
        }

        // --direct NAME works with and without .exe.
        const bool direct = std::any_of(opt_.direct.begin(), opt_.direct.end(), [&](const std::string& d) {
            const fs::path p(b.path);
            return slashes(d) == b.path || d == p.filename().string() || (p.extension() == ".exe" && d == p.stem().string());
        });
        if (direct || (ctest_.empty() && !usesTesting())) {
            for (auto& t : b.tests) t.inCTest = true;
            return;
        }
        if (ctest_.empty()) return;
        credit(b, starts);
    }

    void credit(Binary& b, const std::vector<std::pair<const CTestEntry*, std::size_t>>& starts) {
        std::map<std::string, std::vector<Listed*>> byName;
        for (auto& t : b.tests) byName[noBackslash(t.name)].push_back(&t);
        auto mark = [](Listed& t, bool disabled, bool alsoOff) {
            if (disabled) t.offInCTest = true;
            else { t.inCTest = true; if (alsoOff) t.off = false; }
        };
        int relisted = 0;
        for (const auto& [c, at] : starts) {
            std::string filter;
            bool alsoOff = false;
            std::vector<std::string> rest;
            for (const auto& [k, v] : c->env) if (k == "GTEST_FILTER") filter = v.value_or("");
            for (std::size_t i = at + 1; i < c->command.size(); ++i) {
                const auto& a = c->command[i];
                if (startsWith(a, "--gtest_filter=")) filter = a.substr(15);
                else if (startsWith(a, "--gtest_also_run_disabled_tests")) alsoOff = true;
                else rest.push_back(a);
            }
            if (b.gtest && !filter.empty()) {
                if (filter.find_first_of("*?:-") == filter.npos) {
                    if (auto it = byName.find(noBackslash(filter)); it != byName.end()) for (auto* t : it->second) mark(*t, c->disabled, alsoOff);
                } else {
                    for (auto& t : b.tests) if (gtestFilterMatches(filter, t.name)) mark(t, c->disabled, alsoOff);
                }
                continue;
            }
            if (std::any_of(rest.begin(), rest.end(), [](const std::string& a) { return startsWith(a, "--list-") || a == "--gtest_list_tests"; })) continue;
            const auto spec = b.catch2 ? catchSpec(rest) : std::vector<std::string>{};
            if (spec.empty()) {
                for (auto& t : b.tests) mark(t, c->disabled, alsoOff);
                continue;
            }
            bool found = false;
            for (const auto& a : spec)
                if (auto it = byName.find(noBackslash(a)); it != byName.end()) {
                    for (auto* t : it->second) { mark(*t, c->disabled, true); }
                    found = true;
                }
            if (found) continue;
            // A tag or wildcard: let Catch2 resolve its own spec.
            std::vector<Listed> chosen;
            if (++relisted <= 50) listCatch(b, c, spec, chosen);
            if (relisted > 50 || !b.error.empty()) {
                b.error.clear();
                notes_.push_back(b.path + ": some CTest entries use a test spec that could not be resolved; all its tests are counted as started");
                for (auto& t : b.tests) mark(t, c->disabled, false);
                continue;
            }
            for (const auto& x : chosen)
                if (auto it = byName.find(noBackslash(x.name)); it != byName.end()) for (auto* t : it->second) mark(*t, c->disabled, true);
        }
    }

    // The test specs in a Catch2 command line, without options and their values.
    static std::vector<std::string> catchSpec(const std::vector<std::string>& args) {
        static const std::set<std::string> takesValue{"-o", "--out", "-r", "--reporter", "-n", "--name", "-x", "--abortx", "-w", "--warn", "-d", "--durations",
                                                      "-D", "--min-duration", "-f", "--input-file", "-c", "--section", "-v", "--verbosity", "--order", "--rng-seed",
                                                      "--colour-mode", "--use-colour", "--wait-for-keypress", "--shard-count", "--shard-index", "--benchmark-samples",
                                                      "--benchmark-resamples", "--benchmark-confidence-interval", "--benchmark-warmup-time"};
        std::vector<std::string> spec;
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (takesValue.count(args[i])) ++i;
            else if (!args[i].empty() && args[i][0] != '-') spec.push_back(args[i]);
        }
        return spec;
    }

    void listGtest(Binary& b, const CTestEntry* like) {
        const fs::path tmp = scratch_ / "list.json";
        std::error_code ec;
        fs::remove(tmp, ec);
        auto r = start(b, like, {"--gtest_list_tests", "--gtest_output=json:" + tmp.string()});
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
                        const std::string plain = plainGtestName(l.name);
                        l.off = startsWith(plain, "DISABLED_") || plain.find(".DISABLED_") != plain.npos;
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
                const std::string plain = plainGtestName(x.name);
                x.off = startsWith(plain, "DISABLED_") || plain.find(".DISABLED_") != plain.npos;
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
            if (r.out.find("<MatchingTests") == r.out.npos) return false;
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
            if (spec.empty()) xml({"[.]"}, true);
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
        if (found.empty() && full.find("test case") == full.npos && ask({"--list-tests"}).out.find("test case") == std::string::npos) {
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

    RecordedTest judge(const SourceTest& t) {
        RecordedTest r;
        r.file = t.file;
        r.line = t.line;
        r.name = t.fullName();
        r.framework = t.framework;
        if (t.framework != Framework::GoogleTest && t.framework != Framework::Catch2) {
            r.state = State::Unclear;
            r.evidence = t.framework == Framework::Doctest ? "doctest is not supported" : "no include leads to GoogleTest or Catch2";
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
        for (const auto& b : binaries_) {
            for (const auto& l : b.tests) {
                if (!sameTest(t, l)) continue;
                if (l.off) set(State::Off, "switched off in " + b.path);
                else if (l.inCTest) set(State::Runs, b.path);
                else if (ctest_.empty()) {
                    if (r.state <= State::NotInCTest) continue;
                    r.state = State::Unclear;
                    r.evidence = "CTest is switched on but lists no tests; if CI starts " + b.path + " itself, record with --direct " + fs::path(b.path).filename().string();
                    undecided = true;
                } else if (l.offInCTest) set(State::Off, "CTest has it with DISABLED set");
                else set(State::NotInCTest, "in " + b.path + ", which CTest does not start for this test");
            }
        }
        if (undecided || r.state <= State::NotInCTest) return r;
        if (t.switchedOff() && t.framework == Framework::Catch2 && t.guard.empty()) { set(State::Off, "hidden by its tags " + t.tags); return r; }

        // The same name in the other branch of an #if is this test's twin, not this test.
        if (!t.guard.empty())
            for (const auto& b : binaries_)
                for (const auto& l : b.tests)
                    if (l.line > 0 && samePath(t.file, l.file) && plainGtestName(l.name) == plainGtestName(t.fullName())) {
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
            else if (t.parametrised() && !(lib != library_.end() && lib->second.second && leftOut(t, held->second.front())))
                set(State::Unclear, "compiled into " + held->second.front() + " but not listed; probably never instantiated");
            else if (lib != library_.end() && lib->second.second) set(State::NotLinked, held->second.front() + " links " + lib->second.first + " but does not contain " + fs::path(o).filename().string());
            else set(State::Unclear, "in " + held->second.front() + " but the binary does not list it");
        }
        if (present) return r;
        if (!t.guard.empty()) set(State::CompiledOut, "line " + t.guard);
        else set(State::Unclear, t.literalName ? "file compiled, test not found in the object" : "test name is built by a macro");
        return r;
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

    bool sameTest(const SourceTest& t, const Listed& l) {
        const bool g = t.framework == Framework::GoogleTest;
        const std::string listed = g ? plainGtestName(l.name) : l.name;
        if (!l.file.empty() && l.line > 0) {
            if (samePath(t.file, l.file) && l.line >= t.line && l.line <= t.endLine) return true;
            // Older GoogleTest reports the INSTANTIATE line for TEST_P.
            return g && t.parametrised() && listed == t.fullName();
        }
        if (!g && namesakePointsAt(l, t)) return false;
        if (listed == t.fullName() || (!g && listed == trim(t.name))) return true;
        if (!g && !t.pattern.empty() && wildcardMatch(t.pattern, listed)) return true;
        return !g && t.parametrised() && startsWith(listed, t.name + " - ");
    }

    bool inObject(const SourceTest& t, const std::string& object) {
        auto it = bytes_.find(object);
        if (it == bytes_.end()) {
            if (bytes_.size() > 64) bytes_.clear();
            it = bytes_.emplace(object, readFile(build_ / object)).first;
        }
        const std::string& s = it->second;
        if (t.framework == Framework::Catch2) {
            if (!t.literalName) return false;
            // The whole literal, not a piece of a file name or a longer message.
            std::string lit = t.name;
            if (startsWith(lit, "Scenario: ") && t.macro.find("SCENARIO") != t.macro.npos) lit.erase(0, 10);
            lit += '\0';
            for (std::size_t p = 0; (p = s.find(lit, p)) != s.npos; ++p)
                if (p == 0 || !std::isprint(static_cast<unsigned char>(s[p - 1]))) return true;
            return false;
        }
        return namesClass(s, t.suite + "_" + t.name + "_Test");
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
    std::string ninja_, cmake_, ctestProgram_, system_;
    SourceTree tree_;
    std::vector<CTestEntry> ctest_;
    std::vector<Binary> binaries_;
    std::map<std::string, Object> objects_;                          // objects that hold tests
    std::map<std::string, std::vector<std::string>> byFile_;         // source file -> objects
    std::map<std::string, std::vector<std::string>> holders_;        // object or library -> test binaries
    std::map<std::string, std::pair<std::string, bool>> library_;    // object -> library, is it static
    std::map<std::string, std::string> notBuilt_;                    // source file -> missing object
    std::map<std::string, std::string> pathCache_, byFoldedName_, bytes_;
    std::map<std::string, std::vector<std::string>> includers_;
    std::map<std::string, std::vector<const SourceTest*>> catchByName_;
    std::set<std::string> compiled_, targets_;
    std::vector<std::string> notes_;
};

const std::pair<State, const char*> kStates[] = {
    {State::Runs, "runs"}, {State::Off, "off"}, {State::NotInCTest, "not-in-ctest"}, {State::NotLinked, "not-linked"},
    {State::CompiledOut, "compiled-out"}, {State::Unclear, "unclear"}, {State::NotBuilt, "not-built"}, {State::NotCompiled, "not-compiled"}};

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
    if (!pos.empty() && !any(pos)) return false;
    return dash == filter.npos || !any(std::string_view(filter).substr(dash + 1));
}

bool samePath(const std::string& sourceFile, const std::string& listedFile) {
    const std::string s = foldCase(sourceFile);
    std::string l = foldCase(listedFile);
    std::replace(l.begin(), l.end(), '\\', '/');
    while (startsWith(l, "../") || startsWith(l, "./")) l.erase(0, l.find('/') + 1);
    return l == s || endsWith(l, "/" + s) || (!l.empty() && l[0] != '/' && endsWith(s, "/" + l));
}

Record makeRecord(RecordOptions options) { return Recorder(std::move(options)).go(); }

Json Record::toJson() const {
    Json j = Json::object();
    j.set("format", 1);
    j.set("tool", std::string("rsNeverRan ") + kVersion);
    j.set("job", job);
    j.set("system", system);
    j.set("ctest", usesCTest);
    Json n = Json::array(), d = Json::array(), h = Json::object(), t = Json::array(), c = Json::array(), g = Json::array();
    for (const auto& x : targets) g.push(x);
    j.set("targets", std::move(g));
    for (const auto& x : cmakeFiles) c.push(x);
    j.set("cmake", std::move(c));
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
    r.usesCTest = j["ctest"].boolean();
    for (const auto& x : j["notes"].items()) r.notes.push_back(x.string());
    for (const auto& x : j["skipped"].items()) r.skippedDirs.push_back(x.string());
    for (const auto& x : j["cmake"].items()) r.cmakeFiles.push_back(x.string());
    for (const auto& x : j["targets"].items()) r.targets.push_back(x.string());
    for (const auto& [k, v] : j["files"].members()) r.hashes[k] = v.string();
    for (const auto& x : j["tests"].items()) {
        RecordedTest t;
        t.file = x["file"].string();
        t.line = x["line"].integer();
        t.name = x["name"].string();
        t.state = stateFromId(x["state"].string());
        t.evidence = x["evidence"].string();
        for (auto f : {Framework::GoogleTest, Framework::Catch2, Framework::Doctest}) if (x["framework"].string() == frameworkName(f)) t.framework = f;
        r.tests.push_back(std::move(t));
    }
    return r;
}

}  // namespace rsnr
