// SPDX-License-Identifier: GPL-3.0-or-later
// CMake's Makefile generators. make itself is never started: it cannot say which files it
// would read, and after a first build a dry run does not know the headers yet.
#include <algorithm>
#include <deque>
#include <iterator>
#include <set>

#include "buildsystem.h"

namespace rsnr {
namespace {

using Kind = BuildGraph::Kind;

struct Rule {
    std::string target;
    std::vector<std::string> needs;
    std::string recipe;
};

// CMake writes one prerequisite per line and repeats the target.
std::vector<Rule> readRules(const std::string& text) {
    std::vector<Rule> rules;
    std::map<std::string, std::size_t> known;
    std::size_t at = 0;
    bool any = false;
    for (const auto& l : splitLines(text)) {
        if (!l.empty() && l[0] == '\t') {
            if (any) rules[at].recipe += l + "\n";
            continue;
        }
        if (l.empty() || l[0] == '#' || l[0] == '.') continue;
        std::size_t c = 0;  // the colon after the target, not the one of a drive
        while ((c = l.find(':', c)) != l.npos && c + 1 < l.size() && l[c + 1] != ' ') ++c;
        if (c == l.npos) continue;
        const std::string target = makeWord(trim(std::string_view(l).substr(0, c)));
        const auto [it, isNew] = known.try_emplace(target, rules.size());
        if (isNew) rules.push_back({target, {}, ""});
        at = it->second;
        any = true;
        if (std::string need = makeWord(trim(std::string_view(l).substr(c + 1))); !need.empty()) rules[at].needs.push_back(std::move(need));
    }
    return rules;
}

// The quoted words of set(NAME ...) in a file that CMake generated, line by line.
std::vector<std::vector<std::string>> setLines(const std::string& text, const std::string& name) {
    std::vector<std::vector<std::string>> v;
    bool in = false;
    for (const auto& l : splitLines(text)) {
        if (!in) { in = trim(l) == "set(" + name; continue; }
        if (trim(l) == ")") break;
        std::vector<std::string> words;
        for (std::size_t i = 0; (i = l.find('"', i)) != l.npos; ++i) {
            std::string w;
            for (++i; i < l.size() && l[i] != '"'; ++i) {
                if (l[i] == '\\' && i + 1 < l.size()) ++i;
                w += l[i];
            }
            words.push_back(std::move(w));
        }
        if (!words.empty()) v.push_back(std::move(words));
    }
    return v;
}

class Makefiles : public BuildSystem {
public:
    explicit Makefiles(const BuildDir& d) : dir_(d), times_(d.path) {
        for (auto& r : readRules(read("CMakeFiles/Makefile2"))) needs_.emplace(std::move(r.target), std::move(r.needs));
        for (const auto& line : splitLines(read("CMakeFiles/TargetDirectories.txt"))) {
            const std::string target = inBuild(trim(line));
            if (!target.empty() && fs::exists(dir_.path / target / "build.make")) readTarget(target);
        }
    }

    std::vector<Step> customSteps() const override {
        std::vector<Step> v;
        for (const auto& line : splitLines(read("CMakeFiles/TargetDirectories.txt"))) {
            const std::string target = inBuild(trim(line));
            if (target.empty() || !fs::exists(dir_.path / target / "build.make")) continue;
            // Every line has a shell of its own, but nmake stays in the directory of the line before.
            const bool stays = startsWith(dir_.generator, "NMake");
            std::string all;
            for (const auto& l : splitLines(read(target + "/build.make"))) {
                if (!startsWith(l, "\t")) continue;
                all += slashes(l.substr(std::min(l.size(), l.find_first_not_of("\t@")))) + "\n";
                if (stays) continue;
                v.push_back({fs::path(target).stem().string(), all});
                all.clear();
            }
            if (stays) v.push_back({fs::path(target).stem().string(), all});
        }
        return v;
    }

    BuildGraph graph() const override {
        BuildGraph g = graph_;
        dropOtherLanguages(g);
        if (!checksCMake()) g.cmakeFiles = listFilesOfDirectories(dir_);
        else for (const auto& w : setLines(read("CMakeFiles/Makefile.cmake"), "CMAKE_MAKEFILE_DEPENDS")) g.cmakeFiles.push_back(slashes(w[0]));
        return g;
    }

