// SPDX-License-Identifier: GPL-3.0-or-later
#include "python.h"

#include <cctype>
#include <set>
#include <utility>

#include "util.h"

namespace rsnr {
namespace {

bool nameChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }

// Splits a file into its statements, without comments and with "" in place of every string.
class PythonLines {
public:
    explicit PythonLines(std::string_view s) : s_(s) {}

    int indent = 0, line = 0;  // where the statement begins
    std::string text;

    bool next() {
        while (i_ < s_.size()) {
            text.clear();
            if (inBody_) ++indent;  // class A: x = 1
            if (!sameLine_) indent = 0;
            const bool inLine = sameLine_;
            sameLine_ = inBody_ = false;
            if (!inLine) for (; i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\f'); ++i_) indent = s_[i_] == ' ' ? indent + 1 : s_[i_] == '\t' ? (indent / 8 + 1) * 8 : 0;
            line = line_;
            int depth = 0;
            while (i_ < s_.size()) {
                const char c = s_[i_];
                if (c == '#') { while (i_ < s_.size() && !ends()) ++i_; continue; }
                if (ends()) {
                    newLine();
                    if (depth == 0) break;
                    put(' ');
                } else if (c == '\\' && i_ + 1 < s_.size() && (s_[i_ + 1] == '\n' || s_[i_ + 1] == '\r')) {
                    ++i_;
                    newLine();
                    put(' ');
                } else if (c == '"' || c == '\'') {
                    string();
                } else if (c == ';' && depth == 0) {
                    ++i_;
                    sameLine_ = true;
                    break;
                } else {
                    if (c == ':' && depth == 0 && s_.substr(i_, 2) != ":=" && opensBlock()) {
                        put(c);
                        ++i_;
                        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t')) ++i_;
                        if (i_ >= s_.size() || ends() || s_[i_] == '#' || s_[i_] == '\\') continue;
                        sameLine_ = inBody_ = true;
                        break;
                    }
                    if (c == '(' || c == '[' || c == '{') ++depth;
                    if ((c == ')' || c == ']' || c == '}') && depth > 0) --depth;
                    put(c);
                    ++i_;
                }
            }
            if (text.find_first_not_of(" \t\f") != text.npos) return true;
        }
        return false;
    }

private:
    bool ends() const { return s_[i_] == '\n' || s_[i_] == '\r'; }
    void newLine() {
        i_ += s_[i_] == '\r' && i_ + 1 < s_.size() && s_[i_ + 1] == '\n' ? 2 : 1;
        ++line_;
    }
    void put(char c) { text += c; }
    bool opensBlock() const {
        static const std::set<std::string> words{"class", "def", "async", "if", "elif", "else", "for", "while", "try", "except", "finally", "with", "match", "case"};
        const auto from = std::min(text.find_first_not_of(" \t\f"), text.size());
        auto to = from;
        while (to < text.size() && nameChar(text[to])) ++to;
        return words.count(text.substr(from, to - from)) > 0;
    }
    void string() {
        const char q = s_[i_];
        const bool triple = s_.substr(i_, 3) == std::string(3, q);
        // f"{x["a"]}" may use its own quote again since Python 3.12.
        std::size_t b = text.size();
        while (b > 0 && std::isalpha(static_cast<unsigned char>(text[b - 1]))) --b;
        const std::string prefix = text.substr(b);
        const bool format = prefix.size() <= 2 && prefix.find_first_not_of("fFrRtT") == prefix.npos && prefix.find_first_of("fFtT") != prefix.npos && (b == 0 || !nameChar(text[b - 1]));
        put('"');
        i_ += triple ? 3 : 1;
        body(q, triple, format, prefix.find_first_of("rR") != prefix.npos, 0);
        put('"');
    }
    void body(char q, bool triple, bool format, bool raw, int depth) {
        while (i_ < s_.size()) {
            const char c = s_[i_];
            if (c == '\\' && i_ + 1 < s_.size()) {
                ++i_;
                if (ends()) newLine();
                else if (format && s_[i_] == 'N' && !raw && i_ + 1 < s_.size() && s_[i_ + 1] == '{') i_ += 2;  // \N{DASH}
                else if (!format || s_[i_] != '{') ++i_;  // in f"\{x}" the brace begins a field all the same
            } else if (ends()) {
                if (!triple) return;  // not closed
                newLine();
            } else if (c == q && (!triple || s_.substr(i_, 3) == std::string(3, q))) {
                i_ += triple ? 3 : 1;
                return;
            } else if (format && c == '{' && i_ + 1 < s_.size() && s_[i_ + 1] == '{') i_ += 2;
            else if (format && c == '{' && depth < 20) { ++i_; field(q, triple, depth + 1); }
            else ++i_;
        }
    }
    // The expression in f"{...}". Before Python 3.12 its quote ends the string, and there is none of them in here.
    void field(char q, bool triple, int depth) {
        int open = 0;
        bool spec = false;
        while (i_ < s_.size()) {
            const char c = s_[i_];
            if (ends()) { if (!triple && open == 0 && spec) return; newLine(); continue; }
            if (c == '}' && open == 0) { ++i_; return; }
            if (spec) {
                if (c == '{' && depth < 20) { ++i_; field(q, triple, depth + 1); continue; }
                if (c == q && (!triple || s_.substr(i_, 3) == std::string(3, q))) return;
                ++i_;
                continue;
            }
            if (c == '#') { while (i_ < s_.size() && !ends()) ++i_; continue; }
            if (c == '"' || c == '\'') {
                const bool three = s_.substr(i_, 3) == std::string(3, c);
                std::size_t b = i_;
                while (b > 0 && std::isalpha(static_cast<unsigned char>(s_[b - 1]))) --b;
                const auto prefix = s_.substr(b, i_ - b);
                i_ += three ? 3 : 1;
                body(c, three, prefix.size() <= 2 && prefix.find_first_of("fFtT") != prefix.npos, prefix.find_first_of("rR") != prefix.npos, depth);
                continue;
            }
            if (c == '(' || c == '[' || c == '{') ++open;
            if (c == ')' || c == ']' || c == '}') --open;
            if (c == ':' && open == 0) spec = true;
            ++i_;
        }
    }

    std::string_view s_;
    std::size_t i_ = 0;
    int line_ = 1;
    bool sameLine_ = false, inBody_ = false;  // the next statement is in the line of this one, and in its body
};

// The parts of a list between its commas, without those in brackets.
std::vector<std::string> listed(std::string_view s) {
    std::vector<std::string> v;
    int depth = 0;
    std::string part;
    for (const char c : s) {
        if (c == '(' || c == '[' || c == '{') ++depth;
        if (c == ')' || c == ']' || c == '}') --depth;
        if (c == ',' && depth == 0) { v.push_back(trim(part)); part.clear(); }
        else part += c;
    }
    if (!trim(part).empty()) v.push_back(trim(part));
    return v;
}

// "a as b" -> a and b
std::pair<std::string, std::string> renamed(const std::string& s) {
    const auto end = s.find_first_of(" \t\f");
    const std::string name = s.substr(0, end), rest = end == s.npos ? "" : trim(std::string_view(s).substr(end));
    return {name, startsWith(rest, "as") ? trim(std::string_view(rest).substr(2)) : name};
}

}  // namespace

PythonFile readPython(std::string_view text) {
    struct Block { int indent, inside; bool function; int body; };
    PythonFile f;
    auto& names = f.names;
    std::vector<Block> blocks;
    std::vector<std::string> marks;  // of the def or class that comes next
    PythonLines l(withoutByteOrderMark(text));
    while (l.next()) {
        while (!blocks.empty() && blocks.back().indent >= l.indent) blocks.pop_back();
        if (!blocks.empty() && blocks.back().body < 0) blocks.back().body = l.indent;
        const bool hidden = !blocks.empty() && blocks.back().function;
        const int inside = blocks.empty() ? -1 : blocks.back().inside;
        std::size_t at = 0;
        auto space = [&] { while (at < l.text.size() && std::isspace(static_cast<unsigned char>(l.text[at]))) ++at; };
        auto word = [&] {
            space();
            const auto from = at;
            while (at < l.text.size() && nameChar(l.text[at])) ++at;
            return l.text.substr(from, at - from);
        };
        if (hidden) continue;
        std::string first = word();
        if (first.empty() && at < l.text.size() && l.text[at] == '@') {
            marks.push_back(trim(std::string_view(l.text).substr(at + 1)));
            continue;
        }
        const std::vector<std::string> above = std::exchange(marks, {});
        const bool async = first == "async";
        if (async) first = word();
        const bool nested = l.indent > (blocks.empty() ? 0 : blocks.back().body);
        if (first != "def" && first != "class") {
            if (async) continue;
            space();
            const std::string rest = trim(std::string_view(l.text).substr(at));
            const auto scope = [&](const std::string& name) {  // the last one with this name so far
                for (std::size_t i = names.size(); i-- > 0;) if (names[i].inside == inside && names[i].name == name) return static_cast<int>(i);
                return -1;
            };
            if (first == "from") {
                std::size_t e = std::min(rest.find_first_not_of('.'), rest.size());
                const bool noSpace = e > 0 && startsWith(std::string_view(rest).substr(e), "import") && !nameChar(rest.size() > e + 6 ? rest[e + 6] : ' ');  // from .import a
                while (!noSpace && e < rest.size() && (rest[e] == '.' || rest[e] == ' ' || nameChar(rest[e])) && !(rest[e] == ' ' && startsWith(std::string_view(rest).substr(e + 1), "import"))) ++e;
                const std::string module = trim(rest.substr(0, e));
                std::string what = trim(std::string_view(rest).substr(e));
                if (!startsWith(what, "import")) continue;
                what = trim(std::string_view(what).substr(6));
                if (startsWith(what, "(")) what = trim(std::string_view(what).substr(1, what.rfind(')') == 0 || what.rfind(')') == what.npos ? what.npos : what.rfind(')') - 1));
                for (const auto& x : listed(what)) if (auto [name, as] = renamed(x); !name.empty()) f.imports.push_back({module, name, as, l.line, nested});
            } else if (first == "import") {
                for (const auto& x : listed(rest)) if (auto [name, as] = renamed(x); !name.empty()) f.imports.push_back({name, "", as, l.line, nested});
            } else if (first == "del") {
                for (const auto& x : listed(rest)) if (const int n = scope(x); n >= 0 && !nested) names[static_cast<std::size_t>(n)].deleted = l.line;
            } else if (first == "pytestmark") {
                if (const auto eq = l.text.find('='); eq != l.text.npos) {
                    const std::string value = trim(std::string_view(l.text).substr(eq + 1));
                    auto& to = inside < 0 ? f.marks : names[static_cast<std::size_t>(inside)].marks;
                    for (const auto& m : listed(startsWith(value, "[") || startsWith(value, "(") ? std::string_view(value).substr(1, value.size() - 2) : std::string_view(value))) to.push_back(m);
                }
            } else if (l.text.find("__test__") != l.text.npos && !nested) {  // A.__test__ = B.__test__ = False
                std::vector<std::string> sides{""};
                for (const char c : l.text) if (c == '=') sides.emplace_back(); else sides.back() += c;
                const std::string value = trim(sides.back());
                sides.pop_back();
                if (value != "False" && value != "True") continue;
                for (const auto& side : sides) {
                    const std::string to = trim(std::string_view(side).substr(0, side.find(':')));
                    const int owner = to == "__test__" ? inside : endsWith(to, ".__test__") ? scope(to.substr(0, to.size() - 9)) : -2;
                    if (owner >= 0) {
                        names[static_cast<std::size_t>(owner)].off = value == "False";
                        names[static_cast<std::size_t>(owner)].on = value == "True";
                    } else if (to == "__test__") f.off = value == "False";
                }
            }
            continue;
        }
        PythonName n;
        n.line = l.line;
        n.isClass = first == "class";
        n.inside = inside;
        n.nested = nested;
        n.marks = above;
        n.name = word();
        if (n.name.empty()) continue;
        if (n.isClass) {
            // class A[T: int](Base):
            int depth = 0;
            for (; at < l.text.size() && (depth > 0 || (l.text[at] != '(' && l.text[at] != ':')); ++at) depth += l.text[at] == '[' ? 1 : l.text[at] == ']' ? -1 : 0;
            if (at < l.text.size() && l.text[at] == '(') {
                const auto from = ++at;
                for (depth = 1; at < l.text.size() && depth > 0; ++at) depth += std::string_view("([{").find(l.text[at]) != std::string_view::npos ? 1 : std::string_view(")]}").find(l.text[at]) != std::string_view::npos ? -1 : 0;
                n.bases = trim(l.text.substr(from, at - from - (depth == 0)));
            }
        }
        names.push_back(std::move(n));
        blocks.push_back({l.indent, names.back().isClass ? static_cast<int>(names.size()) - 1 : inside, !names.back().isClass, -1});
    }
    return f;
}

}  // namespace rsnr
