// SPDX-License-Identifier: GPL-3.0-or-later
#include "buildfiles.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <iterator>
#include <regex>
#include <sstream>

#include "scan.h"

namespace rsnr {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// macOS and Windows find CmakeLists.txt too. The path as CMake itself writes it.
std::string cmakeSpelling(const std::string& path) {
    static const std::string name = "CMakeLists.txt";
    const std::size_t at = path.rfind('/') + 1;
    return path.size() - at == name.size() && lower(path.substr(at)) == lower(name) ? path.substr(0, at) + name : path;
}

bool cmakeFile(const std::string& n) { return cmakeSpelling(n) == "CMakeLists.txt" || endsWith(n, ".cmake"); }

bool otherBuildFile(const std::string& n) {
    static const std::set<std::string> names{"BUILD", "BUILD.bazel", "BUCK", "TARGETS", "Makefile", "GNUmakefile", "makefile", "meson.build",
                                             "xmake.lua", "SConscript", "SConstruct", "Android.bp", "wscript"};
    if (names.count(n)) return true;
    if (startsWith(n, "Makefile.") || (startsWith(n, "premake") && endsWith(n, ".lua")) || startsWith(lower(n), "jamfile") || startsWith(lower(n), "jamroot")) return true;
    for (auto e : {".bzl", ".mk", ".gn", ".gni", ".gyp", ".gypi", ".vcxproj", ".pbxproj", ".jam", ".qbs"}) if (endsWith(n, e)) return true;
    return false;
}

// Lists and scripts that some projects feed to CMake or a compiler themselves.
bool listFile(const std::string& n) {
    for (auto e : {".txt", ".list", ".lst", ".maf", ".in", ".pri", ".pro", ".sh", ".py", ".bat"}) if (endsWith(n, e)) return true;
    return false;
}

// A plain list has one path per line. Prose, logs and expected output do not.
bool plainList(const std::string& n) {
    for (auto e : {".txt", ".list", ".lst", ".maf"}) if (endsWith(n, e)) return true;
    return false;
}
bool aloneOnLine(const std::string& line, std::size_t from, std::size_t to) {
    auto noise = [](char c) { return std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'' || c == ',' || c == ';' || c == '\\' || c == '-'; };
    return std::all_of(line.begin(), line.begin() + static_cast<std::ptrdiff_t>(from), noise) && std::all_of(line.begin() + static_cast<std::ptrdiff_t>(to), line.end(), noise);
}

// Commands whose bare words name targets and tests. "add_executable(big_test other.cpp)"
// says nothing about big_test.cpp, while "my_test(big_test)" probably does.
bool namesOnlyTargets(const std::string& command) {
    static const std::set<std::string> names{"add_executable", "add_library", "add_test", "add_custom_target", "add_dependencies", "set_target_properties",
                                             "set_tests_properties", "get_target_property", "set_property", "get_property", "install", "message",
                                             "gtest_discover_tests", "gtest_add_tests", "catch_discover_tests", "doctest_discover_tests", "add_custom_command", "if", "elseif", "else", "endif", "option", "project"};
    return names.count(command) > 0 || startsWith(command, "target_");
}

// Follows the calls of a CMake file from line to line.
class CallTracker {
public:
    // The command around each character of a line that has no comment in it.
    std::vector<std::string> commands(const std::string& code) {
        std::vector<std::string> v;
        std::string word;
        for (std::size_t i = 0; i < code.size(); ++i) {
            const char c = code[i];
            if (c == '\\' && i + 1 < code.size()) { v.push_back(command_); ++i; }  // the next character means nothing
            else if (c == '"') quoted_ = !quoted_;
            else if (quoted_) {}
            else if (c == '(') { if (depth_++ == 0) command_ = word; }
            else if (c == ')') { if (depth_ > 0 && --depth_ == 0) command_.clear(); }
            if (depth_ == 0 && !std::isspace(static_cast<unsigned char>(c))) {
                if (word.size() < 200 && (std::isalnum(static_cast<unsigned char>(c)) || c == '_')) word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                else word.clear();
            } else if (depth_ > 0) word.clear();
            v.push_back(command_);
        }
        return v;
    }

private:
    int depth_ = 0;
    bool quoted_ = false;
    std::string command_;
};

// Does the file hand this variable only to tools like clang-format or cppcheck?
// Then a glob that fills it compiles nothing.
bool feedsOnlyTools(const std::vector<std::string>& code, const std::string& variable) {
    std::vector<std::pair<std::string, std::string>> calls;  // command, arguments
    CallTracker tracker;
    bool inside = false;
    for (const auto& line : code) {
        const auto commands = tracker.commands(line);
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (commands[i].empty()) { inside = false; continue; }
            if (!inside) calls.emplace_back(commands[i], "");
            inside = true;
            calls.back().second += line[i];
        }
        if (inside) calls.back().second += ' ';
    }
    static const std::set<std::string> tools{"add_custom_target", "add_custom_command", "execute_process"}, harmless{"message", "source_group", "install"};
    std::set<std::string> seen{variable};
    std::deque<std::string> todo{variable};
    bool tool = false;
    while (!todo.empty()) {
        const std::string use = "${" + todo.front() + "}";
        todo.pop_front();
        for (const auto& [command, args] : calls) {
            if (args.find(use) == args.npos) continue;
            if (tools.count(command)) tool = true;
            else if ((command == "set" || command == "list") && args.find("PARENT_SCOPE") == args.npos) {
                std::istringstream words(args.substr(1));  // after the parenthesis
                std::string name;
                words >> name;
                if (command == "list") words >> name;  // list(APPEND name ...)
                if (seen.insert(name).second) todo.push_back(name);
            } else if (!harmless.count(command)) return false;
        }
    }
    return tool;
}

