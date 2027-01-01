// SPDX-License-Identifier: GPL-3.0-or-later
#include "scan.h"

#include <algorithm>
#include <cctype>
#include <deque>

namespace rsnr {
namespace {

bool identChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

const std::set<std::string, std::less<>> kGtest{"TEST", "TEST_F", "TEST_P", "GTEST_TEST", "GTEST_TEST_F", "TYPED_TEST", "TYPED_TEST_P"};

// Macro name -> index of the test name argument.
const std::map<std::string, int, std::less<>> kCatch{
    {"TEST_CASE", 0}, {"SCENARIO", 0}, {"TEMPLATE_TEST_CASE", 0}, {"TEMPLATE_TEST_CASE_SIG", 0},
    {"TEMPLATE_PRODUCT_TEST_CASE", 0}, {"TEMPLATE_PRODUCT_TEST_CASE_SIG", 0}, {"TEMPLATE_LIST_TEST_CASE", 0},
    {"TEST_CASE_METHOD", 1}, {"SCENARIO_METHOD", 1}, {"TEST_CASE_PERSISTENT_FIXTURE", 1},
    {"TEMPLATE_TEST_CASE_METHOD", 1}, {"TEMPLATE_TEST_CASE_METHOD_SIG", 1},
    {"TEMPLATE_PRODUCT_TEST_CASE_METHOD", 1}, {"TEMPLATE_PRODUCT_TEST_CASE_METHOD_SIG", 1},
    {"TEMPLATE_LIST_TEST_CASE_METHOD", 1},
    // doctest, which has TEST_CASE and SCENARIO as well
    {"TEST_CASE_TEMPLATE", 0}, {"TEST_CASE_TEMPLATE_DEFINE", 0}, {"SCENARIO_TEMPLATE", 0}, {"SCENARIO_TEMPLATE_DEFINE", 0}, {"TEST_CASE_FIXTURE", 1},
};

const std::map<std::string, int, std::less<>> kBoost{
    {"BOOST_AUTO_TEST_CASE", 0}, {"BOOST_FIXTURE_TEST_CASE", 0}, {"BOOST_AUTO_TEST_CASE_TEMPLATE", 0}, {"BOOST_FIXTURE_TEST_CASE_TEMPLATE", 0},
    {"BOOST_DATA_TEST_CASE", 0}, {"BOOST_DATA_TEST_CASE_F", 1},
};

// A macro that checks something. FAIL() is none, because it is good if nothing reaches that.
bool checks(std::string_view id) {
    for (std::string_view p : {"EXPECT_", "ASSERT_", "BOOST_CHECK", "BOOST_REQUIRE"}) if (startsWith(id, p)) return true;
    for (std::string_view p : {"CATCH_", "DOCTEST_"}) if (startsWith(id, p)) id.remove_prefix(p.size());
    return id == "CHECK" || id == "REQUIRE" || startsWith(id, "CHECK_") || startsWith(id, "REQUIRE_") || id == "BOOST_TEST" || id == "BOOST_TEST_REQUIRE";
}
// What is inside runs in another process, which leaves no coverage behind when it dies.
bool endsProcess(std::string_view id) {
    if (!startsWith(id, "EXPECT_") && !startsWith(id, "ASSERT_")) return false;
    return id.find("_DEATH") != id.npos || endsWith(id, "_EXIT");
}

// Walks the text once and keeps a line counter.
class Scanner {
public:
    Scanner(std::string file, std::string_view s) : file_(std::move(file)), s_(s) {}

    ScannedFile go() {
        while (i_ < s_.size()) step();
        if (!forks_.empty()) {
            auto& c = result_.checks;
            c.erase(std::remove_if(c.begin(), c.end(), [&](const Check& x) { return forks_.count(x.test) > 0; }), c.end());
        }
        return std::move(result_);
    }

private:
    char at(std::size_t k) const { return k < s_.size() ? s_[k] : '\0'; }

    void advance(std::size_t to) {
        to = std::min(to, s_.size());
        line_ += static_cast<int>(std::count(s_.begin() + static_cast<std::ptrdiff_t>(i_), s_.begin() + static_cast<std::ptrdiff_t>(to), '\n'));
        i_ = to;
    }

