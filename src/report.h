// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>

#include "record.h"

namespace rsnr {

// Why a test is in no recorded build.
enum class Cause {
    NoBuildFile, CommentedOut, NotAdded, NotBuilt, NotInCTest, NotLinked,
    Replaced, NoClass, NotSelected, NotRead,                               // of pytest. Up to here findings
    Skipped, ConditionFalse, OtherBuildSystem, CompiledOut, LeftOut, Off,          // listed, fail only with --strict (Off never)
    Unclear,                                                     // could not be checked
};
bool isFinding(Cause c, bool strict);

struct Entry {
    RecordedTest test;  // state and evidence from the build that got furthest
    Cause cause = Cause::Unclear;
    std::string why;
};

// A line with a check that no run reached, although its test ran.
struct LostCheck {
    std::string file, test, text;
    int line = 0;
};

struct Report {
    std::vector<std::string> jobs;
    std::vector<std::string> notes;
    std::vector<std::string> skippedDirs;
    bool anyCompiled = false;  // some test file was compiled in some build
    std::size_t inSource = 0, seen = 0, allowed = 0;
    std::map<std::string, std::size_t> outOfScope;  // doctest and the like
    std::vector<Entry> entries;                     // everything not seen, sorted by file and line
    std::size_t checked = 0, checksAllowed = 0;     // lines with a check in tests that ran with coverage
    std::vector<LostCheck> lostChecks;
    std::vector<std::string> covered;               // the jobs with coverage
    bool strict = false;
    std::string noun = "build";                     // what was recorded: build, run of pytest, or job for both

    std::size_t count(Cause c) const;
    std::size_t findings() const;
    int exitCode() const;
};

struct ReportOptions {
    fs::path source;
    std::vector<fs::path> records;
    fs::path allowFile;
    bool strict = false;
};

Report makeReport(const ReportOptions& options);  // throws CannotCheck

std::string asText(const Report& r, bool all);
std::string asMarkdown(const Report& r);
std::string asAnnotations(const Report& r);
Json asJson(const Report& r);

}  // namespace rsnr
