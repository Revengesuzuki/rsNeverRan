// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "record.h"

namespace rsnr {

// One <testcase> of the file that pytest --junitxml writes.
struct PytestResult {
    std::string classname, name;
    std::string why;       // of the skip or the error
    bool skipped = false;  // an expected failure ran, unless it says run=False
    bool broken = false;   // the file could not be imported
};
std::vector<PytestResult> readPytestResults(std::string_view xml);  // throws std::runtime_error

// The settings of pytest that decide what it collects.
struct PytestSettings {
    std::string file;  // pyproject.toml, relative to the source. Empty: there are none
    std::string dir;   // its directory
    std::vector<std::string> files{"test_*.py", "*_test.py"}, classes{"Test"}, functions{"test"}, testpaths;
    std::vector<std::string> norecurse{"*.egg", ".*", "_darcs", "build", "CVS", "dist", "node_modules", "venv", "{arch}"};
    std::vector<std::string> options;  // addopts
};
// Reads one file. False if pytest would go on to the next one.
bool readPytestSettings(const std::string& name, std::string_view text, PytestSettings& s);

bool fileNameMatch(std::string_view pattern, std::string_view text);  // fnmatch of Python: * ? [a-z] [!a]

// Adds what the runs of pytest did with every test in the Python files below the source.
void recordPytest(const fs::path& source, const RecordOptions& options, Record& r);

}  // namespace rsnr
