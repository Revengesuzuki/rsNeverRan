// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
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
    // targets: the CMake targets of those builds. A target called foo_test that exists
    // and did not compile foo_test.cpp is no sign that anything else will.
    BuildFiles(const fs::path& root, const std::vector<std::string>& skippedDirs, std::set<std::string> cmakeRead = {}, std::set<std::string> targets = {});
    // The strongest mention: live CMake code, then another build system, then a comment.
    Mention find(const std::string& sourceFile) const;

private:
    struct Token {
        std::string text;  // last path component
        std::string path;  // the token itself
        std::string where, condition, line;
        bool commented = false, cmake = false, list = false;
        std::string command;  // the CMake command it is an argument of
    };
    struct Glob {
        std::string pattern;  // relative to the root
        bool recursive = false;
        std::string where, condition;
        std::string command;  // the pattern is an argument of this command and not of file(GLOB)
    };
    struct Made {  // "${name}_test.cpp": a file name put together in CMake
        std::string prefix, suffix;
        std::string where;
    };
    void readGlobs(const std::string& rel, const std::vector<std::string>& code, const std::vector<std::string>& conditions);
    void read(const std::string& rel, const std::string& text, bool cmake, bool list);
    bool aboutAnother(const Token& t, const std::string& sourceFile, bool full) const;
    fs::path root_;
    std::vector<Token> tokens_;
    std::map<std::string, std::vector<std::size_t>> byText_, byPath_;  // where they are in tokens_
    std::vector<Glob> globs_;
    bool recursesOnVariable_ = false;  // there is a file(GLOB_RECURSE name ${variable})
    std::vector<Made> made_;
    std::set<std::string> cmakeRead_, targets_;
    std::set<std::string> ownCommands_;  // functions and macros the project defines
};

}  // namespace rsnr