    // The length of a backslash at the end of a line and the line end, or 0.
    std::size_t continued(std::size_t k) const {
        if (s_[k] != '\\') return 0;
        return at(k + 1) == '\n' ? 2 : at(k + 1) == '\r' && at(k + 2) == '\n' ? 3 : 0;
    }

    // End of the comment, literal or raw string that starts at k; k itself if none does.
    std::size_t skipToken(std::size_t k) const {
        char c = at(k);
        if (c == '/' && at(k + 1) == '/') {
            while (k < s_.size() && s_[k] != '\n') k += std::max<std::size_t>(1, continued(k));
            return k;
        }
        if (c == '/' && at(k + 1) == '*') {
            auto e = s_.find("*/", k + 2);
            return e == s_.npos ? s_.size() : e + 2;
        }
        if (c == '"') {
            if (k > 0 && s_[k - 1] == 'R' && rawPrefix(k - 1)) {
                auto open = s_.find('(', k);
                if (open != s_.npos && open - k <= 17) {
                    std::string end = ")" + std::string(s_.substr(k + 1, open - k - 1)) + "\"";
                    auto e = s_.find(end, open);
                    return e == s_.npos ? s_.size() : e + end.size();
                }
            }
            return quoted(k, '"');
        }
        if (c == '\'') {
            if (k > 0 && std::isxdigit(static_cast<unsigned char>(s_[k - 1])) && std::isxdigit(static_cast<unsigned char>(at(k + 1))) && inNumber(k)) return k + 1;
            return quoted(k, '\'');
        }
        return k;
    }
    // R, uR, UR, LR or u8R, not the tail of a longer identifier.
    bool rawPrefix(std::size_t r) const {
        std::size_t b = r;
        while (b > 0 && identChar(s_[b - 1])) --b;
        auto p = s_.substr(b, r - b);
        return p.empty() || p == "u" || p == "U" || p == "L" || p == "u8";
    }
    bool inNumber(std::size_t k) const {  // 1'000'000
        std::size_t b = k;
        while (b > 0 && k - b < 100 && (identChar(s_[b - 1]) || s_[b - 1] == '\'')) --b;
        return k - b == 100 || std::isdigit(static_cast<unsigned char>(at(b)));
    }
    std::size_t quoted(std::size_t k, char q) const {
        for (++k; k < s_.size() && s_[k] != q; ++k) {
            if (s_[k] == '\n') return k;
            if (s_[k] == '\\') k += std::max<std::size_t>(1, continued(k) - (continued(k) > 0));
        }
        return std::min(k + 1, s_.size());
    }

    // Past spaces, comments and continued lines.
    std::size_t skipBlank(std::size_t k) const {
        while (k < s_.size()) {
            if (std::isspace(static_cast<unsigned char>(s_[k]))) ++k;
            else if (const auto n = continued(k)) k += n;
            else if (const auto t = s_[k] == '/' ? skipToken(k) : k; t != k) k = t;
            else break;
        }
        return k;
    }

    // Directives may stand before the body, and all of it may be a try block.
    bool bodyAt(std::size_t k) const {
        for (k = skipBlank(k); at(k) == '#'; k = skipBlank(k))
            while (k < s_.size() && s_[k] != '\n') {
                const auto n = continued(k);
                const auto t = n ? k + n : skipToken(k);
                k = t == k ? k + 1 : t;
            }
        if (s_.substr(k, 3) == "try" && !identChar(at(k + 3))) k = skipBlank(k + 3);
        return at(k) == '{';
    }

    void step() {
        char c = s_[i_];
        if (c == '\n') { lineStart_ = true; advance(i_ + 1); return; }
        if (std::isspace(static_cast<unsigned char>(c))) { ++i_; return; }
        if (c == '#' && lineStart_) { directive(); return; }
        if (auto e = skipToken(i_); e != i_) {
            if (c != '/') lineStart_ = false;  // a directive may follow a comment
            advance(e);
            return;
        }
        lineStart_ = false;
        if (identChar(c)) {
            std::size_t e = i_;
            while (identChar(at(e))) ++e;
            // foo.TEST(...) and ns::TEST(...) are ordinary calls
            char before = i_ ? s_[i_ - 1] : '\0';
            if (const auto id = s_.substr(i_, e - i_); i_ < bodyEnd_ && before != '.' && before != '>' && (id == "fork" || id == "vfork") && at(skipBlank(e)) == '(') forks_.insert(result_.tests.size() - 1);
            if (before != '.' && before != ':' && before != '>') macro(std::string(s_.substr(i_, e - i_)), e);
            else i_ = e;
            return;
        }
        ++i_;
    }

