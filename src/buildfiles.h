// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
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
};

class BuildFiles {
public:
    BuildFiles(const fs::path& root, const std::vector<std::string>& skippedDirs);
    // The strongest mention: live CMake code, then another build system, then a comment.
    Mention find(const std::string& sourceFile) const;

private:
    struct Token {
        std::string text;  // last path component
        std::string where, condition;
        bool commented = false, cmake = false, list = false;
    };
    void read(const std::string& rel, const std::string& text, bool cmake, bool list);
    std::vector<Token> tokens_;
};

}  // namespace rsnr
