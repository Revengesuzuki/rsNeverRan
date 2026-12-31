// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <set>

#include "buildsystem.h"

namespace rsnr {
namespace {

class Ninja : public BuildSystem {
public:
    explicit Ninja(const BuildDir& d) : dir_(d) {
        if (dir_.generator != "Ninja Multi-Config") return;
        std::vector<std::string> all, built;
        for (const auto& e : fs::directory_iterator(dir_.path)) {  // build-Debug.ninja, build-Release.ninja, ...
            const auto name = e.path().filename().string();
            if (startsWith(name, "build-") && endsWith(name, ".ninja")) all.push_back(name.substr(6, name.size() - 12));
        }
        std::sort(all.begin(), all.end());
        if (dir_.configuration.empty()) {
            for (const auto& c : all) {
                choose(c);
                const auto rules = outputRules();
                for (const auto& l : splitLines(ninja({"-t", "deps"})))
                    if (const auto rule = rules.find(l.substr(0, l.find(": #deps "))); rule != rules.end() && rule->second.find("_COMPILER__") != rule->second.npos) { built.push_back(c); break; }
            }
            choose(onlyOneBuilt(built));
            return;
        }
        if (std::find(all.begin(), all.end(), dir_.configuration) == all.end()) throw CannotCheck("this build has no configuration " + dir_.configuration);
        choose(dir_.configuration);
    }

    std::string configuration() const override { return configuration_; }

    void requireFinished(const std::vector<std::string>& outputs) const override {
        askNinja(outputs);
        // Ninja does not notice a changed header if it never read the list of them.
        if (outputs.empty() || ninja({"-t", "deps"}).find(": #deps 0,") == std::string::npos) return;
        const BuildGraph g = graph();
        const FileTimes times(dir_.path);
        std::vector<std::string> todo = outputs;
        std::set<std::string> seen(todo.begin(), todo.end());
        while (!todo.empty()) {
            const std::string at = todo.back();
            todo.pop_back();
            if (const auto o = g.objects.find(at); o != g.objects.end() && o->second.built) times.requireFresh("Building object ", at, o->second.reads, true);
            if (const auto l = g.linked.find(at); l != g.linked.end())
                for (const auto& i : l->second.inputs) if (seen.insert(i).second) todo.push_back(i);
        }
    }

    void askNinja(const std::vector<std::string>& outputs) const {
        std::vector<std::string> args{"-n"};
        ScratchDir scratch;
        std::string manifest = manifest_;
        if (fs::exists(dir_.path / "CMakeFiles/VerifyGlobs.cmake")) {
            // With CONFIGURE_DEPENDS globs, a dry run always stops at "Re-running CMake".
            // Check the globs ourselves, then ask Ninja through a copy of the manifest,
            // which it does not try to regenerate.
            requireFreshConfigure();
            manifest = (scratch / "copy.ninja").string();
            writeFile(manifest, readFile(dir_.path / manifest_));
        }
        else if (!checksCMake()) listFilesOfDirectories(dir_);
        args.insert(args.end(), outputs.begin(), outputs.end());
        const std::string out = ninja(args, manifest);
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
        if (pending.empty()) return;
        // ExternalProject_Add updates its project every time, and a target may write the version
        // from Git into a header every time, so Ninja always wants to build what depends on
        // them. In that case look at the times of the files instead.
        const bool byTimes = (external && !custom) || onlyStepsThatAlwaysRun(args, manifest);
        for (const auto& step : pending)
            if (!byTimes || !newerThanInputs(outputOf(step))) unfinished(step);
    }