    void directive() {
        const int line = line_;
        std::string text;
        std::size_t k = i_ + 1;
        while (k < s_.size() && s_[k] != '\n') {
            if (const auto n = continued(k)) {
                k += n;
                text += ' ';
            } else if (s_[k] == '/' && (at(k + 1) == '/' || at(k + 1) == '*')) {
                k = skipToken(k);
                text += ' ';
            } else if (auto e = skipToken(k); e != k) {
                text += s_.substr(k, e - k);
                k = e;
            } else text += s_[k++];
        }
        advance(k);
        text = trim(text);
        auto cut = std::find_if(text.begin(), text.end(), [](char ch) { return !identChar(ch); });
        std::string word(text.begin(), cut), rest = trim(std::string_view(text).substr(word.size()));

        if (rest.size() > 300 && word != "include" && word != "define") rest = rest.substr(0, 300) + "...";
        if (word == "if" || word == "ifdef" || word == "ifndef") guards_.push_back({line, "#" + word + " " + rest});
        else if (word == "elif" || word == "elifdef" || word == "elifndef") {
            if (!guards_.empty()) guards_.back() = {line, "#" + word + " " + rest};
        } else if (word == "else") {
            if (guards_.empty()) return;
            const std::string& of = guards_.back().second;
            guards_.back() = {line, startsWith(of, "#else") ? of : "#else of " + of};
        } else if (word == "endif") {
            if (!guards_.empty()) guards_.pop_back();
        } else if (word == "include" && rest.size() > 2) {
            auto e = rest.find_first_of(">\"", 1);
            if (e != rest.npos) result_.includes.push_back(rest.substr(1, e - 1));
        } else if (word == "define") {
            for (auto m : {"TEST(", "TEST_F(", "TEST_CASE("})
                if (startsWith(rest, m)) result_.definesTestMacro = true;
        }
    }

    // A check that can only fail, as EXPECT_TRUE(false), stands where nothing may come. text: its arguments
    static bool alwaysFails(std::string_view id, const std::string& text) {
        const bool no = id.find("_FALSE") != id.npos;
        const auto plain = {"CHECK", "REQUIRE", "TEST", "_TRUE", "_MESSAGE", "_UNARY", "_NOFAIL"};
        if (!no && std::none_of(plain.begin(), plain.end(), [&](std::string_view end) { return endsWith(id, end); })) return false;  // EXPECT_EQ(0, x)
        const std::string first = trim(std::string_view(text).substr(0, text.find_first_of(",)")));
        if (!no) return first == "false" || first == "0" || first == "nullptr" || first == "!true" || startsWith(first, "!\"") || startsWith(first, "false &&") || startsWith(first, "0 &&");
        if (!startsWith(first, "\"")) return first == "true" || first == "1" || first == "!false" || startsWith(first, "true ||");
        std::size_t end = text.find('"') + 1;
        while (end < text.size() && text[end] != '"') end += text[end] == '\\' ? 2 : 1;
        end = text.find_first_not_of(" \t\r\n", std::min(end + 1, text.size()));
        return end != text.npos && (text[end] == ',' || text[end] == ')');
    }