    void requireFinished(const std::vector<std::string>& outputs) const override {
        requireFreshConfigure();
        // sub/all needs sub/CMakeFiles/NAME.dir/all, which needs the targets it links.
        std::deque<std::string> todo;
        if (outputs.empty()) todo.push_back("all");
        for (const auto& o : outputs) todo.push_back(targetOf_.at(o) + "/all");
        std::set<std::string> seen(todo.begin(), todo.end());
        while (!todo.empty()) {
            const std::string at = todo.front();
            todo.pop_front();
            if (const auto t = targets_.find(at.substr(0, at.rfind('/') == at.npos ? 0 : at.rfind('/'))); t != targets_.end()) {
                for (const auto& o : t->second.objects) {
                    const auto& object = graph_.objects.at(o);
                    times_.requireFresh("Building object ", o, object.inputs, false);
                    times_.requireFresh("Building object ", o, object.reads, true);
                }
                for (const auto& l : t->second.linked) times_.requireFresh("Linking ", l, graph_.linked.at(l).inputs, false);
            }
            if (const auto n = needs_.find(at); n != needs_.end())
                for (const auto& next : n->second) if (seen.insert(next).second) todo.push_back(next);
        }
    }

private:
    struct Target { std::vector<std::string> objects, linked; };

    std::string read(const std::string& name) const { return readFile(dir_.path / name); }

    std::string inBuild(const std::string& p) const { return withoutBuildDir(dir_, p); }

    void readTarget(const std::string& name) {  // sub/CMakeFiles/NAME.dir
        Target& t = targets_[name];
        const std::string info = read(name + "/DependInfo.cmake");
        const fs::path here = fs::path(name).parent_path().parent_path();  // the compiler runs in sub/

        auto add = [&](const std::string& source, const std::string& object) -> BuildGraph::Object& {
            const auto [it, isNew] = graph_.objects.try_emplace(object);
            auto& o = it->second;
            if (!isNew) { o.inputs.push_back(source); return o; }  // its precompiled header has a line too
            o.inputs = {source, name + "/flags.make"};
            o.built = fs::exists(dir_.path / object);
            t.objects.push_back(object);
            return o;
        };
        std::map<std::string, std::vector<std::string>> collected;  // CMake's own copy, made at the start of the next build
        auto fromCMake = [&](const std::string& file, const std::string& object) {
            if (collected.empty() && fs::exists(dir_.path / name / file)) {
                std::vector<std::string>* cur = nullptr;
                for (const auto& l : splitLines(read(name + "/" + file))) {
                    if (l.empty() || l[0] == '#') continue;
                    if (l[0] != ' ') cur = &collected[inBuild(l)];
                    else if (cur) cur->push_back(slashes(l.substr(1)));
                }
            }
            const auto it = collected.find(object);
            if (it == collected.end()) throw CannotCheck("no list of the files that went into " + object);
            return it->second;
        };
        for (const auto& w : setLines(info, "CMAKE_DEPENDS_DEPENDENCY_FILES")) {
            if (w.size() < 4 || w[0].empty()) continue;  // without a source it is about the linker
            const std::string object = inBuild(w[1]);
            auto& o = add(slashes(w[0]), object);
            if (!o.built) continue;
            if (!fs::exists(dir_.path / inBuild(w[3]))) { o.reads = fromCMake("compiler_depend.internal", object); continue; }
            const std::string text = read(inBuild(w[3]));
            for (auto& f : w[2] == "gcc" ? readDepfile(text) : splitLines(text)) {
                f = slashes(trim(f));
                if (!f.empty()) o.reads.push_back(fs::path(f).is_absolute() ? f : (here / f).generic_string());
            }
        }
        // CMake before 3.20, or with CMAKE_DEPENDS_USE_COMPILER off, looks for the headers itself.
        collected.clear();
        for (const auto& language : setLines(info, "CMAKE_DEPENDS_LANGUAGES"))
            for (const auto& w : setLines(info, "CMAKE_DEPENDS_CHECK_" + language[0])) {
                if (w.size() < 2) continue;
                const std::string object = inBuild(w[1]);
                auto& o = add(slashes(w[0]), object);
                if (o.built) o.reads = fromCMake("depend.internal", object);
            }

        for (auto& r : readRules(read(name + "/build.make"))) {
            if (const auto o = graph_.objects.find(inBuild(r.target)); o != graph_.objects.end())
                for (const auto& n : r.needs) if (n.find("cmake_pch.") != n.npos) o->second.inputs.push_back(inBuild(n));
            // A link step depends on the makefile it is written in.
            if (std::find(r.needs.begin(), r.needs.end(), name + "/build.make") == r.needs.end() || r.target.find("CMakeRelink.dir") != r.target.npos) continue;
            const auto kind = linkKind(name, r.recipe);
            if (!kind) continue;
            const std::string output = inBuild(r.target);
            auto& l = graph_.linked[output];
            l.kind = *kind;
            for (const auto& n : r.needs) if (!endsWith(n, "/compiler_depend.ts")) l.inputs.push_back(inBuild(n));
            t.linked.push_back(output);
            targetOf_[output] = name;
        }
    }

