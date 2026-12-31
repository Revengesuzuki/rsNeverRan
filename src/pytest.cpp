// SPDX-License-Identifier: GPL-3.0-or-later
// Reads what pytest reads and writes: its settings and its result file. python_tests.cpp puts them together.
#include "pytest.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <stdexcept>
#include <utility>

namespace rsnr {
namespace {

std::string plainXml(std::string_view s) {
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto length = s[i] == '&' ? s.substr(i, 11).find(';') : s.npos;
        if (length == s.npos) { o += s[i]; continue; }
        const std::string_view e = s.substr(i + 1, length - 1);
        unsigned long code = 0;
        if (e == "lt") o += '<';
        else if (e == "gt") o += '>';
        else if (e == "amp") o += '&';
        else if (e == "quot") o += '"';
        else if (e == "apos") o += '\'';
        else if (e.size() > 1 && e[0] == '#') {
            const bool hex = e[1] == 'x';
            const std::string digits(e.substr(hex ? 2 : 1));
            if (!digits.empty() && digits.find_first_not_of(hex ? "0123456789abcdefABCDEF" : "0123456789") == digits.npos) code = std::stoul(digits, nullptr, hex ? 16 : 10);
            if (code == 0 || code > 0x10FFFF) o += '?';
            else if (code < 0x80) o += static_cast<char>(code);
            else {
                const int more = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
                o += static_cast<char>((more == 1 ? 0xC0 : more == 2 ? 0xE0 : 0xF0) | (code >> (6 * more)));
                for (int k = more - 1; k >= 0; --k) o += static_cast<char>(0x80 | ((code >> (6 * k)) & 0x3F));
            }
        } else { o += s[i]; continue; }
        i += length;
    }
    return o;
}

struct Tag {
    std::string name;
    std::map<std::string, std::string> attributes;
    bool closes = false, empty = false;
};

// Goes through the tags of an XML file and keeps the text between them.
class Xml {
public:
    explicit Xml(std::string_view s) : s_(s) {}
    std::string text;  // before the tag

    bool next(Tag& t) {
        text.clear();
        while (true) {
            const auto open = s_.find('<', i_);
            text += plainXml(s_.substr(i_, std::min(open, s_.size()) - i_));
            if (open == s_.npos) { i_ = s_.size(); return false; }
            i_ = open;
            if (at("<!--")) skipTo("-->");
            else if (at("<![CDATA[")) {
                const auto from = i_ + 9;
                skipTo("]]>");
                text += s_.substr(from, i_ - 3 - from);
            } else if (at("<?")) skipTo("?>");
            else if (at("<!")) throw std::runtime_error("has a document type, which pytest does not write");
            else break;
        }
        t = {};
        ++i_;
        if (at("/")) { t.closes = true; ++i_; }
        t.name = word();
        if (t.name.empty()) broken();
        while (true) {
            space();
            if (at(">")) { ++i_; return true; }
            if (at("/>") && !t.closes) { i_ += 2; t.empty = true; return true; }
            const std::string key = word();
            space();
            if (key.empty() || !at("=")) broken();
            ++i_;
            space();
            if (i_ >= s_.size() || (s_[i_] != '"' && s_[i_] != '\'')) broken();
            const auto end = s_.find(s_[i_], i_ + 1);
            if (end == s_.npos) broken();
            t.attributes[key] = plainXml(s_.substr(i_ + 1, end - i_ - 1));
            i_ = end + 1;
        }
    }

private:
    [[noreturn]] static void broken() { throw std::runtime_error("is broken or not complete"); }
    bool at(std::string_view w) const { return s_.substr(i_, w.size()) == w; }
    void space() { while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_; }
    void skipTo(std::string_view w) {
        const auto end = s_.find(w, i_ + 2);
        if (end == s_.npos) broken();
        i_ = end + w.size();
    }
    std::string word() {
        const auto from = i_;
        while (i_ < s_.size() && !std::isspace(static_cast<unsigned char>(s_[i_])) && std::string_view("=/><\"'").find(s_[i_]) == std::string_view::npos) ++i_;
        return std::string(s_.substr(from, i_ - from));
    }