    void check(const std::string& id, std::size_t after) {
        const std::size_t open = skipBlank(after);
        i_ = after;
        if (at(open) != '(') return;
        nested_ = after < checkEnd_ ? nested_ + 1 : 0;
        if (nested_ > 20) return;
        std::string text;
        std::size_t e = open;
        for (int depth = 0; e < s_.size(); ++e) {
            const char x = s_[e];
            const auto t = skipToken(e), to = t == e ? e + 1 : t;
            if (text.size() < 200 && (x != '/' || t == e)) text += s_.substr(e, to - e);
            if (t != e) { e = t - 1; continue; }
            if (x == '(') ++depth;
            if (x == ')' && --depth == 0) break;
        }
        if (nested_ == 0) checkEnd_ = e;
        if (endsProcess(id)) processEnd_ = std::max(processEnd_, e);
        else if (after < processEnd_) return;
        if (alwaysFails(id, text.substr(1))) return;
        Check c;
        auto lines = [&](std::size_t from, std::size_t to) { return static_cast<int>(std::count(s_.begin() + static_cast<std::ptrdiff_t>(from), s_.begin() + static_cast<std::ptrdiff_t>(to), '\n')); };
        c.line = line_;
        c.endLine = line_ + lines(after, std::min(e, s_.size()));
        c.test = result_.tests.size() - 1;
        for (char x : id + text) if (!std::isspace(static_cast<unsigned char>(x))) c.text += x; else if (!c.text.empty() && c.text.back() != ' ') c.text += ' ';
        if (c.text.size() > 100) {
            std::size_t n = 97;
            while ((c.text[n] & 0xC0) == 0x80) --n;  // not in the middle of a letter
            c.text = c.text.substr(0, n) + "...";
        }
        result_.checks.push_back(std::move(c));
    }

    // Where the body that starts after the parentheses ends.
    std::size_t endOfBody(std::size_t k) const {
        for (int depth = 0; k < s_.size(); ++k) {
            if (const auto t = skipToken(k); t != k) { k = t - 1; continue; }
            if (s_[k] == '{') ++depth;
            if (s_[k] == '}' && --depth <= 0) return k;
        }
        return s_.size();
    }

    void macro(const std::string& id, std::size_t after) {
        if (after < bodyEnd_ && checks(id)) { check(id, after); return; }
        std::string_view bare = id;
        for (std::string_view p : {"CATCH_", "DOCTEST_"}) if (startsWith(bare, p)) bare.remove_prefix(p.size());
        const bool g = kGtest.count(id) > 0;
        const auto c = kCatch.find(bare);
        const auto boost = kBoost.find(id);
        const bool suite = id == "BOOST_AUTO_TEST_SUITE" || id == "BOOST_FIXTURE_TEST_SUITE";
        if (id == "BOOST_AUTO_TEST_SUITE_END" && !suites_.empty()) suites_.pop_back();
        const bool ours = g || suite || c != kCatch.end() || boost != kBoost.end();
        const std::size_t k = ours ? skipBlank(after) : after;
        if (!ours || at(k) != '(') { i_ = after; return; }

        const int startLine = line_;
        std::vector<std::string> args(1);
        int depth = 0;
        std::size_t e = k;
        for (; e < s_.size(); ++e) {
            char x = s_[e];
            if (const auto n = continued(e)) { args.back() += ' '; e += n - 1; continue; }
            if (auto t = skipToken(e); t != e) {
                if (x == '"' || x == '\'') args.back() += s_.substr(e, t - e);
                e = t - 1;
                continue;
            }
            if (x == '(' || x == '{' || x == '[') { if (depth++) args.back() += x; continue; }
            if (x == ')' || x == '}' || x == ']') { if (--depth == 0) break; args.back() += x; continue; }
            if (x == ',' && depth == 1) { args.emplace_back(); continue; }
            args.back() += x == '\n' || x == '\r' ? ' ' : x;
        }
        for (auto& a : args) a = trim(a);
        advance(e + 1);
        const int endLine = line_;

        if (suite) { suites_.push_back(args[0]); return; }

        // A test has a body. Without one it is a call or a declaration.
        if (!bodyAt(i_)) return;

        SourceTest t;
        t.file = file_;
        t.line = startLine;
        t.endLine = endLine;
        t.macro = id;
        if (!guards_.empty()) t.guard = std::to_string(guards_.back().first) + ":" + guards_.back().second;
        if (g) {
            if (args.size() != 2) return;
            t.suite = args[0];
            t.name = args[1];
            auto plain = [](const std::string& s) { return !s.empty() && std::all_of(s.begin(), s.end(), identChar); };
            t.literalName = plain(t.suite) && plain(t.name);
        } else if (boost != kBoost.end()) {
            const auto n = static_cast<std::size_t>(boost->second);
            if (args.size() <= n || args[n].empty()) return;
            t.framework = Framework::BoostTest;
            for (const auto& s : suites_) t.name += s + "/";
            t.name += args[n];
            t.literalName = std::all_of(t.name.begin(), t.name.end(), [](char x) { return identChar(x) || x == '/'; });
            for (std::size_t a = n + 1; a < args.size(); ++a) if (startsWith(args[a], "*")) t.tags += args[a];
        } else {
            auto n = static_cast<std::size_t>(c->second);
            std::string decorators;
            if (args.size() > n) decorators = cutDecorators(args[n]);
            if (args.size() > n) t.literalName = unquote(args[n], t.name, &t.pattern) && !t.name.empty();
            else t.literalName = false;
            if (t.literalName || t.name.size() < 4) t.pattern.clear();
            if (!decorators.empty()) t.tags = decorators;
            else if (args.size() > n + 1) unquote(args[n + 1], t.tags);
            if (startsWith(bare, "SCENARIO")) t.name = "Scenario: " + t.name;
        }
        // With a brace in each branch of an #if there may be no end.
        inBody_ = i_ < bodyEnd_ ? inBody_ + 1 : 0;
        if (!result_.tests.empty() && result_.tests.back().bodyEnd >= t.line) result_.tests.back().bodyEnd = t.line - 1;
        bodyEnd_ = bodyEnd_ == s_.size() || inBody_ > 100 ? s_.size() : endOfBody(i_);
        t.bodyEnd = line_ + static_cast<int>(std::count(s_.begin() + static_cast<std::ptrdiff_t>(i_), s_.begin() + static_cast<std::ptrdiff_t>(bodyEnd_), '\n'));
        result_.tests.push_back(std::move(t));
    }