    std::optional<Kind> linkKind(const std::string& target, const std::string& recipe) const {
        if (const auto at = recipe.find("\"Linking "); at != recipe.npos) {
            const std::string what = recipe.substr(at, recipe.find('\n', at) - at);
            if (what.find(" executable ") != what.npos) return Kind::Program;
            if (what.find(" static library ") != what.npos) return Kind::StaticLibrary;
            if (what.find(" shared ") != what.npos) return Kind::SharedLibrary;
            return std::nullopt;  // "Linking CUDA device code"
        }
        // RULE_MESSAGES may be off. NMake has the linker call in the recipe, the others in link.txt.
        if (recipe.find("cmake_clean_target.cmake") != recipe.npos) return Kind::StaticLibrary;
        if (recipe.find("cmake_link_script") == recipe.npos && recipe.find("vs_link_") == recipe.npos) return std::nullopt;  // POST_BUILD of a custom target
        const std::string script = recipe + (fs::exists(dir_.path / target / "link.txt") ? read(target + "/link.txt") : "");
        if (script.find("cmake_device_link") != script.npos && script.find("-dlink") != script.npos) return std::nullopt;
        for (const char* flag : {" -shared ", " -dynamiclib ", " -bundle ", " vs_link_dll "}) if (script.find(flag) != script.npos) return Kind::SharedLibrary;
        return Kind::Program;
    }

    // What "cmake --check-build-system" looks at before every build.
    bool checksCMake() const { return fs::exists(dir_.path / "CMakeFiles/Makefile.cmake"); }
    void requireFreshConfigure() const {
        if (fs::exists(dir_.path / "CMakeFiles/VerifyGlobs.cmake"))
            run({dir_.cmake, "-P", "CMakeFiles/VerifyGlobs.cmake"}, dir_.path);  // touches a stamp if a glob changed
        if (!checksCMake()) { listFilesOfDirectories(dir_); return; }
        const std::string text = read("CMakeFiles/Makefile.cmake");
        std::error_code ec;
        std::optional<fs::file_time_type> made;
        for (const auto& w : setLines(text, "CMAKE_MAKEFILE_OUTPUTS")) {
            const auto t = fs::last_write_time(dir_.path / w[0], ec);
            if (ec) unfinished("run CMake again, " + w[0] + " is gone");
            if (!made || t < *made) made = t;
        }
        for (const auto& w : setLines(text, "CMAKE_MAKEFILE_DEPENDS")) {
            const auto t = fs::last_write_time(dir_.path / w[0], ec);
            if (ec || (made && t > *made)) unfinished("run CMake again, " + w[0] + (ec ? " is gone" : " changed"));
        }
    }

    BuildDir dir_;
    BuildGraph graph_;
    std::map<std::string, Target> targets_;                      // by directory
    std::map<std::string, std::string> targetOf_;                // linked file -> directory
    std::map<std::string, std::vector<std::string>> needs_;      // the phony targets of Makefile2
    FileTimes times_;
};

}  // namespace

std::string makeWord(std::string_view w) {
    std::string out;
    if (w.size() > 1 && w.front() == '"' && w.back() == '"') w = w.substr(1, w.size() - 2);  // NMake
    for (std::size_t i = 0; i < w.size(); ++i) {
        const char next = i + 1 < w.size() ? w[i + 1] : '\0';
        if ((w[i] == '\\' && (next == ' ' || next == '#' || next == ':')) || (w[i] == '$' && next == '$')) ++i;
        out += w[i];
    }
    return slashes(out);
}

std::vector<std::string> readDepfile(std::string_view text) {
    std::vector<std::string> words;
    std::string word;
    auto end = [&] { if (!word.empty()) words.push_back(makeWord(word)); word.clear(); };
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\r')) { end(); i += text.substr(i + 1, 2) == "\r\n" ? 2 : 1; continue; }
        if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == ' ') { word += "\\ "; ++i; continue; }
        if (text[i] == '\n' && !words.empty()) break;  // -MP adds empty rules for the headers
        if (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r') end();
        else word += text[i];
    }
    end();
    // The target ends in a colon. Some compilers put a space before it.
    for (std::size_t i = 0; i < words.size(); ++i)
        if (endsWith(words[i], ":")) return {words.begin() + static_cast<std::ptrdiff_t>(i) + 1, words.end()};
    return {};
}

std::unique_ptr<BuildSystem> openMakefiles(const BuildDir& dir) { return std::make_unique<Makefiles>(dir); }

