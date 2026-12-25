// SPDX-License-Identifier: GPL-3.0-or-later
#include "buildfiles.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace rsnr {
namespace {

bool cmakeFile(const std::string& n) { return n == "CMakeLists.txt" || endsWith(n, ".cmake"); }

bool otherBuildFile(const std::string& n) {
    static const std::set<std::string> names{"BUILD", "BUILD.bazel", "BUCK", "TARGETS", "Makefile", "GNUmakefile", "makefile", "Makefile.am",
                                             "meson.build", "SConscript", "SConstruct", "Android.bp", "wscript"};
    if (names.count(n)) return true;
    for (auto e : {".bzl", ".mk", ".gn", ".gni", ".gyp", ".gypi", ".vcxproj"}) if (endsWith(n, e)) return true;
    return false;
}

// Lists and scripts that some projects feed to CMake or a compiler themselves.
bool listFile(const std::string& n) {
    for (auto e : {".txt", ".list", ".lst", ".maf", ".in", ".pri", ".pro", ".sh", ".py", ".bat"}) if (endsWith(n, e)) return true;
    return false;
}

bool tokenChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '+' || c == '/'; }

}  // namespace

BuildFiles::BuildFiles(const fs::path& root, const std::vector<std::string>& skippedDirs) {
    const std::set<std::string> skip(skippedDirs.begin(), skippedDirs.end());
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied); it != fs::recursive_directory_iterator(); ++it) {
        const auto rel = it->path().lexically_relative(root).generic_string();
        const auto name = it->path().filename().string();
        if (it->is_symlink()) { if (it->is_directory()) it.disable_recursion_pending(); continue; }
        if (it->is_directory()) {
            if (name == ".git" || skip.count(rel) || fs::exists(it->path() / "CMakeCache.txt")) it.disable_recursion_pending();
            continue;
        }
        const bool cmake = cmakeFile(name);
        const bool list = !cmake && listFile(name);
        if (list && it->file_size() > 2'000'000) continue;
        if (cmake || list || otherBuildFile(name)) read(rel, readFile(it->path()), cmake, list);
    }
}

void BuildFiles::read(const std::string& rel, const std::string& text, bool cmake, bool list) {
    const bool hash = !endsWith(rel, ".vcxproj");
    std::vector<std::string> conditions;
    int number = 0;
    for (const auto& line : splitLines(text)) {
        ++number;
        std::size_t comment = line.npos;
        bool quoted = false;
        for (std::size_t i = 0; hash && i < line.size(); ++i) {
            if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) quoted = !quoted;
            if (line[i] == '#' && !quoted) { comment = i; break; }
        }
        if (cmake) {
            std::string t = trim(std::string_view(line).substr(0, comment));
            auto word = t.substr(0, t.find_first_of(" ("));
            std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (word == "if") conditions.push_back(t);
            else if (word == "elseif" && !conditions.empty()) conditions.back() = t;
            else if (word == "else" && !conditions.empty()) conditions.back() = "else of " + conditions.back();
            else if (word == "endif" && !conditions.empty()) conditions.pop_back();
        }
        for (std::size_t i = 0; i < line.size();) {
            if (!tokenChar(line[i])) { ++i; continue; }
            std::size_t e = i;
            while (e < line.size() && tokenChar(line[e])) ++e;
            std::string tok = line.substr(i, e - i);
            tok.erase(0, tok.rfind('/') + 1);
            if (tok.size() >= 4)
                tokens_.push_back({tok, rel + ":" + std::to_string(number), conditions.empty() ? "" : conditions.back(), i > comment, cmake, list});
            i = e;
        }
    }
}

Mention BuildFiles::find(const std::string& sourceFile) const {
    const std::string base = sourceFile.substr(sourceFile.rfind('/') + 1);
    const std::string stem = base.substr(0, base.rfind('.'));
    // "main" or "tests" says nothing about this file; "db_recovery_test" does.
    const bool useStem = stem.find('_') != stem.npos || stem.find('-') != stem.npos || stem.size() >= 8;
    Mention best;
    for (const auto& t : tokens_) {
        const bool full = t.text == base;
        if (!full && (t.list || !(useStem && t.text == stem))) continue;
        // Prose in a comment may use the stem as a plain word.
        if (t.commented && t.list) continue;
        if (t.commented && !full && stem.find('_') == stem.npos) continue;
        const auto kind = t.commented ? Mention::Kind::Commented : t.cmake ? Mention::Kind::Conditional : Mention::Kind::OtherBuildSystem;
        if (kind > best.kind) best = {kind, t.where, t.condition};
    }
    return best;
}

}  // namespace rsnr
