// SPDX-License-Identifier: GPL-3.0-or-later
// CMake's Visual Studio generators. The project files say what goes into each target, and
// MSBuild's CL.read.1.tlog says which files the compiler opened. MSBuild is never started.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <set>

#include "buildsystem.h"

namespace rsnr {
namespace {

using Kind = BuildGraph::Kind;

void replaceAll(std::string& s, std::string_view from, std::string_view to) {
    for (std::size_t p = 0; (p = s.find(from, p)) != s.npos; p += to.size()) s.replace(p, from.size(), to);
}

// These files are about Windows paths, wherever they are read.
std::string forward(std::string p) {
    std::replace(p.begin(), p.end(), '\\', '/');
    return p;
}

std::string unescaped(std::string s) {
    static const std::pair<const char*, const char*> codes[] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
    for (const auto& [from, to] : codes) replaceAll(s, from, to);
    std::string o;  // and MSBuild's own %3B
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto digit = [&](std::size_t at) { return at < s.size() && std::isxdigit(static_cast<unsigned char>(s[at])); };
        if (s[i] == '%' && digit(i + 1) && digit(i + 2)) { o += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)); i += 2; }
        else o += s[i];
    }
    return o;
}

// MSBuild writes these files in UTF-16.
std::string utf8(const std::string& bytes) {
    if (!startsWith(bytes, "\xff\xfe")) return bytes;
    std::string out;
    auto unit = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(bytes[i])) | static_cast<unsigned>(static_cast<unsigned char>(bytes[i + 1])) << 8; };
    auto put = [&](unsigned byte) { out += static_cast<char>(static_cast<unsigned char>(byte)); };
    for (std::size_t i = 2; i + 1 < bytes.size(); i += 2) {
        unsigned c = unit(i);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < bytes.size()) {
            c = 0x10000 + ((c - 0xD800) << 10) + (unit(i + 2) - 0xDC00);
            i += 2;
        }
        if (c < 0x80) put(c);
        else if (c < 0x800) { put(0xC0 | c >> 6); put(0x80 | (c & 63)); }
        else if (c < 0x10000) { put(0xE0 | c >> 12); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63)); }
        else { put(0xF0 | c >> 18); put(0x80 | (c >> 12 & 63)); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63)); }
    }
    return out;
}

struct Element {
    std::string attributes, body;
};

// Elements of this name. CMake never nests one in another of the same name.
std::vector<Element> elements(const std::string& text, const std::string& name) {
    std::vector<Element> v;
    for (std::size_t p = 0; (p = text.find("<" + name, p)) != text.npos;) {
        const auto from = p + 1 + name.size();
        p = from;
        if (from >= text.size() || (text[from] != ' ' && text[from] != '>' && text[from] != '/')) continue;
        std::size_t end = from;
        for (bool quoted = false; end < text.size() && (quoted || text[end] != '>'); ++end) quoted ^= text[end] == '"';
        Element e;
        e.attributes = text.substr(from, end - from);
        if (!endsWith(e.attributes, "/")) {
            const auto close = text.find("</" + name + ">", end);
            if (close == text.npos) break;
            e.body = text.substr(end + 1, close - end - 1);
            p = close;
        }
        v.push_back(std::move(e));
    }
    return v;
}

std::string attribute(const Element& e, const std::string& name) {
    const auto at = e.attributes.find(" " + name + "=\"");
    if (at == e.attributes.npos) return "";
    const auto from = at + name.size() + 3;
    return e.attributes.substr(from, e.attributes.find('"', from) - from);
}