    // doctest: "name" * doctest::skip() * doctest::timeout(1)
    static std::string cutDecorators(std::string& a) {
        bool quoted = false;
        for (std::size_t k = 0; k < a.size() && a[0] == '"'; ++k) {
            if (quoted && a[k] == '\\') ++k;
            else if (a[k] == '"') quoted = !quoted;
            else if (!quoted && a[k] == '*') {
                const std::string rest = trim(std::string_view(a).substr(k + 1));
                a = trim(std::string_view(a).substr(0, k));
                return rest;
            }
        }
        return "";
    }

    // Joins adjacent literals. False if anything but literals is in there.
    static bool unquote(const std::string& a, std::string& out, std::string* pattern = nullptr) {
        bool clean = true, gap = false;
        std::size_t k = 0;
        while (k < a.size()) {
            if (std::isspace(static_cast<unsigned char>(a[k]))) { ++k; continue; }
            const std::size_t from = out.size();
            if (startsWith(std::string_view(a).substr(k), "R\"")) {  // R"x(text)x"
                const std::size_t open = a.find('(', k), start = std::min(open, a.size() - 1) + 1;
                const std::size_t close = open == a.npos ? a.npos : a.find(")" + a.substr(k + 2, open - k - 2) + "\"", start);
                if (close == a.npos) return false;
                out += a.substr(start, close - start);
                if (pattern) *pattern += (gap ? "*" : "") + out.substr(from);
                gap = false;
                k = a.find('"', close) + 1;
                continue;
            }
            if (a[k] != '"') { clean = false; gap = true; ++k; continue; }
            for (++k; k < a.size() && a[k] != '"'; ++k) {
                if (a[k] != '\\' || k + 1 >= a.size()) { out += a[k]; continue; }
                char e = a[++k];
                if (e == 'n') out += '\n';
                else if (e == 't') out += '\t';
                else if (e == '"' || e == '\\' || e == '\'' || e == '?') out += e;
                else { out += '\\'; out += e; clean = false; }
            }
            ++k;
            if (pattern) *pattern += (gap ? "*" : "") + out.substr(from);
            gap = false;
        }
        if (pattern && gap) *pattern += '*';
        return clean;
    }

