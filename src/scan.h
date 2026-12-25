// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "util.h"

namespace rsnr {

enum class Framework { GoogleTest, Catch2, Doctest, Unknown };
const char* frameworkName(Framework f);

struct SourceTest {
    std::string file;   // relative to the source root
    int line = 0;       // line of the macro
    int endLine = 0;    // line of the closing parenthesis
    std::string macro;  // TEST_F, TEST_CASE, ...
    std::string suite;  // GoogleTest only
    std::string name;   // Catch2: the test name with escapes resolved
    std::string tags;   // Catch2 only
    std::string guard;  // innermost #if around it, as "line:condition"
    bool literalName = true;  // false when the name is built by another macro
    Framework framework = Framework::Unknown;

    std::string fullName() const { return suite.empty() ? name : suite + "." + name; }
    bool parametrised() const;
    bool switchedOff() const;  // DISABLED_, [.], [!benchmark]
};

struct ScannedFile {
    std::vector<SourceTest> tests;
    std::vector<std::string> includes;
    bool definesTestMacro = false;
    std::string hash;
};

// Reads one file's text. No macros are expanded.
ScannedFile scanText(const std::string& file, std::string_view text);

struct ScanOptions {
    std::vector<std::string> exclude;  // directories relative to the root
    std::vector<std::string> include;  // keep these even if they look vendored
    fs::path skip;                     // a build directory inside the source tree
};

struct SourceTree {
    std::map<std::string, ScannedFile> files;  // every C++ file, keyed by relative path
    std::vector<std::string> skippedDirs;      // vendored code and submodules
    std::size_t testCount(Framework f) const;
};

SourceTree scanTree(const fs::path& root, const ScanOptions& options);

}  // namespace rsnr