class VisualStudio : public BuildSystem {
public:
    explicit VisualStudio(const BuildDir& d) : dir_(d), times_(d.path) {
        for (const auto& line : splitLines(readFile(dir_.path / "CMakeFiles/TargetDirectories.txt"))) {
            // sub/CMakeFiles/NAME.dir belongs to sub/NAME.vcxproj
            const fs::path t = inBuild(trim(line));
            const std::string file = (t.parent_path().parent_path() / t.stem()).generic_string() + ".vcxproj";
            if (std::error_code ec; !t.empty() && fs::exists(dir_.path / file, ec)) texts_[foldCase(file)] = {file, readFile(dir_.path / file)};
        }
        std::vector<std::string> all;
        if (const auto it = texts_.find(foldCase(kAll)); it != texts_.end())
            for (const auto& e : elements(it->second.second, "ProjectConfiguration")) {
                const std::string c = attribute(e, "Include");
                all.push_back(c.substr(0, c.find('|')));
            }
        if (all.empty()) throw CannotCheck("no " + std::string(kAll) + " in " + dir_.path.string());
        if (!dir_.configuration.empty()) {
            if (std::find(all.begin(), all.end(), dir_.configuration) == all.end()) throw CannotCheck("this build has no configuration " + dir_.configuration);
            choose(dir_.configuration);
            return;
        }
        std::vector<std::string> built;
        for (const auto& c : all) {
            choose(c);
            if (std::any_of(graph_.objects.begin(), graph_.objects.end(), [](const auto& o) { return o.second.built; })) built.push_back(c);
        }
        choose(onlyOneBuilt(built));
    }

    std::string configuration() const override { return configuration_; }

    std::vector<Step> customSteps() const override {
        std::vector<Step> v;
        for (const auto& [_, t] : texts_)
            for (const auto& [element, tag] : {std::pair{"CustomBuild", "Command"}, std::pair{"PostBuildEvent", "Command"}})
                for (const auto& e : elements(t.second, element)) {
                    std::string c = value(e.body, tag);
                    replaceAll(c, "$(Configuration)", configuration_);
                    // It starts in the directory of the project.
                    if (!c.empty()) v.push_back({fs::path(t.first).stem().string(), "cd \"./" + fs::path(t.first).parent_path().generic_string() + "\"\n" + forward(unescaped(c))});
                }
        return v;
    }

    BuildGraph graph() const override {
        BuildGraph g = graph_;
        dropOtherLanguages(g);
        if (!checksCMake()) g.cmakeFiles = listFilesOfDirectories(dir_);
        else for (const auto& [_, files] : stamps()) g.cmakeFiles.insert(g.cmakeFiles.end(), files.begin(), files.end());
        return g;
    }

    void requireFinished(const std::vector<std::string>& outputs) const override {
        if (fs::exists(dir_.path / "CMakeFiles/VerifyGlobs.cmake")) run({dir_.cmake, "-P", "CMakeFiles/VerifyGlobs.cmake"}, dir_.path);  // touches a stamp if a glob changed
        if (!checksCMake()) listFilesOfDirectories(dir_);
        else for (const auto& [stamp, files] : stamps()) times_.requireFresh("run CMake again for ", stamp, files, true);

        std::deque<std::string> todo;
        if (outputs.empty()) todo.push_back(foldCase(kAll));
        for (const auto& o : outputs) todo.push_back(projectOf_.at(o));
        std::set<std::string> seen(todo.begin(), todo.end());
        while (!todo.empty()) {
            const auto it = projects_.find(todo.front());
            todo.pop_front();
            if (it == projects_.end()) continue;  // a project that CMake did not write
            for (const auto& o : it->second.objects) {
                const auto& object = graph_.objects.at(o);
                times_.requireFresh("Building object ", o, object.inputs, false);
                times_.requireFresh("Building object ", o, object.reads, true);
            }
            if (const auto& l = it->second.linked; !l.empty()) times_.requireFresh("Linking ", l, graph_.linked.at(l).inputs, false);
            for (const auto& next : it->second.needs) if (seen.insert(next).second) todo.push_back(next);
        }
    }

private:
    static constexpr const char* kAll = "ALL_BUILD.vcxproj";
    struct Project {
        std::vector<std::string> objects, needs;
        std::string linked;
    };

    std::string inBuild(const std::string& p) const { return withoutBuildDir(dir_, p); }

    void choose(const std::string& configuration) {
        configuration_ = configuration;
        graph_ = {};
        projects_.clear();
        projectOf_.clear();
        for (const auto& [key, t] : texts_) readProject(key, t.first, t.second);
        // The project files spell a path in more than one way.
        std::map<std::string, std::string> known;
        for (const auto& [o, _] : graph_.objects) known[foldCase(o)] = o;
        for (const auto& [l, _] : graph_.linked) known[foldCase(l)] = l;
        for (auto& [_, l] : graph_.linked)
            for (auto& i : l.inputs) if (const auto it = known.find(foldCase(i)); it != known.end()) i = it->second;
    }