    std::string file_;
    std::string_view s_;
    std::size_t i_ = 0;
    int line_ = 1;
    bool lineStart_ = true;
    std::vector<std::pair<int, std::string>> guards_;
    std::vector<std::string> suites_;  // open Boost.Test suites
    std::size_t bodyEnd_ = 0;     // of the test we are in
    int inBody_ = 0;              // tests in the body of a test, one in the other
    std::size_t checkEnd_ = 0;    // of the check we are in
    std::size_t processEnd_ = 0;  // of EXPECT_DEATH(...)
    int nested_ = 0;              // checks in the arguments of a check
    std::set<std::size_t> forks_; // tests that start a process, which may leave with _exit() and without its coverage
    ScannedFile result_;
};

bool cxxFile(const fs::path& p) {
    static const std::set<std::string> ext{".cc", ".cpp", ".cxx", ".c++", ".C", ".CPP", ".ixx", ".cppm", ".cxxm", ".ccm", ".c++m", ".mpp", ".h", ".hh", ".hpp", ".hxx", ".inc", ".inl", ".ipp", ".tpp", ".cu", ".mm"};
    return ext.count(p.extension().string()) > 0;
}

bool vendoredName(std::string n) {
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    n.erase(std::remove_if(n.begin(), n.end(), [](char c) { return c == '_' || c == '-'; }), n.end());
    static const std::set<std::string> names{"thirdparty", "3rdparty", "external", "externals", "extern", "vendor", "vendored",
                                             "submodules", "subprojects", "nodemodules", "deps", "gtest", "gmock", "catch", "catch2"};
    return names.count(n) > 0 || startsWith(n, "googletest") || startsWith(n, "googlemock");
}

// Some projects keep their own tests in a directory called gtest. It is a copy
// of the framework only if the framework's headers are in it.
bool ownTestsInFrameworkDir(const fs::path& dir) {
    std::string n = dir.filename().string();
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (n != "gtest" && n != "gmock" && n != "catch" && n != "catch2") return false;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string f = it->path().filename().string();
        if (startsWith(f, "gtest-") || startsWith(f, "gmock-") || startsWith(f, "catch_") || f == "gtest.h" || f == "gmock.h" || f == "catch.hpp") return false;
    }
    return true;
}

std::vector<std::string> submodulePaths(const fs::path& root) {
    std::vector<std::string> v;
    std::error_code ec;
    if (!fs::exists(root / ".gitmodules", ec)) return v;
    for (const auto& l : splitLines(readFile(root / ".gitmodules"))) {
        std::string t = trim(l);
        if (startsWith(t, "path") && t.find('=') != t.npos) v.push_back(trim(std::string_view(t).substr(t.find('=') + 1)));
    }
    return v;
}

// Directories without a single file of the repository, such as packages that CMake downloaded into the
// source tree. Empty if this is no Git checkout.
std::set<std::string> ignoredByGit(const fs::path& root) {
    std::set<std::string> v;
    const auto r = run({"git", "-c", "core.fsmonitor=false", "ls-files", "-z", "--others", "--ignored", "--exclude-standard", "--directory"}, root, std::chrono::seconds(60));
    if (!r.started || r.code != 0) return v;
    for (std::size_t at = 0, end; (end = r.out.find('\0', at)) != r.out.npos; at = end + 1)
        if (std::string p = r.out.substr(at, end - at); endsWith(p, "/")) v.insert(p.substr(0, p.size() - 1));
    if (v.count(".") || v.count("")) v.clear();  // the whole directory is ignored, so that says nothing
    return v;
}

bool holdsOne(const fs::path& dir, const std::function<bool(const fs::path&)>& wanted) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        if (wanted(it->path())) return true;
    return false;
}

// "x.h" in a/b.cpp means a/x.h if there is one.
std::string besideIncluder(const std::string& includer, const std::string& inc) {
    return (fs::path(includer).parent_path() / inc).lexically_normal().generic_string();
}

// Decides which framework a file's macros belong to by following its includes.
// Quoted includes are matched to files in the tree by path suffix.
class IncludeGraph {
public:
    explicit IncludeGraph(const std::map<std::string, ScannedFile>& files) : files_(files) {
        for (const auto& [name, f] : files) byBase_[name.substr(name.rfind('/') + 1)].push_back(name);
    }