// The words between the parentheses, from line n on.
std::vector<std::string> arguments(std::string text, const std::vector<std::string>& code, std::size_t n) {
    for (std::size_t from = 0; text.find(')', from) == text.npos && text.size() < 1'000'000 && ++n < code.size();) {
        from = text.size();
        text += " " + code[n];
    }
    text.resize(std::min(text.size(), text.find(')')));
    std::vector<std::string> words;
    std::string word;
    for (char c : text + " ") {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '"') { if (!word.empty()) words.push_back(word); word.clear(); }
        else word += c;
    }
    return words;
}

// Visual C++ gives up on a line that takes too many steps. That is no line anybody wrote by hand.
bool search(const std::string& line, std::smatch& m, const std::regex& what) {
    try {
        return std::regex_search(line, m, what);
    } catch (const std::regex_error&) {
        return false;
    }
}

struct Added {
    std::string pattern;  // the last part of the directory, with * for variables
    std::size_t line = 0;
    bool inBody = false;  // of a function or macro
};

// add_subdirectory(a/b), subdirs(a ${more}) and include(${dir}/CMakeLists.txt)
std::vector<Added> addedDirectories(const std::vector<std::string>& code) {
    static const std::regex add(R"(\b(add_subdirectory|subdirs|include)\s*\()", std::regex::icase), variable(R"(\$\{[^}]*\})");
    static const std::regex named(R"(^\$\{([A-Za-z0-9_]*(SOURCE_DIR|ROOT|PATH))\}$)");  // most likely another project
    static const std::regex each(R"(\bforeach\s*\(\s*(\w+))", std::regex::icase), body(R"(^\s*(end)?(function|macro)\s*\()", std::regex::icase);
    std::vector<Added> v;
    std::set<std::string> loopVariables;
    bool inBody = false;
    for (std::size_t n = 0; n < code.size(); ++n) {
        std::smatch m;
        if (search(code[n], m, body)) inBody = !m[1].matched;
        if (search(code[n], m, each)) loopVariables.insert(m[1]);
        if (!search(code[n], m, add)) continue;
        const char first = static_cast<char>(std::tolower(static_cast<unsigned char>(m[1].str()[0])));
        auto words = arguments(m.suffix(), code, n);
        if (first != 's') words.resize(std::min<std::size_t>(words.size(), 1));
        for (auto& w : words) {
            if (first == 'i') {
                w = cmakeSpelling(w);
                if (!endsWith(w, "/CMakeLists.txt")) continue;
                w.erase(w.rfind('/'));
            }
            if (std::smatch one; std::regex_match(w, one, named) && !loopVariables.count(one[1])) continue;
            std::string p = std::regex_replace(w, variable, "*");
            while (endsWith(p, "/")) p.pop_back();
            v.push_back({p.substr(p.rfind('/') + 1), n + 1, inBody});
        }
    }
    return v;
}

