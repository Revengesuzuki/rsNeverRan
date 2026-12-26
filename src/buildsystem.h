// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <memory>
#include <optional>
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
    // The commands of custom targets, custom commands and POST_BUILD, with forward slashes on Windows.
    struct Step { std::string name, command; };
    virtual std::vector<Step> customSteps() const = 0;
    virtual std::string configuration() const { return ""; }  // for generators with several in one build
};

std::unique_ptr<BuildSystem> openNinja(const BuildDir& dir);
std::unique_ptr<BuildSystem> openMakefiles(const BuildDir& dir);
std::unique_ptr<BuildSystem> openVisualStudio(const BuildDir& dir);
std::unique_ptr<BuildSystem> openBuildSystem(const BuildDir& dir);  // by generator; throws CannotCheck

[[noreturn]] void unfinished(const std::string& why);

// Shared by the generators that are not asked but read.
class FileTimes {
public:
    explicit FileTimes(fs::path build) : build_(std::move(build)) {}
    // Calls unfinished() if the output is missing or older than one of its inputs.
    void requireFresh(const std::string& step, const std::string& output, const std::vector<std::string>& inputs, bool mustExist) const;

private:
    fs::path build_;
    mutable std::map<std::string, std::optional<fs::file_time_type>> times_;
};
std::string withoutBuildDir(const BuildDir& dir, const std::string& path);  // relative to it, if it is in there
std::vector<std::string> listFilesOfDirectories(const BuildDir& dir);       // see build_make.cpp
void dropOtherLanguages(BuildGraph& graph);                                 // no test is in a C or assembler object
std::string onlyOneBuilt(const std::vector<std::string>& configurations);   // throws CannotCheck if none is or several are

// Exposed for tests.
// The programs a command line starts itself, not through a wrapper it does not know. Relative to where it starts.
std::vector<std::string> programsStarted(const std::string& command);
std::vector<std::string> readDepfile(std::string_view text);  // the prerequisites in the output of gcc -MD
std::string makeWord(std::string_view word);                   // a file name as it is written in a makefile, unescaped

}  // namespace rsnr