    std::set<Framework> reach(const std::string& start, bool& ownMacro) const {
        std::set<Framework> found;
        std::set<std::string> seen{start};
        std::deque<std::string> todo{start};
        while (!todo.empty() && seen.size() < 4000) {
            const std::string at = todo.front();
            const ScannedFile& f = files_.at(at);
            todo.pop_front();
            if (f.definesTestMacro) ownMacro = true;
            for (const auto& inc : f.includes) {
                const std::string base = inc.substr(inc.rfind('/') + 1);
                if (base == "gtest.h" || base == "gmock.h" || startsWith(base, "gtest-") || startsWith(base, "gmock-")) { found.insert(Framework::GoogleTest); continue; }
                if (startsWith(inc, "catch2/") || base == "catch.hpp" || startsWith(base, "catch_")) { found.insert(Framework::Catch2); continue; }
                if (startsWith(base, "doctest")) { found.insert(Framework::Doctest); continue; }
                auto it = byBase_.find(base);
                if (it == byBase_.end()) continue;
                std::string tail = inc;
                while (startsWith(tail, "../") || startsWith(tail, "./")) tail.erase(0, tail.find('/') + 1);
                if (const std::string beside = besideIncluder(at, inc); files_.count(beside)) {
                    if (seen.insert(beside).second) todo.push_back(beside);
                    continue;
                }
                for (const auto& c : it->second)
                    if ((c == tail || endsWith(c, "/" + tail)) && seen.insert(c).second) todo.push_back(c);
            }
        }
        return found;
    }

private:
    const std::map<std::string, ScannedFile>& files_;
    std::map<std::string, std::vector<std::string>> byBase_;
};

}  // namespace

const char* frameworkName(Framework f) {
    switch (f) {
        case Framework::GoogleTest: return "GoogleTest";
        case Framework::Catch2: return "Catch2";
        case Framework::Doctest: return "doctest";
        case Framework::BoostTest: return "Boost.Test";
        case Framework::Pytest: return "pytest";
        default: return "unknown framework";
    }
}

bool supported(Framework f) { return f != Framework::Unknown; }

bool SourceTest::needsInstance() const { return macro == "TEST_P" || macro == "TYPED_TEST_P" || endsWith(macro, "_DEFINE"); }

bool SourceTest::parametrised() const {
    return macro == "TEST_P" || startsWith(macro, "TYPED_") || macro.find("TEMPLATE") != macro.npos;
}

bool SourceTest::switchedOff() const {
    if (!suite.empty()) return startsWith(suite, "DISABLED_") || startsWith(name, "DISABLED_");
    return tags.find("[.") != tags.npos || tags.find("[!benchmark]") != tags.npos || tags.find("[!hide]") != tags.npos
           || tags.find("skip()") != tags.npos || tags.find("skip(true)") != tags.npos || tags.find("disabled()") != tags.npos;
}