// The same lines with spaces in place of CMake's comments, also of those in #[[ brackets ]].
// inText: which lines begin inside a "string" or a [[ bracket ]].
std::vector<std::string> withoutComments(std::vector<std::string> lines, std::vector<bool>* inText = nullptr) {
    std::string end;  // of the bracket we are in, "]==]"
    bool comment = false, quoted = false;
    for (auto& line : lines) {
        if (inText) inText->push_back(quoted || !end.empty());
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (!end.empty()) {
                const std::size_t stop = std::min(line.find(end, i), line.size()), next = std::min(stop + end.size(), line.size());
                if (stop < line.size()) end.clear();
                if (comment) std::fill(line.begin() + static_cast<std::ptrdiff_t>(i), line.begin() + static_cast<std::ptrdiff_t>(next), ' ');
                i = next - 1;
                continue;
            }
            if (line[i] == '\\') { ++i; continue; }
            if (line[i] == '"') quoted = !quoted;
            // Only at its start is a bracket more than a character of an argument.
            const bool bracket = line[i] == '[' && (i == 0 || line[i - 1] == '(' || std::isspace(static_cast<unsigned char>(line[i - 1])));
            if (quoted || (line[i] != '#' && !bracket)) continue;
            comment = line[i] == '#';
            const std::size_t open = i + comment, inner = std::min(line.find_first_not_of('=', std::min(open + 1, line.size())), line.size());
            if (open < line.size() && line[open] == '[' && inner < line.size() && line[inner] == '[') {
                end = "]" + line.substr(open + 1, inner - open - 1) + "]";
                if (comment) std::fill(line.begin() + static_cast<std::ptrdiff_t>(i), line.begin() + static_cast<std::ptrdiff_t>(inner) + 1, ' ');
                i = inner;
            } else if (comment) {
                std::fill(line.begin() + static_cast<std::ptrdiff_t>(i), line.end(), ' ');
                break;
            }
        }
    }
    return lines;
}

// std::regex needs stack for every character and crashes on very long lines.
void shorten(std::vector<std::string>& code) {
    for (auto& line : code) line.resize(std::min<std::size_t>(line.size(), 1000));
}

// Where a comment starts in a file that is not CMake's, or npos.
std::size_t commentStart(const std::string& line) {
    bool quoted = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) quoted = !quoted;
        if (line[i] == '#' && !quoted) return i;
    }
    return line.npos;
}

bool tokenChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '+' || c == '/' || static_cast<unsigned char>(c) >= 0x80; }

// A name with a space or a parenthesis falls into several tokens. The last and the longest one, or the name itself.
std::string lastToken(const std::string& name) {
    const auto odd = std::find_if_not(name.rbegin(), name.rend(), tokenChar);
    return std::string(odd.base(), name.end());
}
std::string longestToken(const std::string& name) {
    std::string best, word;
    for (char c : name + " ") {
        if (tokenChar(c)) { word += c; continue; }
        if (word.size() > best.size()) best = word;
        word.clear();
    }
    return best;
}

}  // namespace

std::vector<std::string> directoriesAddedBy(const std::string& cmakeText) {
    std::vector<std::string> v;
    auto code = withoutComments(splitLines(cmakeText));
    shorten(code);
    for (const auto& a : addedDirectories(code)) if (!a.pattern.empty()) v.push_back(a.pattern);
    return v;
}

BuildFiles::BuildFiles(const fs::path& root, const std::vector<std::string>& skippedDirs, const std::set<std::string>& cmakeRead, std::set<std::string> targets, const std::set<std::string>& addedOutside)
    : root_(root), targets_(std::move(targets)) {
    for (const auto& f : cmakeRead) cmakeRead_.insert(cmakeSpelling(f));
    for (const auto& p : addedOutside) loops_.push_back({"", p, ""});
    const std::set<std::string> skip(skippedDirs.begin(), skippedDirs.end());
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied); it != fs::recursive_directory_iterator(); ++it) {
        const auto rel = it->path().lexically_relative(root).generic_string();
        const auto name = it->path().filename().string();
        if (it->is_symlink()) { if (it->is_directory()) it.disable_recursion_pending(); continue; }
        if (it->is_directory()) {
            if (name == ".git" || skip.count(rel) || fs::exists(it->path() / "CMakeCache.txt")) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file()) continue;
        const bool cmake = cmakeFile(name);
        const bool list = !cmake && listFile(name);
        if (list && it->file_size() > 2'000'000) continue;
        if (cmake || list || otherBuildFile(name)) read(rel, readFile(it->path()), cmake, list);
    }
    for (std::size_t i = 0; i < tokens_.size(); ++i) {
        byText_[tokens_[i].text].push_back(i);
        byPath_[tokens_[i].path].push_back(i);
    }
}

