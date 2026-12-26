// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "util.h"

namespace rsnr {

enum class Framework { GoogleTest, Catch2, Doctest, BoostTest, Unknown };
const char* frameworkName(Framework f);
bool supported(Framework f);

struct SourceTest {
    std::string file;   // relative to the source root
    int line = 0;       // line of the macro
    int endLine = 0;    // line of the closing parenthesis
    std::string macro;  // TEST_F, TEST_CASE, ...
    std::string suite;  // GoogleTest only
    std::string name;   // Catch2, doctest: the text with escapes resolved; Boost.Test: suite/suite/name
    std::string tags;   // Catch2: [a][b], doctest and Boost.Test: the decorators
    std::string pattern;  // Catch2: name with * where a macro stands, if it has literal parts
    std::string guard;  // innermost #if around it, as "line:condition"
    bool literalName = true;  // false when the name is built by another macro
    Framework framework = Framework::Unknown;

    std::string fullName() const { return suite.empty() ? name : suite + "." + name; }
    bool parametrised() const;
    bool needsInstance() const;  // exists only if something else instantiates it
    bool switchedOff() const;  // DISABLED_, [.], [!benchmark], doctest::skip(), disabled()
};

struct ScannedFile {
    std::vector<SourceTest> tests;
    std::vector<std::string> includes;
    bool definesTestMacro = false;
    bool reachesOwnMacro = false;  // it, or a file it includes, defines TEST() or the like
    std::string hash;
};

// Reads one file's text. No macros are expanded.
ScannedFile scanText(const std::string& file, std::string_view text);

struct ScanOptions {
    std::vector<std::string> exclude;  // directories relative to the root
    std::vector<std::string> include;  // keep these even if they look vendored
    fs::path skip;                     // a build directory inside the source tree
    bool guessVendored = true;         // leave out third_party and the like, submodules and what Git ignores
};

struct SourceTree {
    std::map<std::string, ScannedFile> files;  // every C++ file, keyed by relative path
    std::map<std::string, std::vector<std::string>> includers;  // by the last part of what they include
    std::vector<std::string> skippedDirs;      // vendored code, submodules and what Git ignores
    std::size_t testCount(Framework f) const;
};

// Files that include the given one, matched by path suffix.
std::vector<std::string> includersOf(const SourceTree& tree, const std::string& file);

bool wildcardMatch(std::string_view pattern, std::string_view text);  // * and ?

SourceTree scanTree(const fs::path& root, const ScanOptions& options);

}  // namespace rsnr