bool wildcardMatch(std::string_view pat, std::string_view s) {
    std::size_t p = 0, i = 0, star = pat.npos, mark = 0;
    while (i < s.size()) {
        if (p < pat.size() && pat[p] == '*') { star = p++; mark = i; }
        else if (p < pat.size() && (pat[p] == '?' || pat[p] == s[i])) { ++p; ++i; }
        else if (star != pat.npos) { p = star + 1; i = ++mark; }
        else return false;
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

std::vector<std::string> includersOf(const SourceTree& tree, const std::string& file) {
    const std::string base = file.substr(file.rfind('/') + 1);
    std::vector<std::string> v;
    const auto candidates = tree.includers.find(base);
    if (candidates == tree.includers.end()) return v;
    for (const auto& name : candidates->second) {
        if (name == file) continue;
        for (const auto& inc : tree.files.at(name).includes) {
            if (!endsWith(inc, base)) continue;
            if (const std::string beside = besideIncluder(name, inc); beside == file) { v.push_back(name); break; }
            else if (tree.files.count(beside)) continue;
            std::string tail = inc;
            while (startsWith(tail, "../") || startsWith(tail, "./")) tail.erase(0, tail.find('/') + 1);
            if (file == tail || endsWith(file, "/" + tail)) { v.push_back(name); break; }
        }
    }
    return v;
}

ScannedFile scanText(const std::string& file, std::string_view text) { return Scanner(file, withoutByteOrderMark(text)).go(); }

std::size_t SourceTree::testCount(Framework f) const {
    std::size_t n = 0;
    for (const auto& [_, file] : files)
        n += static_cast<std::size_t>(std::count_if(file.tests.begin(), file.tests.end(), [&](const SourceTest& t) { return t.framework == f; }));
    return n;
}

std::vector<std::string> walkTree(const fs::path& root, const ScanOptions& options, const std::function<bool(const fs::path&)>& wanted, const std::function<void(const fs::path&, const std::string&)>& take) {
    std::vector<std::string> skippedDirs;
    std::set<std::string> drop(options.exclude.begin(), options.exclude.end());
    const std::set<std::string> keep(options.include.begin(), options.include.end());
    std::set<std::string> modules;
    for (auto& m : submodulePaths(root)) modules.insert(m);
    std::set<std::string> partly;  // skipped directories with one inside that is asked for
    const std::set<std::string> ignored = options.guessVendored ? ignoredByGit(root) : std::set<std::string>{};

    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied); it != fs::recursive_directory_iterator(); ++it) {
        stopIfAsked();
        const auto rel = it->path().lexically_relative(root).generic_string();
        const bool inSkipped = partly.count(rel.substr(0, std::min(rel.rfind('/'), rel.size())));
        if (it->is_symlink()) {
            if (it->is_directory()) it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory()) {
            const auto name = it->path().filename().string();
            const bool foreign = inSkipped || (options.guessVendored && (modules.count(rel) || (vendoredName(name) && !ownTestsInFrameworkDir(it->path()))));
            if (name == ".git" || it->path() == options.skip || fs::exists(it->path() / "CMakeCache.txt") || (options.leave && options.leave(it->path()))) it.disable_recursion_pending();
            else if ((foreign || ignored.count(rel)) && !keep.count(rel) && !drop.count(rel) && std::any_of(keep.begin(), keep.end(), [&](const std::string& k) { return startsWith(k, rel + "/"); })) partly.insert(rel);
            else if (ignored.count(rel) && !keep.count(rel) && !drop.count(rel) && !foreign) {
                if (holdsOne(it->path(), wanted)) skippedDirs.push_back(rel);
                it.disable_recursion_pending();
            } else if (drop.count(rel) || (foreign && !keep.count(rel))) {
                skippedDirs.push_back(rel);
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!inSkipped && it->is_regular_file() && wanted(it->path())) take(it->path(), rel);
    }
    std::sort(skippedDirs.begin(), skippedDirs.end());
    return skippedDirs;
}

SourceTree scanTree(const fs::path& root, const ScanOptions& options) {
    SourceTree tree;
    tree.skippedDirs = walkTree(root, options, cxxFile, [&](const fs::path& p, const std::string& rel) {
        const std::string text = readFile(p);
        ScannedFile f = scanText(rel, toUtf8(text));
        if (!f.tests.empty()) f.hash = textHash(text);
        tree.files.emplace(rel, std::move(f));
    });

    for (const auto& [name, f] : tree.files)
        for (const auto& inc : f.includes)
            if (auto& v = tree.includers[inc.substr(inc.rfind('/') + 1)]; v.empty() || v.back() != name) v.push_back(name);

    const IncludeGraph graph(tree.files);
    for (auto& [name, f] : tree.files) {
        if (f.tests.empty()) continue;
        bool own = false;
        auto found = graph.reach(name, own);
        if (found.empty() && !own) {  // a fragment without includes of its own
            std::set<std::string> seen{name};
            std::deque<std::string> todo{name};
            while (!todo.empty() && found.empty()) {
                for (const auto& i : includersOf(tree, todo.front()))
                    if (seen.insert(i).second) { todo.push_back(i); found.merge(graph.reach(i, own)); }
                todo.pop_front();
            }
        }
        f.reachesOwnMacro = own;
        for (auto& t : f.tests) {
            if (t.framework == Framework::BoostTest) continue;  // the macro says it
            // A project that defines its own TEST() and never reaches a framework is not ours to judge.
            if (!t.suite.empty()) t.framework = found.count(Framework::GoogleTest) ? Framework::GoogleTest : Framework::Unknown;
            else if (startsWith(t.macro, "DOCTEST_") || (found.count(Framework::Doctest) && !found.count(Framework::Catch2))) t.framework = Framework::Doctest;
            else if (found.count(Framework::Catch2)) t.framework = Framework::Catch2;
            // A file nobody compiles may lack its include. A quoted name with [tags] is still Catch2.
            else t.framework = !own && t.literalName && startsWith(t.tags, "[") ? Framework::Catch2 : Framework::Unknown;
        }
    }
    return tree;
}

}  // namespace rsnr
