// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <set>
#include <string>
#include <vector>

#include "json.h"
#include "scan.h"

namespace rsnr {

// What one build did with one test, best outcome first.
enum class State {
    Runs,         // listed by a test binary, and by CTest when the build uses CTest
    Skipped,      // the same, but it skipped itself in every run that CTest has a log of
    Off,          // DISABLED_, hidden tag, or DISABLED in CTest
    NotInCTest,   // listed by a binary that CTest does not start
    NotLinked,    // compiled, but the object never reached a binary
    CompiledOut,  // file compiled, test removed by #if
    Unclear,      // we cannot tell
    NotBuilt,     // its target exists but was not built
    NotCompiled,  // no target of this build reads the file
    // Only of pytest:
    Replaced,     // a later definition has the same name
    NoClass,      // in a class that pytest does not collect
    NotSelected,  // the results have other tests of the file, but not this one
    NotRead,      // the results have no test of the file
    LeftOut,      // the same, and the settings of pytest say why
    OtherName,    // no test for pytest: the name of the file is none that it collects, or every child class replaces it
};
const char* stateId(State s);
State stateFromId(const std::string& id);  // throws CannotCheck

struct RecordedTest {
    std::string file;
    int line = 0;
    std::string name;
    Framework framework = Framework::Unknown;
    State state = State::NotCompiled;
    std::string evidence;
};

// Lines with checks of tests that ran, in one source file.
struct CheckedLines {
    std::set<int> reached, missed;
};

struct Record {
    std::string job;
    std::string system;
    bool build = true;    // of a CMake build
    bool pytest = false;  // of runs of pytest
    bool usesCTest = false;
    bool hasLog = false;  // of a run of the tests
    std::vector<std::string> notes;
    std::vector<std::string> skippedDirs;
    std::vector<std::string> cmakeFiles;        // CMake files of the project this build read
    std::set<std::string> addedOutside;         // directories added by CMake files outside the project, * for variables
    std::vector<std::string> targets;           // CMake targets with compiled objects
    std::map<std::string, std::string> hashes;  // test file -> text hash
    std::vector<RecordedTest> tests;
    bool hasCoverage = false;
    std::map<std::string, CheckedLines> checks;  // from the coverage of a run of the tests

    Json toJson() const;
    static Record fromJson(const Json& j, const std::string& where);
};

struct RecordOptions {
    fs::path build;
    fs::path source;                   // empty: CMake's source directory
    std::string job;
    std::string configuration;         // Debug, Release, ... in a build directory that has several
    std::vector<std::string> direct;   // binaries CI starts without CTest
    std::vector<std::string> ctestArgs;
    std::vector<fs::path> logs;        // more logs of CTest than the one in the build directory
    std::vector<std::string> gcov;     // the program that reads the coverage. Empty: the one of the compiler
    std::vector<fs::path> pytest;      // files of pytest --junitxml
    std::string pytestRoot;            // the directory their names are relative to, below the source. Empty: work it out
    std::chrono::seconds listTimeout{60};
    ScanOptions scan;
};

// Throws CannotCheck if the build is unfinished or not a CMake build with Ninja, Makefiles or Visual Studio.
// Without a build, only the results of pytest are recorded.
Record makeRecord(RecordOptions options);

// Exposed for tests.
bool gtestFilterMatches(const std::string& filter, const std::string& name);
std::string plainGtestName(const std::string& listed);  // Inst/Suite.Name/0 -> Suite.Name
bool samePath(const std::string& sourceFile, const std::string& listedFile);

}  // namespace rsnr