    BuildGraph graph() const override {
        BuildGraph g;
        std::vector<std::string> objects, linked;
        for (const auto& [t, r] : outputRules()) {
            if (startsWith(r, "CXX_COMPILER__") || startsWith(r, "CUDA_COMPILER__") || startsWith(r, "OBJCXX_COMPILER__")) {
                g.objects[t];
                objects.push_back(t);
            } else if (r.find("_LINKER__") != r.npos) {
                g.linked[t].kind = r.find("_EXECUTABLE_LINKER__") != r.npos       ? BuildGraph::Kind::Program
                                   : r.find("_STATIC_LIBRARY_LINKER__") != r.npos ? BuildGraph::Kind::StaticLibrary
                                                                                  : BuildGraph::Kind::SharedLibrary;
                linked.push_back(t);
            }
        }
        // Which files each object read, from the compiler's own dependency output.
        BuildGraph::Object* cur = nullptr;
        for (const auto& l : splitLines(ninja({"-t", "deps"}))) {
            if (l.empty()) { cur = nullptr; continue; }
            if (l[0] != ' ') {
                cur = nullptr;
                const auto c = l.find(": #deps ");
                if (c == l.npos || !endsWith(l, "(VALID)")) continue;
                const auto it = g.objects.find(l.substr(0, c));
                if (it == g.objects.end() || !fs::exists(dir_.path / it->first)) continue;
                it->second.built = true;
                cur = &it->second;
                // CMake quotes the name of the list in a directory with a space, and Ninja then does not find it.
                if (const fs::path list = dir_.path / (it->first + ".d"); startsWith(l.substr(c), ": #deps 0,") && fs::exists(list)) cur->reads = readDepfile(readFile(list));
            } else if (cur) cur->reads.push_back(trim(l));
        }
        for (auto& [o, in] : inputs(objects)) if (auto it = g.objects.find(o); it != g.objects.end()) it->second.inputs = std::move(in);
        for (auto& [t, in] : inputs(linked)) if (auto it = g.linked.find(t); it != g.linked.end()) it->second.inputs = std::move(in);
        g.cmakeFiles = readByCMake();
        return g;
    }

    std::vector<Step> customSteps() const override {
        std::vector<Step> v;
        const std::string part = "CMakeFiles/impl-" + configuration_ + ".ninja";
        for (const std::string& file : {manifest_, part}) {
            if (!fs::exists(dir_.path / file)) continue;
            std::string name;
            bool custom = false;
            for (const auto& l : splitLines(readFile(dir_.path / file))) {
                if (startsWith(l, "build ")) {
                    custom = l.find(": CUSTOM_COMMAND") != l.npos;
                    name = l.substr(6, l.find_first_of(" :", 6) - 6);
                    name.erase(0, name.find_last_of("/\\") + 1);
                    for (const std::string& end : {std::string(".util"), std::string(".exe"), "-" + configuration_}) if (end.size() > 1 && endsWith(name, end)) name.resize(name.size() - end.size());
                }
                const bool after = startsWith(l, "  POST_BUILD = ");
                if (!after && !(custom && startsWith(l, "  COMMAND = "))) continue;
                std::string command;  // $ escapes a space, a colon and itself
                for (std::size_t i = l.find(" = ") + 3; i < l.size(); ++i) command += l[i] == '$' && i + 1 < l.size() ? l[++i] : l[i];
                v.push_back({name, slashes(command)});
            }
        }
        return v;
    }

private:
    void choose(const std::string& configuration) {
        configuration_ = configuration;
        manifest_ = "build-" + configuration + ".ninja";
    }

    std::string ninja(std::vector<std::string> args, const std::string& manifest) const {
        const std::string tool = args[0] == "-t" ? "-t " + args[1] : args[0];
        args.insert(args.begin(), {dir_.makeProgram, "-n", "-f", manifest});  // with -n Ninja opens its logs only to read them
        auto r = run(args, dir_.path, std::chrono::seconds(300));
        if (!r.started) throw CannotCheck("cannot start " + dir_.makeProgram);
        if (r.code != 0) {
            const auto said = splitLines(run(args, dir_.path, std::chrono::seconds(300), {}, true).out);
            throw CannotCheck("ninja " + tool + " failed in " + dir_.path.string() + (said.empty() ? "" : ": " + said.back()));
        }
        return slashes(std::move(r.out));
    }
    // Is there a step that runs CMake when its files change?
    bool checksCMake() const { return run({dir_.makeProgram, "-n", "-f", manifest_, "-t", "query", manifest_}, dir_.path).code == 0; }
    std::vector<std::string> readByCMake() const {
        if (!checksCMake()) return listFilesOfDirectories(dir_);
        std::vector<std::string> v;
        for (auto& [_, in] : inputs({manifest_})) v.insert(v.end(), in.begin(), in.end());
        return v;
    }
    std::string ninja(std::vector<std::string> args) const { return ninja(std::move(args), manifest_); }