    bool forThis(const Element& e) const {
        const std::string c = attribute(e, "Condition");
        return c.empty() || c.find("=='" + configuration_ + "|") != c.npos;
    }

    // The value for this configuration, or "".
    std::string value(const std::string& text, const std::string& name) const {
        std::string v;
        for (const auto& e : elements(text, name)) if (forThis(e)) v = e.body;
        return v;
    }

    // Everything the project says about this configuration in elements of this name.
    std::string section(const std::string& text, const std::string& name) const {
        std::string v;
        for (const auto& e : elements(text, name)) if (forThis(e)) v += e.body;
        return v;
    }

    void readProject(const std::string& key, const std::string& file, const std::string& text) {
        Project& p = projects_[key];
        const fs::path here = fs::path(file).parent_path();
        std::string between;  // $(IntDir)
        auto path = [&](std::string s) {
            replaceAll(s, "$(IntDir)", between);
            replaceAll(s, "$(Configuration)", configuration_);
            s = forward(unescaped(std::move(s)));
            return inBuild(fs::path(s).is_absolute() ? s : (here / s).lexically_normal().generic_string());
        };
        for (const auto& e : elements(text, "ProjectReference")) if (const auto r = attribute(e, "Include"); !r.empty()) p.needs.push_back(foldCase(path(r)));

        const std::string settings = section(text, "PropertyGroup"), type = value(settings, "ConfigurationType");
        if (type != "Application" && type != "DynamicLibrary" && type != "StaticLibrary") return;
        between = value(settings, "IntDir");
        const auto reads = compilerReads(dir_.path / path(between));

        std::vector<std::string> inputs;
        for (const auto& e : elements(text, "ClCompile")) {
            const std::string source = attribute(e, "Include");
            if (source.empty() || attribute(e, "IncludeInUnityFile") == "true" || value(e.body, "ExcludedFromBuild") == "true") continue;
            const std::string from = path(source);
            std::string to = value(e.body, "ObjectFileName");
            if (to.empty()) to = "$(IntDir)";
            if (endsWith(to, ")") || endsWith(to, "/") || endsWith(to, "\\")) to += fs::path(from).stem().string() + ".obj";
            to = path(to);
            auto& o = graph_.objects[to];
            o.inputs = {from};
            o.built = fs::exists(dir_.path / to);
            const std::string known = oneSpelling(dir_.path / from);
            for (const auto& d : notRecorded_)
                if (o.built && startsWith(known, d)) throw CannotCheck("Visual Studio does not record what it reads in " + d + ", so a project there cannot be checked. Move it or use Ninja");
            // Without this log a changed header would go unnoticed.
            if (o.built && reads.empty()) throw CannotCheck("Visual Studio left no log of what it read for " + file);
            if (const auto r = reads.find(known); r != reads.end()) o.reads = r->second;
            p.objects.push_back(to);
            inputs.push_back(to);
        }
        for (const auto& e : elements(text, "Object")) if (const auto o = attribute(e, "Include"); !o.empty() && value(e.body, "ExcludedFromBuild") != "true") inputs.push_back(path(o));

        const std::string output = path(value(settings, "OutDir") + value(settings, "TargetName") + value(settings, "TargetExt"));
        // The archive of an object library lies between its objects. No other target reads it.
        if (startsWith(foldCase(output), foldCase(path(between)) + (endsWith(path(between), "/") ? "" : "/"))) return;
        const std::string tool = section(section(text, "ItemDefinitionGroup"), type == "StaticLibrary" ? "Lib" : "Link");
        std::string rest = value(tool, "AdditionalDependencies");
        while (!rest.empty()) {
            const auto end = std::min(rest.find(';'), rest.size());
            std::string item = rest.substr(0, end);
            // CMake's WHOLE_ARCHIVE puts an option here: /WHOLEARCHIVE:lib.lib
            if (const auto option = item.find(':'); option != item.npos && option > 1 && (item[0] == '/' || item[0] == '-')) item.erase(0, option + 1);
            if (!item.empty() && item[0] != '%') inputs.push_back(path(item));
            rest.erase(0, end + 1);
        }
        auto& l = graph_.linked[output];
        l.kind = type == "Application" ? Kind::Program : type == "DynamicLibrary" ? Kind::SharedLibrary : Kind::StaticLibrary;
        l.inputs = std::move(inputs);
        p.linked = output;
        projectOf_[output] = key;
        if (l.kind == Kind::SharedLibrary)  // programs link its import library
            if (const std::string import = value(tool, "ImportLibrary"); !import.empty()) graph_.linked[path(import)] = {Kind::SharedLibrary, {output}};
    }

