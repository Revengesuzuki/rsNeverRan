// SPDX-License-Identifier: GPL-3.0-or-later
#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rsnr {
namespace {

class Parser {
public:
    explicit Parser(std::string_view t) : t_(t) {}

    Json document() {
        Json v = value(0);
        space();
        if (i_ != t_.size()) fail("text after the end");
        return v;
    }

private:
    [[noreturn]] void fail(const std::string& what) const {
        throw std::runtime_error("bad JSON at byte " + std::to_string(i_) + ": " + what);
    }
    void space() {
        while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\t' || t_[i_] == '\n' || t_[i_] == '\r')) ++i_;
    }
    char peek() const { return i_ < t_.size() ? t_[i_] : '\0'; }
    void expect(char c) {
        if (peek() != c) fail(std::string("expected '") + c + "'");
        ++i_;
    }
    bool word(std::string_view w) {
        if (t_.substr(i_, w.size()) != w) return false;
        i_ += w.size();
        return true;
    }

    Json value(int depth) {
        if (depth > 200) fail("nested too deeply");
        space();
        switch (peek()) {
            case '{': return object(depth);
            case '[': return array(depth);
            case '"': return Json(text());
            case 't': if (word("true")) return Json(true); break;
            case 'f': if (word("false")) return Json(false); break;
            case 'n': if (word("null")) return Json(); break;
            default: break;
        }
        return number();
    }
    Json number() {
        std::size_t start = i_;
        while (i_ < t_.size() && std::string_view("+-0123456789.eE").find(t_[i_]) != std::string_view::npos) ++i_;
        if (start == i_) fail("unexpected character");
        std::string s(t_.substr(start, i_ - start));
        char* end = nullptr;
        double d = std::strtod(s.c_str(), &end);
        if (end != s.c_str() + s.size()) fail("bad number");
        return Json(d);
    }
    unsigned hex4() {
        if (i_ + 4 > t_.size()) fail("short \\u escape");
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = t_[i_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else fail("bad \\u escape");
        }
        return v;
    }
    static void utf8(std::string& out, unsigned cp) {
        auto put = [&](unsigned b) { out += static_cast<char>(b); };
        if (cp < 0x80) put(cp);
        else if (cp < 0x800) { put(0xC0 | cp >> 6); put(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { put(0xE0 | cp >> 12); put(0x80 | (cp >> 6 & 0x3F)); put(0x80 | (cp & 0x3F)); }
        else { put(0xF0 | cp >> 18); put(0x80 | (cp >> 12 & 0x3F)); put(0x80 | (cp >> 6 & 0x3F)); put(0x80 | (cp & 0x3F)); }
    }
    std::string text() {
        expect('"');
        std::string out;
        while (true) {
            if (i_ >= t_.size()) fail("unterminated string");
            char c = t_[i_++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            if (i_ >= t_.size()) fail("unterminated string");
            char e = t_[i_++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    unsigned cp = hex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && word("\\u")) {
                        unsigned lo = hex4();
                        cp = lo >= 0xDC00 && lo < 0xE000 ? 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00) : 0xFFFD;
                    } else if (cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD;
                    utf8(out, cp);
                    break;
                }
                case '"': case '\\': case '/': out += e; break;
                default: fail("unknown escape");
            }
        }
    }
    Json array(int depth) {
        expect('[');
        Json a = Json::array();
        space();
        if (peek() == ']') { ++i_; return a; }
        while (true) {
            a.push(value(depth + 1));
            space();
            if (peek() == ',') { ++i_; continue; }
            expect(']');
            return a;
        }
    }
    Json object(int depth) {
        expect('{');
        Json o = Json::object();
        space();
        if (peek() == '}') { ++i_; return o; }
        while (true) {
            space();
            std::string key = text();
            space();
            expect(':');
            o.set(key, value(depth + 1));
            space();
            if (peek() == ',') { ++i_; continue; }
            expect('}');
            return o;
        }
    }

    std::string_view t_;
    std::size_t i_ = 0;
};

void quote(std::string& out, const std::string& s) {
    out += '"';
    for (char ch : s) {
        auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') { out += '\\'; out += ch; }
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += ch;
    }
    out += '"';
}

}  // namespace

Json Json::parse(std::string_view text) { return Parser(text).document(); }

int Json::integer(int fallback) const {
    if (kind_ == Kind::Number && std::fabs(num_) < 2e9) return static_cast<int>(num_);
    if (kind_ == Kind::String && !str_.empty()) {  // gtest writes some numbers as strings
        char* end = nullptr;
        long v = std::strtol(str_.c_str(), &end, 10);
        if (*end == '\0') return static_cast<int>(v);
    }
    return fallback;
}

const Json& Json::operator[](const std::string& key) const {
    static const Json null;
    auto it = obj_.find(key);
    return it == obj_.end() ? null : it->second;
}

Json& Json::set(const std::string& key, Json value) {
    return obj_[key] = std::move(value);
}

std::string Json::dump(int indent) const {
    std::string out;
    write(out, indent);
    return out;
}

void Json::write(std::string& out, int indent) const {
    const std::string pad(static_cast<std::size_t>(indent) + 1, ' ');
    switch (kind_) {
        case Kind::Null: out += "null"; break;
        case Kind::Bool: out += bool_ ? "true" : "false"; break;
        case Kind::Number: {
            char b[32];
            std::snprintf(b, sizeof b, "%.15g", num_);
            out += b;
            break;
        }
        case Kind::String: quote(out, str_); break;
        case Kind::Array:
            out += '[';
            for (std::size_t i = 0; i < arr_.size(); ++i) {
                out += i ? ",\n" : "\n";
                out += pad;
                arr_[i].write(out, indent + 1);
            }
            out += ']';
            break;
        case Kind::Object: {
            out += '{';
            bool first = true;
            for (const auto& [k, v] : obj_) {
                if (!first) out += ", ";
                first = false;
                quote(out, k);
                out += ": ";
                v.write(out, indent + 1);
            }
            out += '}';
            break;
        }
    }
}

}  // namespace rsnr