    std::string_view s_;
    std::size_t i_ = 0;
};

// Splits like a shell, as pytest does with its settings.
std::vector<std::string> shellWords(std::string_view s) {
    std::vector<std::string> v;
    std::string w;
    bool inside = false;
    char quote = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (quote) {
            if (c == quote) quote = 0;
            else if (c == '\\' && quote == '"' && i + 1 < s.size() && (s[i + 1] == '"' || s[i + 1] == '\\')) w += s[++i];
            else w += c;
        } else if (c == '"' || c == '\'') { quote = c; inside = true; }
        else if (std::isspace(static_cast<unsigned char>(c))) {
            if (inside) v.push_back(std::exchange(w, {}));
            inside = false;
        } else {
            if (c == '\\' && i + 1 < s.size()) ++i;
            w += s[i];
            inside = true;
        }
    }
    if (inside) v.push_back(w);
    return v;
}

void set(PytestSettings& s, const std::string& key, const std::vector<std::string>& words) {
    if (key == "python_files") s.files = words;
    else if (key == "python_classes") s.classes = words;
    else if (key == "python_functions") s.functions = words;
    else if (key == "testpaths") s.testpaths = words;
    else if (key == "norecursedirs") s.norecurse = words;
    else if (key == "addopts") s.options = words;
}

bool readIni(std::string_view text, const std::string& section, PytestSettings& s) {
    bool found = false, here = false;
    std::string key, value;
    auto done = [&] {
        if (!key.empty()) set(s, key, shellWords(value));
        key.clear();
    };
    for (const auto& l : splitLines(withoutByteOrderMark(text))) {
        const std::string t = trim(l);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        if (std::isspace(static_cast<unsigned char>(l[0]))) { value += "\n" + t; continue; }
        done();
        if (t[0] == '[') {
            here = t.substr(0, t.find(']') + 1) == "[" + section + "]";
            found |= here;
            continue;
        }
        const auto eq = t.find_first_of("=:");
        if (!here || eq == t.npos) continue;
        key = trim(std::string_view(t).substr(0, eq));
        value = t.substr(eq + 1);
    }
    done();
    return found;
}