    // What the compiler opened, by source file. The names are in capitals.
    static std::map<std::string, std::vector<std::string>> compilerReads(const fs::path& between) {
        std::map<std::string, std::vector<std::string>> reads;
        std::error_code ec;
        for (const auto& d : fs::directory_iterator(between, ec)) {
            if (d.path().extension() != ".tlog" || !d.is_directory(ec)) continue;
            for (const auto& f : fs::directory_iterator(d.path(), ec)) {
                const std::string name = f.path().filename().string();
                // CL.read.1.tlog, clang-cl.read.1.tlog, and with modules Microsoft.Build.CPPTasks.CL.read.1.tlog
                if ((name.find("CL.") == name.npos && !startsWith(name, "clang")) || name.find(".read.") == name.npos) continue;
                std::vector<std::vector<std::string>*> of;
                for (auto& line : splitLines(utf8(readFile(f.path())))) {
                    if (line.empty() || line[0] == '#') continue;
                    if (line[0] == '^') {
                        of.clear();
                        for (std::size_t from = 1; from <= line.size();) {
                            const auto end = std::min(line.find('|', from), line.size());
                            of.push_back(&reads[oneSpelling(plain(line.substr(from, end - from)))]);
                            from = end + 1;
                        }
                    } else for (auto* v : of) v->push_back(plain(line));
                }
            }
        }
        return reads;
    }
    // MSBuild leaves out what lies in these directories, because compilers put their own files there.
    // Without the headers a changed one would go unnoticed.
    static std::vector<std::string> notRecorded() {
        std::vector<std::string> v;
#ifdef _WIN32
        for (const char* name : {"TEMP", "TMP", "LOCALAPPDATA", "APPDATA", "ProgramData"}) if (const char* d = std::getenv(name); d && *d) v.push_back(oneSpelling(d) + "/");
#endif
        return v;
    }

    // The project and the log may disagree about C:/Users/RUNNER~1 and C:/Users/runneradmin.
    static std::string oneSpelling(const fs::path& p) {
        std::error_code ec;
        const fs::path real = fs::canonical(p, ec);
        return foldCase((ec ? p.lexically_normal() : real).generic_string());
    }
    static std::string plain(std::string p) {
        p = foldCase(forward(std::move(p)));
        return startsWith(p, "//?/") ? p.substr(4) : p;
    }

    bool checksCMake() const { return fs::exists(dir_.path / "ZERO_CHECK.vcxproj"); }
    // Each stamp with the CMake files it was made from.
    std::map<std::string, std::vector<std::string>> stamps() const {
        std::map<std::string, std::vector<std::string>> all;
        const std::string list = "CMakeFiles/generate.stamp.list";
        if (!fs::exists(dir_.path / list)) unfinished("run CMake again, " + list + " is gone");
        for (const auto& s : splitLines(readFile(dir_.path / list))) {
            if (trim(s).empty()) continue;
            auto& files = all[inBuild(trim(s))];
            for (const auto& f : splitLines(readFile(dir_.path / (inBuild(trim(s)) + ".depend")))) if (!f.empty() && f[0] != '#') files.push_back(forward(f));
        }
        return all;
    }

    BuildDir dir_;
    FileTimes times_;
    const std::vector<std::string> notRecorded_ = notRecorded();
    std::string configuration_;
    BuildGraph graph_;
    std::map<std::string, std::pair<std::string, std::string>> texts_;  // folded name -> name, text
    std::map<std::string, Project> projects_;                           // by folded name
    std::map<std::string, std::string> projectOf_;                      // linked file -> project
};

}  // namespace

std::unique_ptr<BuildSystem> openVisualStudio(const BuildDir& dir) { return std::make_unique<VisualStudio>(dir); }

}  // namespace rsnr