void BuildFiles::read(const std::string& rel, const std::string& text, bool cmake, bool list) {
    const bool hash = !endsWith(rel, ".vcxproj");
    const auto none = std::make_shared<const std::string>();
    std::vector<Shared> conditions;
    const std::vector<std::string> lines = splitLines(withoutByteOrderMark(text));
    std::vector<bool> inText;
    std::vector<std::string> code = cmake ? withoutComments(lines, &inText) : lines;
    std::vector<Shared> at;  // the condition around each line
    int number = 0;
    CallTracker calls;
    for (const auto& line : lines) {
        const bool newCommand = cmake && !inText[static_cast<std::size_t>(number)];
        const std::string& bare = code[static_cast<std::size_t>(number++)];
        const auto shown = std::make_shared<const std::string>(trim(line.substr(0, 1000)));
        const std::size_t comment = hash && !cmake ? commentStart(line) : line.npos;
        auto isComment = [&](std::size_t i) { return i > comment || bare[i] != line[i]; };
        if (newCommand) {
            std::string t = trim(bare);
            const auto word = lower(t.substr(0, t.find_first_of(" \t(")));
            t.resize(std::min<std::size_t>(t.size(), 500));
            if (word == "if") conditions.push_back(std::make_shared<const std::string>(t));
            else if (word == "elseif" && !conditions.empty()) conditions.back() = std::make_shared<const std::string>(t);
            else if (word == "else" && !conditions.empty() && !startsWith(*conditions.back(), "else of ")) conditions.back() = std::make_shared<const std::string>("else of " + *conditions.back());
            else if (word == "endif" && !conditions.empty()) conditions.pop_back();
        }
        at.push_back(conditions.empty() ? none : conditions.back());
        const auto command = cmake ? calls.commands(bare) : std::vector<std::string>{};
        for (std::size_t i = 0; i < line.size();) {
            if (!tokenChar(line[i])) { ++i; continue; }
            std::size_t e = i;
            while (e < line.size() && tokenChar(line[e])) ++e;
            const std::string path = line.substr(i, e - i);
            std::string tok = path;
            tok.erase(0, tok.rfind('/') + 1);
            if (i < command.size() && (command[i] == "function" || command[i] == "macro")) ownCommands_.insert(lower(tok));
            if (cmake) {  // "a/tests/" and "tests/CMakeLists.txt" name tests
                std::string dir = cmakeSpelling(path);
                if (endsWith(dir, "/CMakeLists.txt")) dir.erase(dir.rfind('/'));
                while (endsWith(dir, "/")) dir.pop_back();
                dir.erase(0, dir.rfind('/') + 1);
                if (!dir.empty()) dirs_[dir].push_back({rel + ":" + std::to_string(number), i < command.size() ? command[i] : "", isComment(i) ? shown : none});
            }
            if (tok.size() >= (cmake && !isComment(i) ? 1u : 4u) && !(list && plainList(rel) && !aloneOnLine(line, i, e)))
                tokens_.push_back({tok, path, rel + ":" + std::to_string(number), at.back(), isComment(i) ? shown : none, isComment(i), cmake, list, i < command.size() ? command[i] : ""});
            i = e;
        }
    }
    if (!cmake) return;
    lists_.insert(cmakeSpelling(rel));
    shorten(code);
    readGlobs(rel, code, at);
    static const std::regex made(R"(([A-Za-z0-9_.+-]*)\$\{([A-Za-z0-9_]+)\}([A-Za-z0-9_.+-]*\.(c|cc|cpp|cxx|c\+\+|C|CPP|cu|mm|ixx|cppm|cxxm|ccm|c\+\+m|mpp))(?![A-Za-z0-9_.]))");
    static const std::regex part(R"(\bset\s*\(\s*([A-Za-z0-9_]+)\s+"?([A-Za-z0-9_.+-]*\$\{[^\s")]*))", std::regex::icase), variable(R"(\$\{[^}]*\})");
    for (const auto& line : code)
        if (std::smatch m; search(line, m, part))
            if (std::string p = std::regex_replace(m[2].str(), variable, "*"); p.find_first_not_of('*') != p.npos) parts_[m[1]].push_back(std::move(p));
    for (std::size_t n = 0; n < code.size(); ++n)
        try {
            for (std::sregex_iterator m(code[n].begin(), code[n].end(), made), end; m != end; ++m) made_.push_back({(*m)[1], (*m)[3], (*m)[2], rel + ":" + std::to_string(n + 1)});
        } catch (const std::regex_error&) {}  // as in search()
}

void BuildFiles::readGlobs(const std::string& rel, const std::vector<std::string>& code, const std::vector<Shared>& conditions) {
    static const std::regex start(R"(\b(file\s*\(\s*GLOB(_RECURSE)?|aux_source_directory\s*\()\s*(.*))", std::regex::icase);
    const std::string dir = rel.find('/') == rel.npos ? "" : rel.substr(0, rel.rfind('/') + 1);
    auto add = [&](std::string p, bool recursive, std::size_t n, const std::string& command) {
        // "${dir}/*" could mean any file of any directory. In a CMakeLists.txt it is most likely one of those below it.
        static const std::regex all(R"(^\$\{[^}]*\}/\*+(\.\*)?$)");
        if (command.empty() && !dir.empty() && endsWith(rel, "CMakeLists.txt") && std::regex_search(p, all) && !startsWith(p, "${CMAKE_") && !startsWith(p, "${PROJECT_")) {
            globs_.push_back({dir + "*", true, rel + ":" + std::to_string(n + 1), *conditions[n], command});
            return;
        }
        static const std::regex root(R"(^\$\{(CMAKE_SOURCE_DIR|PROJECT_SOURCE_DIR|[A-Za-z0-9_]+_SOURCE_DIR)\}/)"), here(R"(^(\$\{CMAKE_CURRENT_(SOURCE|LIST)_DIR\}/|\./))"), var(R"(\$\{[^}]*\})");
        if (std::regex_search(p, here)) p = dir + std::regex_replace(p, here, "");
        else if (std::regex_search(p, root)) p = std::regex_replace(p, root, "");
        else if (p[0] != '$' && p[0] != '/') p = dir + p;
        const bool placed = p[0] != '$' && command.empty();
        p = std::regex_replace(p, var, "*");
        // Elsewhere "${dir}/*.*" is no sign of this file.
        static const std::regex sources(R"([^/]*\.(c|cc|cpp|cxx|c\+\+|C|CPP|h|hpp|cu|mm|ixx|cppm|cxxm|ccm|c\+\+m|mpp|c\*|\[[^\]]*\][a-z+]*)$)");
        if (placed || std::regex_search(p, sources)) globs_.push_back({p, recursive, rel + ":" + std::to_string(n + 1), *conditions[n], command});
    };
    static const std::regex project(R"(^\s*project\s*\()", std::regex::icase);
    if (std::any_of(code.begin(), code.end(), [](const std::string& l) { std::smatch m; return search(l, m, project); })) projects_.insert(cmakeSpelling(rel));
    // add_subdirectory(${dir}) in a loop can add any directory below. An included file or a function is used from somewhere else.
    for (const auto& a : addedDirectories(code))
        if (a.pattern.find('*') != a.pattern.npos) loops_.push_back({endsWith(rel, ".cmake") || a.inBody ? "" : dir, a.pattern, rel + ":" + std::to_string(a.line)});
    // my_tests(name SOURCES "net/*.cpp"), where my_tests() hands its arguments to file(GLOB).
    CallTracker tracker;
    for (std::size_t n = 0; n < code.size(); ++n) {
        const auto commands = tracker.commands(code[n]);
        for (auto star = code[n].find('*'); star != std::string::npos; star = code[n].find('*', star)) {
            const auto from = code[n].find_last_of(" \t\"(;", star) + 1, to = std::min(code[n].find_first_of(" \t\");", star), code[n].size());
            if (!commands[star].empty() && commands[star] != "file") add(code[n].substr(from, to - from), false, n, commands[star]);
            star = to;
        }
    }
    for (std::size_t n = 0; n < code.size(); ++n) {
        std::smatch m;
        if (!search(code[n], m, start)) continue;
        const bool aux = !m[1].str().empty() && std::tolower(static_cast<unsigned char>(m[1].str()[0])) == 'a';
        const auto words = arguments(m[3], code, n);
        if (!aux && !words.empty() && feedsOnlyTools(code, words[0])) continue;
        for (std::size_t w = 0; w < words.size(); ++w) {
            if (aux ? w != 0 : w == 0) continue;  // the output variable
            std::string p = words[w];
            if (aux) p += "/*";
            if (m[2].matched && startsWith(p, "${") && p.find('}') == p.size() - 1) recursesOnVariable_ = true;
            if (p.find('*') == p.npos) continue;
            add(p, m[2].matched, n, "");
        }
    }
}

// a/CMakeLists.txt that says util_test.cpp means a/util_test.cpp if there is one,
// and not b/util_test.cpp.
bool BuildFiles::aboutAnother(const Token& t, const std::string& sourceFile, bool full) const {
    if (t.path[0] == '/') return false;  // the rest of ${SOME_DIR}/util_test.cpp
    const fs::path here = fs::path(t.where.substr(0, t.where.rfind(':'))).parent_path();
    const std::string meant = (here / (t.path + (full ? "" : fs::path(sourceFile).extension().string()))).lexically_normal().generic_string();
    std::error_code ec;
    return meant != sourceFile && fs::is_regular_file(root_ / meant, ec);
}

// Is this name in the line of the token? A backslash may stand before some characters.
bool BuildFiles::lineNames(const Token& t, const std::string& name) const {
    const auto colon = t.where.rfind(':');
    const auto lines = splitLines(readFile(root_ / t.where.substr(0, colon)));
    std::string line = lines.at(std::stoul(t.where.substr(colon + 1)) - 1);
    line.erase(std::remove(line.begin(), line.end(), '\\'), line.end());
    return line.find(name) != line.npos;
}

// Is there a way from a recorded build, or from a project of its own, to this CMake file? In doubt, yes.
bool BuildFiles::reached(const std::string& path, std::set<std::string>& seen) const {
    const std::string file = cmakeSpelling(path);
    // With none above it, CMake can only have been started there.
    auto first = [&] {
        for (auto dir = fs::path(file).parent_path(); !dir.empty();) {
            dir = dir.parent_path();
            if (lists_.count((dir / "CMakeLists.txt").generic_string())) return false;
        }
        return true;
    };
    if (!endsWith(file, "CMakeLists.txt") || first() || cmakeRead_.count(file) || projects_.count(file)) return true;
    if (!seen.insert(file).second) return false;
    const std::string dir = file.substr(0, file.rfind('/')), name = dir.substr(dir.rfind('/') + 1);
    static const std::set<std::string> others{"include_directories", "link_directories", "file", "source_group", "configure_file"};
    auto counts = [&](const DirToken& t) {
        if (!t.commented->empty()) return false;
        const std::string from = t.where.substr(0, t.where.rfind(':'));
        if (cmakeSpelling(from) == file || others.count(t.command) || (namesOnlyTargets(t.command) && !ownCommands_.count(t.command))) return false;
        return reached(from, seen);
    };
    const std::string word = longestToken(name);
    if (word.empty()) return true;
    if (const auto it = dirs_.find(word); it != dirs_.end())
        if (std::any_of(it->second.begin(), it->second.end(), counts)) return true;
    for (const auto& l : loops_) {
        const std::string from = l.where.substr(0, l.where.rfind(':'));  // empty: outside the source
        if (cmakeSpelling(from) != file && startsWith(dir + "/", l.from) && wildcardMatch(l.pattern, name) && (from.empty() || reached(from, seen))) return true;
    }
    return false;
}

std::string BuildFiles::notAdded(const std::string& file) const {
    std::set<std::string> seen;
    if (reached(file, seen)) return "";
    const std::string dir = file.substr(0, file.rfind('/')), name = dir.substr(dir.rfind('/') + 1);
    std::string why = "no CMake file adds the directory " + dir;
    if (const auto it = dirs_.find(name); it != dirs_.end())
        for (const auto& t : it->second)
            if (lower(*t.commented).find("add_subdirectory") != std::string::npos) return why + ", and " + t.where + " has it commented out";
    return why;
}

Mention BuildFiles::find(const std::string& sourceFile) const {
    const std::string base = sourceFile.substr(sourceFile.rfind('/') + 1);
    const std::string stem = base.substr(0, base.rfind('.'));
    // "main" or "tests" says nothing about this file; "db_recovery_test" does.
    const bool useStem = stem.find('_') != stem.npos || stem.find('-') != stem.npos || stem.size() >= 8;
    std::vector<std::size_t> named;
    for (const auto& text : {base, stem}) if (const auto it = byText_.find(text); it != byText_.end()) named.insert(named.end(), it->second.begin(), it->second.end());
    if (const std::string last = lastToken(base); last != base)
        if (const auto it = byText_.find(last); it != byText_.end())
            std::copy_if(it->second.begin(), it->second.end(), std::back_inserter(named), [&](std::size_t i) { return lineNames(tokens_[i], base); });
    std::sort(named.begin(), named.end());
    Mention best;
    auto consider = [&](Mention m) {
        if (m.kind == Mention::Kind::Conditional)
            if (std::string why = notAdded(m.where.substr(0, m.where.rfind(':'))); !why.empty()) m = {Mention::Kind::NotAdded, m.where, "", why};
        if (m.kind > best.kind) best = m;
        return best.kind == Mention::Kind::Conditional;
    };
    for (const std::size_t i : named) {
        const Token& t = tokens_[i];
        const bool part = t.text != base && t.text != stem;  // the end of a name with a space
        const bool full = t.text == base || part;
        if (!full && t.list) continue;
        // my_test(main) or unit/main next to that file does say something about it.
        const auto dir = fs::path(t.where).parent_path();
        if (!full && !useStem && (t.commented || (t.path == stem && !ownCommands_.count(t.command)) || (dir / (t.path + base.substr(stem.size()))).lexically_normal().generic_string() != sourceFile)) continue;
        // Prose in a comment may use the stem as a plain word.
        if (t.commented && t.list) continue;
        if (t.commented && !full && stem.find('_') == stem.npos) continue;
        if (!full && t.cmake && !t.commented && (targets_.count(stem) || (namesOnlyTargets(t.command) && !ownCommands_.count(t.command)))) continue;
        const auto kind = t.commented ? Mention::Kind::Commented : t.cmake ? Mention::Kind::Conditional : Mention::Kind::OtherBuildSystem;
        if (kind > best.kind && (part || !aboutAnother(t, sourceFile, full))) consider({kind, t.where, *t.condition, *t.line});
    }
    if (best.kind == Mention::Kind::Conditional) return best;
    // "${name}_test.cpp" together with a list that has "db" in it means db_test.cpp.
    static const std::set<std::string> lists{"set", "list", "foreach"};
    for (const auto& m : made_) {
        if (base.size() <= m.prefix.size() + m.suffix.size() || !startsWith(base, m.prefix) || !endsWith(base, m.suffix)) continue;
        const std::string name = base.substr(m.prefix.size(), base.size() - m.prefix.size() - m.suffix.size());
        if (aboutAnother({base, base, m.where, nullptr, nullptr, false, true, false, ""}, sourceFile, true)) continue;
        // The part may be put together itself: set(SUFFIX _${LEVEL}_${MODE})
        if (const auto p = parts_.find(m.variable); p != parts_.end() && std::any_of(p->second.begin(), p->second.end(), [&](const std::string& pattern) { return wildcardMatch(pattern, name); }))
            if (consider({Mention::Kind::Conditional, m.where, "", ""})) return best;
        const auto known = byPath_.find(longestToken(name));
        if (known == byPath_.end()) continue;
        for (const std::size_t i : known->second)
            if (const Token& t = tokens_[i]; t.cmake && !t.commented && (lists.count(t.command) || ownCommands_.count(t.command)) && consider({Mention::Kind::Conditional, t.where, *t.condition, ""})) return best;
    }
    for (const auto& g : globs_) {
        if (cmakeRead_.count(cmakeSpelling(g.where.substr(0, g.where.rfind(':')))) && g.condition.empty()) continue;
        if (!g.command.empty() && !ownCommands_.count(g.command)) continue;
        // * must not cross a directory, except in GLOB_RECURSE.
        const bool sameDepth = std::count(g.pattern.begin(), g.pattern.end(), '/') == std::count(sourceFile.begin(), sourceFile.end(), '/');
        if ((sameDepth || g.recursive || (!g.command.empty() && recursesOnVariable_)) && wildcardMatch(g.pattern, sourceFile) && consider({Mention::Kind::Conditional, g.where, g.condition, ""})) return best;
    }
    return best;
}

}  // namespace rsnr
