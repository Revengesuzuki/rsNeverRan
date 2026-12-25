// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "util.h"

namespace rsnr {

// The files of one build and what went into them. Paths of outputs are relative to
// the build directory, inputs may also be absolute. All with forward slashes.
struct BuildGraph {
    struct Object {
        std::vector<std::string> inputs;  // its source file and what else the generator names
        std::vector<std::string> reads;   // every file the compiler opened
        bool built = false;
    };
    enum class Kind { Program, SharedLibrary, StaticLibrary };
    struct Linked {
        Kind kind = Kind::Program;
        std::vector<std::string> inputs;
    };
    std::map<std::string, Object> objects;
    std::map<std::string, Linked> linked;
    std::vector<std::string> cmakeFiles;  // what CMake read to make this build
};

struct BuildDir {
    fs::path path;
    std::string named;           // the same directory as CMake wrote it, symlinks included
    std::string generator, makeProgram, cmake;
    std::string configuration;   // asked for by the user, may be empty
};

class BuildSystem {
public:
    virtual ~BuildSystem() = default;
    // Throws CannotCheck if these outputs, or everything in "all", are missing or out of date.
    // A half-finished build looks exactly like tests lost by the linker.
    virtual void requireFinished(const std::vector<std::string>& outputs) const = 0;
    virtual BuildGraph graph() const = 0;
    virtual std::string configuration() const { return ""; }  // for generators with several in one build
};

std::unique_ptr<BuildSystem> openNinja(const BuildDir& dir);
std::unique_ptr<BuildSystem> openMakefiles(const BuildDir& dir);
std::unique_ptr<BuildSystem> openBuildSystem(const BuildDir& dir);  // by generator; throws CannotCheck

[[noreturn]] void unfinished(const std::string& why);

// Exposed for tests.
std::vector<std::string> readDepfile(std::string_view text);  // the prerequisites in the output of gcc -MD
std::string makeWord(std::string_view word);                   // a file name as it is written in a makefile, unescaped

}  // namespace rsnr
