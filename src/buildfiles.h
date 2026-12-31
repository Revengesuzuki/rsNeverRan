// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "util.h"

namespace rsnr {

// Where the project's build files name a source file.
struct Mention {
    enum class Kind { Nowhere, Commented, NotAdded, OtherBuildSystem, Conditional };
    Kind kind = Kind::Nowhere;
    std::string where;      // file:line
    std::string condition;  // enclosing if(...) in CMake, if any
    std::string line;       // commented-out files: the line itself, it often says why. NotAdded: what is missing
};

// The last part of every directory that a CMake file adds, with * for variables.
std::vector<std::string> directoriesAddedBy(const std::string& cmakeText);

class BuildFiles {
public:
    // cmakeRead: the CMake files that recorded builds went through. A glob in one of
    // those has had its chance; a glob in any other file may still pick the source up.
    // targets: the CMake targets of those builds. A target called foo_test that exists
    // and did not compile foo_test.cpp is no sign that anything else will.
    BuildFiles(const fs::path& root, const std::vector<std::string>& skippedDirs, const std::set<std::string>& cmakeRead = {}, std::set<std::string> targets = {}, const std::set<std::string>& addedOutside = {});
    // The strongest mention: live CMake code, then another build system, then a comment.
    Mention find(const std::string& sourceFile) const;

private:
    using Shared = std::shared_ptr<const std::string>;  // a line has thousands of words sometimes
    struct Token {
        std::string text;  // last path component
        std::string path;  // the token itself
        std::string where;
        Shared condition, line;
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
        std::string prefix, suffix, variable;
        std::string where;
    };
    void readGlobs(const std::string& rel, const std::vector<std::string>& code, const std::vector<Shared>& conditions);
    void read(const std::string& rel, const std::string& text, bool cmake, bool list);
    struct DirToken { std::string where, command; Shared commented; };  // commented: the line, if it is in a comment
    struct Loop {  // add_subdirectory(${name})
        std::string from;     // the directory it is called in, "" for the root
        std::string pattern;  // the last part of its argument, with * for variables
        std::string where;    // empty: in a file outside the source
    };
    std::string notAdded(const std::string& cmakeFile) const;  // why nothing reaches it, or ""
    bool reached(const std::string& cmakeFile, std::set<std::string>& seen) const;
    bool lineNames(const Token& t, const std::string& name) const;
    bool aboutAnother(const Token& t, const std::string& sourceFile, bool full) const;
    fs::path root_;
    std::vector<Token> tokens_;
    std::map<std::string, std::vector<std::size_t>> byText_, byPath_;  // where they are in tokens_
    std::vector<Glob> globs_;
    bool recursesOnVariable_ = false;  // there is a file(GLOB_RECURSE name ${variable})
    std::vector<Made> made_;
    std::map<std::string, std::vector<std::string>> parts_;  // variables put together from others, * for those
    std::vector<Loop> loops_;
    std::map<std::string, std::vector<DirToken>> dirs_;  // words in CMake files that may name a directory, by their last part
    std::set<std::string> lists_;     // every CMake file
    std::set<std::string> projects_;  // CMake files that call project()
    std::set<std::string> cmakeRead_, targets_;
    std::set<std::string> ownCommands_;  // functions and macros the project defines
};

}  // namespace rsnr
