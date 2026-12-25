// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <set>
#include <string>
#include <vector>

#include "util.h"

namespace rsnr {

// Where the project's build files name a source file.
struct Mention {
    enum class Kind { Nowhere, Commented, OtherBuildSystem, Conditional };
    Kind kind = Kind::Nowhere;
    std::string where;      // file:line
    std::string condition;  // enclosing if(...) in CMake, if any
    std::string line;       // the line itself, for commented-out files: it often says why
};

class BuildFiles {
public:
    // cmakeRead: the CMake files that recorded builds went through. A glob in one of
    // those has had its chance; a glob in any other file may still pick the source up.
    BuildFiles(const fs::path& root, const std::vector<std::string>& skippedDirs, std::set<std::string> cmakeRead = {});
    // The strongest mention: live CMake code, then another build system, then a comment.
    Mention find(const std::string& sourceFile) const;

private:
    struct Token {
        std::string text;  // last path component
        std::string where, condition, line;
        bool commented = false, cmake = false, list = false;
    };
    struct Glob {
        std::string pattern;  // relative to the root
        bool recursive = false;
        std::string where, condition;
    };
    void readGlobs(const std::string& rel, const std::vector<std::string>& code, const std::vector<std::string>& conditions);
    void read(const std::string& rel, const std::string& text, bool cmake, bool list);
    std::vector<Token> tokens_;
    std::vector<Glob> globs_;
    std::set<std::string> cmakeRead_;
};

}  // namespace rsnr
