// SPDX-License-Identifier: GPL-3.0-or-later
#include "python.h"

#include <cctype>

#include "util.h"

namespace rsnr {
namespace {

bool nameChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }

// Splits a file into its logical lines, without comments and with "" in place of every string.
class PythonLines {
public:
    explicit PythonLines(std::string_view s) : s_(s) {}

    int indent = 0, line = 0;  // where the line begins
    std::string text;
    std::vector<int> lines;    // the line of each character of the text

    bool next() {
        while (i_ < s_.size()) {
            text.clear();
            lines.clear();
            indent = 0;
            for (; i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\f'); ++i_) indent = s_[i_] == ' ' ? indent + 1 : s_[i_] == '\t' ? (indent / 8 + 1) * 8 : 0;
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
                } else {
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
    void put(char c) {
        text += c;
        lines.push_back(line_);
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
};

}  // namespace

std::vector<PythonName> readPython(std::string_view text) {
    struct Block { int indent, inside; bool function; };
    std::vector<PythonName> names;
    std::vector<Block> blocks;
    PythonLines l(withoutByteOrderMark(text));
    while (l.next()) {
        while (!blocks.empty() && blocks.back().indent >= l.indent) blocks.pop_back();
        const bool hidden = !blocks.empty() && blocks.back().function;
        const int inside = blocks.empty() ? -1 : blocks.back().inside;
        std::size_t at = 0;
        auto word = [&] {
            while (at < l.text.size() && std::isspace(static_cast<unsigned char>(l.text[at]))) ++at;
            const auto from = at;
            while (at < l.text.size() && nameChar(l.text[at])) ++at;
            return l.text.substr(from, at - from);
        };
        std::string first = word();
        if (first == "async") first = word();
        if (hidden || (first != "def" && first != "class")) continue;
        PythonName n;
        n.line = l.line;
        n.isClass = first == "class";
        n.inside = inside;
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
        blocks.push_back({l.indent, names.back().isClass ? static_cast<int>(names.size()) - 1 : inside, !names.back().isClass});
    }
    return names;
}

}  // namespace rsnr