// Only what the settings above need of TOML: tables, and keys with strings or lists of strings.
bool readToml(std::string_view s, const std::vector<std::string>& prefixes, PytestSettings& out) {
    s = withoutByteOrderMark(s);
    std::size_t i = 0;
    bool found = false;
    std::string table;
    auto space = [&](bool lines) {
        while (i < s.size()) {
            if (s[i] == '#') while (i < s.size() && s[i] != '\n') ++i;
            else if (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || (lines && s[i] == '\n')) ++i;
            else break;
        }
    };
    auto string = [&] {
        const char q = s[i];
        const bool triple = s.substr(i, 3) == std::string(3, q);
        const std::string end(triple ? 3 : 1, q);
        std::string v;
        i += end.size();
        if (triple && s.substr(i, 1) == "\n") ++i;
        while (i < s.size() && s.substr(i, end.size()) != end && (triple || s[i] != '\n')) {
            if (q == '"' && s[i] == '\\' && i + 1 < s.size()) {
                const char e = s[++i];
                if (e == '\n') { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; continue; }
                v += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                ++i;
            } else v += s[i++];
        }
        i = std::min(i + end.size(), s.size());
        return v;
    };
    auto keys = [&](char end) {  // a . "b" -> a.b
        std::string k;
        while (i < s.size() && s[i] != end && s[i] != '\n') {
            if (s[i] == '"' || s[i] == '\'') k += string();
            else { if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r') k += s[i]; ++i; }
        }
        return k;
    };
    auto known = [&](const std::string& whole) -> std::string {
        for (const auto& p : prefixes) {
            if ((whole == p && p != "tool.pytest") || startsWith(whole, p + ".")) found = true;  // an empty [tool.pytest] is none
            if (startsWith(whole, p + ".")) return whole.substr(p.size() + 1);
        }
        return "";
    };
    while (space(true), i < s.size()) {
        if (s[i] == '[') {
            while (i < s.size() && s[i] == '[') ++i;
            table = keys(']');
            known(table);
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        const std::string key = known((table.empty() ? "" : table + ".") + keys('='));
        if (i >= s.size() || s[i] != '=') continue;
        ++i;
        space(false);
        std::vector<std::string> words;
        if (i < s.size() && (s[i] == '"' || s[i] == '\'')) words = shellWords(string());
        else if (i < s.size() && (s[i] == '[' || s[i] == '{')) {
            int depth = 0;
            do {
                if (s[i] == '"' || s[i] == '\'') { words.push_back(string()); }
                else { depth += s[i] == '[' || s[i] == '{' ? 1 : s[i] == ']' || s[i] == '}' ? -1 : 0; ++i; }
                space(true);
            } while (i < s.size() && depth > 0);
        } else while (i < s.size() && s[i] != '\n') ++i;
        if (!key.empty()) set(out, key, words);
    }
    return found;
}

}  // namespace

std::vector<PytestResult> readPytestResults(std::string_view xml) {
    std::vector<PytestResult> v;
    std::vector<std::string> open;
    Xml x(withoutByteOrderMark(xml));
    Tag t;
    bool any = false, inside = false;
    auto textOfFile = [](const std::string& s) {  // ('/a/test_a.py', 3, 'Skipped: no numpy')
        const auto from = s.find("Skipped: ");
        if (from == s.npos) return trim(s);
        const auto end = s.rfind(')');
        const auto quote = end == s.npos || end == 0 ? s.size() : end - 1;
        return quote <= from ? trim(s) : s.substr(from + 9, quote - from - 9);
    };
    while (x.next(t)) {
        if (t.closes) {
            if (open.empty() || open.back() != t.name) throw std::runtime_error("is broken or not complete");
            if (inside && v.back().why.empty() && t.name == "skipped") v.back().why = textOfFile(x.text);
            open.pop_back();
            if (t.name == "testcase") inside = false;
            continue;
        }
        if (open.empty() && any) throw std::runtime_error("is broken or not complete");
        if (open.empty() && t.name != "testsuites" && t.name != "testsuite") throw std::runtime_error("is not a result file of pytest --junitxml");
        any = true;
        if (t.name == "testcase") {
            v.push_back({t.attributes["classname"], t.attributes["name"], "", false, false});
            inside = !t.empty;
        } else if (inside && open.back() == "testcase") {
            auto& r = v.back();
            const std::string message = t.attributes["message"];
            if (t.name == "skipped") {
                const bool expected = t.attributes["type"] == "pytest.xfail";
                if (expected && !startsWith(message, "[NOTRUN]")) r.skipped = false;
                else {
                    r.skipped = true;
                    r.why = message == "collection skipped" ? "" : message;
                }
            } else if (t.name == "error" && message == "collection failure") r.broken = true;
        }
        if (!t.empty) open.push_back(t.name);
        if (open.size() > 100) throw std::runtime_error("is not a result file of pytest --junitxml");
    }
    if (!any || !open.empty()) throw std::runtime_error("is broken or not complete");
    return v;
}

bool readPytestSettings(const std::string& name, std::string_view text, PytestSettings& s) {
    if (name == "pytest.toml" || name == ".pytest.toml") { readToml(text, {"pytest"}, s); return true; }
    if (name == "pyproject.toml") return readToml(text, {"tool.pytest.ini_options", "tool.pytest"}, s);
    if (name == "setup.cfg") return readIni(text, "tool:pytest", s);
    return readIni(text, "pytest", s) || name == "pytest.ini" || name == ".pytest.ini";
}

bool fileNameMatch(std::string_view pat, std::string_view s) {
    // How long the first part of the pattern is, and whether it takes this character.
    auto one = [&](std::size_t p, char c, bool& yes) -> std::size_t {
        if (pat[p] == '[') {
            std::size_t k = p + 1;
            const bool no = k < pat.size() && pat[k] == '!';
            k += no;
            const std::size_t first = k;
            bool in = false;
            while (k < pat.size() && (pat[k] != ']' || k == first)) {
                if (k + 2 < pat.size() && pat[k + 1] == '-' && pat[k + 2] != ']') {
                    in |= pat[k] <= c && c <= pat[k + 2];
                    k += 3;
                } else in |= pat[k++] == c;
            }
            if (k < pat.size()) { yes = in != no; return k + 1 - p; }
        }
        yes = pat[p] == '?' || pat[p] == c;
        return 1;
    };
    std::size_t p = 0, i = 0, star = pat.npos, mark = 0;
    while (i < s.size()) {
        bool yes = false;
        std::size_t n = 0;
        if (p < pat.size() && pat[p] == '*') { star = p++; mark = i; continue; }
        if (p < pat.size()) n = one(p, s[i], yes);
        if (yes) { p += n; ++i; }
        else if (star != pat.npos) { p = star + 1; i = ++mark; }
        else return false;
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

}  // namespace rsnr