    // Every output with the name of its rule, in the chosen configuration.
    std::map<std::string, std::string> outputRules() const {
        std::map<std::string, std::string> rules;
        for (const auto& l : splitLines(ninja({"-t", "targets", "all"})))
            if (const auto c = l.rfind(": "); c != l.npos && (configuration_.empty() || endsWith(l, "_" + configuration_))) rules[l.substr(0, c)] = l.substr(c + 2);
        return rules;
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

    // Is everything Ninja wants to do a consequence of custom targets? They are out of date
    // for ever, because the file CMakeFiles/NAME that stands for them is never written.
    bool onlyStepsThatAlwaysRun(std::vector<std::string> args, const std::string& manifest) const {
        args.insert(args.begin(), {dir_.makeProgram, "-f", manifest, "-d", "explain"});
        const auto r = run(args, dir_.path, std::chrono::seconds(300), {}, true);
        const std::string mark = "ninja explain: ", missing = " doesn't exist";
        bool any = false;
        for (const auto& l : splitLines(slashes(r.out))) {
            const auto at = l.find(mark);
            if (at == l.npos) continue;
            const std::string why = trim(l.substr(at + mark.size()));
            if (endsWith(why, " is dirty") || startsWith(why, "loading dyndep file ") || why.find(" of phony edge with no inputs ") != why.npos) continue;
            const bool target = startsWith(why, "output ") && endsWith(why, missing) && why.find("CMakeFiles/") != why.npos && why.find(".dir/") == why.npos;
            const bool update = endsWith(why, "-update" + missing);
            if (!target && !update) return false;
            any = true;
        }
        return any;
    }

    // Linking CXX executable "my program"
    static std::string outputOf(const std::string& step) {
        for (const std::string word : {" object ", " executable ", " library ", " module "})
            if (const auto at = step.find(word); at != step.npos) {
                const std::string name = step.substr(at + word.size());
                return name.size() > 1 && name.front() == '"' && name.back() == '"' ? name.substr(1, name.size() - 2) : name;
            }
        return step.substr(step.rfind(' ') + 1);
    }

    bool newerThanInputs(const std::string& output) const {
        std::error_code ec;
        const auto made = fs::last_write_time(dir_.path / output, ec);
        if (ec) return false;
        std::vector<std::string> in;
        for (const auto& [_, files] : inputs({output})) in.insert(in.end(), files.begin(), files.end());
        for (const auto& l : splitLines(ninja({"-t", "deps", output}))) if (startsWith(l, "    ")) in.push_back(trim(l));
        return std::none_of(in.begin(), in.end(), [&](const std::string& f) {
            const auto t = fs::last_write_time(dir_.path / f, ec);
            return !ec && t > made;  // a missing input is a name without a file
        });
    }

    void requireFreshConfigure() const {
        run({dir_.cmake, "-P", "CMakeFiles/VerifyGlobs.cmake"}, dir_.path);  // touches a stamp if a glob changed
        const auto made = fs::last_write_time(dir_.path / manifest_);
        for (const auto& f : readByCMake()) {
            std::error_code ec;
            const auto t = fs::last_write_time(dir_.path / f, ec);
            if (ec || t > made) unfinished("run CMake again, " + f + (ec ? " is gone" : " changed"));
        }
    }

    BuildDir dir_;
    std::string configuration_, manifest_ = "build.ninja";
};

}  // namespace

std::unique_ptr<BuildSystem> openNinja(const BuildDir& dir) { return std::make_unique<Ninja>(dir); }

}  // namespace rsnr