std::vector<std::string> programsStarted(const std::string& command) {
    std::vector<std::string> v, words;
    std::string word, here;
    bool any = false;
    auto endWord = [&] {
        if (any) words.push_back(word);
        word.clear();
        any = false;
    };
    auto endCommand = [&] {
        endWord();
        auto at = words.begin();
        auto isSetting = [](const std::string& w) { return w.find('=') != w.npos && w[0] != '/'; };
        at = std::find_if_not(at, words.end(), isSetting);
        if (at != words.end() && *at == "cd") {
            const fs::path to = words.back();
            here = (to.is_absolute() ? to : fs::path(here) / to).generic_string();
        } else if (at != words.end()) {
            const std::string own = fs::path(*at).stem().string();
            if (words.end() - at > 3 && (own == "cmake" || *at == "$(CMAKE_COMMAND)") && at[1] == "-E" && at[2] == "env") {
                // Options, settings and a "--" of its own may come before the program.
                at = std::find_if_not(at + 3, words.end(), [&](const std::string& w) { return startsWith(w, "--") || isSetting(w); });
            }
            if (at != words.end()) v.push_back((fs::path(here) / *at).lexically_normal().generic_string());
        }
        words.clear();
    };
    std::string s = command;
    if (const auto shell = s.find("cmd.exe /C \""); shell != s.npos) s = s.substr(shell + 12, s.rfind('"') - shell - 12);
    char quote = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (quote) { if (c == quote) quote = 0; else word += c; }
        else if (c == '"' || c == '\'') { quote = c; any = true; }
        else if (c == '\\' && i + 1 < s.size()) { word += s[++i]; any = true; }
        else if (c == ' ' || c == '\t' || c == '\r') endWord();
        else if (c == '&' || c == '|' || c == ';' || c == '\n') endCommand();
        else { word += c; any = true; }
    }
    endCommand();
    return v;
}

void unfinished(const std::string& why) { throw CannotCheck("the build is not finished, so nothing was recorded. Still to do: " + why); }

void FileTimes::requireFresh(const std::string& step, const std::string& output, const std::vector<std::string>& inputs, bool mustExist) const {
    std::error_code ec;
    const auto made = fs::last_write_time(build_ / output, ec);
    if (ec) unfinished(step + output);
    for (const auto& f : inputs) {
        auto [it, isNew] = times_.try_emplace(f);
        if (isNew) if (const auto t = fs::last_write_time(build_ / f, ec); !ec) it->second = t;
        if (it->second ? *it->second > made : mustExist) unfinished(step + output + " (" + f + (it->second ? " is newer)" : " is gone)"));
    }
}

std::string withoutBuildDir(const BuildDir& dir, const std::string& path) {
    std::string p = slashes(path);
    for (const std::string& root : {slashes(dir.named), dir.path.generic_string()})
        if (startsWith(foldCase(p), foldCase(root) + "/")) return p.substr(root.size() + 1);
    return p;
}

// With CMAKE_SUPPRESS_REGENERATION no generator writes down what CMake read. But CMake leaves an
// install script for every directory, which names it. Also checks that no CMakeLists.txt is newer.
std::vector<std::string> listFilesOfDirectories(const BuildDir& dir) {
    std::vector<std::string> v;
    const std::string mark = "# Install script for directory: ";
    for (auto it = fs::recursive_directory_iterator(dir.path, fs::directory_options::skip_permission_denied); it != fs::recursive_directory_iterator(); ++it) {
        const std::string name = it->path().filename().string();
        if (it->is_directory() && (name == "CMakeFiles" || endsWith(name, ".dir"))) it.disable_recursion_pending();
        if (name != "cmake_install.cmake") continue;
        const auto lines = splitLines(readFile(it->path()));
        if (!lines.empty() && startsWith(lines[0], mark)) v.push_back(lines[0].substr(mark.size()) + "/CMakeLists.txt");
    }
    FileTimes(dir.path).requireFresh("run CMake again for ", "CMakeFiles/cmake.check_cache", v, true);  // written each time CMake runs
    return v;
}

void dropOtherLanguages(BuildGraph& g) {
    static const std::set<std::string> other{".c", ".m", ".s", ".S", ".asm", ".nasm", ".rc", ".f", ".F", ".f90", ".F90"};
    for (auto it = g.objects.begin(); it != g.objects.end();) it = other.count(fs::path(it->second.inputs[0]).extension().string()) ? g.objects.erase(it) : std::next(it);
}

std::string onlyOneBuilt(const std::vector<std::string>& built) {
    if (built.empty()) unfinished("no configuration has been built");
    if (built.size() == 1) return built[0];
    std::string names;
    for (const auto& c : built) names += " " + c;
    throw CannotCheck("this build directory has several configurations. Record each on its own with --config:" + names);
}

std::unique_ptr<BuildSystem> openBuildSystem(const BuildDir& dir) {
    if (startsWith(dir.generator, "Ninja")) return openNinja(dir);
    if (endsWith(dir.generator, " Makefiles") || dir.generator == "NMake Makefiles JOM") return openMakefiles(dir);
    if (startsWith(dir.generator, "Visual Studio")) return openVisualStudio(dir);
    throw CannotCheck("this build uses the \"" + dir.generator + "\" generator; only Ninja, Makefile and Visual Studio builds can be recorded");
}

}  // namespace rsnr
