// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "util.h"

namespace rsnr {

enum class Framework { GoogleTest, Catch2, Doctest, BoostTest, Pytest, Unknown };
const char* frameworkName(Framework f);
bool supported(Framework f);

struct SourceTest {
    std::string file;   // relative to the source root
    int line = 0;       // line of the macro
    int endLine = 0;    // line of the closing parenthesis
    int bodyEnd = 0;    // line of the closing brace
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

// EXPECT_EQ(a, b) and the like in the body of a test.
struct Check {
    int line = 0, endLine = 0;
    std::size_t test = 0;  // which of the tests of the file
    std::string text;      // the beginning of it, for people
};

struct ScannedFile {
    std::vector<SourceTest> tests;
    std::vector<Check> checks;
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
    std::function<bool(const fs::path&)> leave;  // directories that nobody has to be told about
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

// Calls take() with every wanted file and its path relative to the root. Gives back the directories it skipped.
std::vector<std::string> walkTree(const fs::path& root, const ScanOptions& options, const std::function<bool(const fs::path&)>& wanted, const std::function<void(const fs::path&, const std::string&)>& take);

}  // namespace rsnr
