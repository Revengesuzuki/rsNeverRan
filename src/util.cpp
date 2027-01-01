// SPDX-License-Identifier: GPL-3.0-or-later
#include "util.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

namespace rsnr {

ScratchDir::ScratchDir(const std::string& prefix, const fs::path& in) {
    std::random_device seed;
    std::error_code ec;
    for (int i = 0; i < 100; ++i) {
        const fs::path p = in / (prefix + "-" + std::to_string(seed()) + std::to_string(seed() % 1000));
        if (!fs::create_directory(p, ec)) continue;  // false if it exists already
        fs::permissions(p, fs::perms::owner_all, ec);
        path_ = fs::canonical(p);
        return;
    }
    throw CannotCheck("cannot create a temporary directory");
}
ScratchDir::~ScratchDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw CannotCheck("cannot read " + p.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return std::move(ss).str();
}

void writeFile(const fs::path& p, const std::string& text) {
    std::error_code ec;
    if (fs::is_symlink(p, ec) && !fs::exists(p, ec)) throw CannotCheck("cannot write " + p.string() + ", a link to a file that does not exist");
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    if (!out) throw CannotCheck("cannot write " + p.string());
    out << text;
    out.close();
    if (out) return;
    if (fs::is_regular_file(p, ec)) fs::resize_file(p, 0, ec);  // half of it would pass for a file of somebody else
    throw CannotCheck("cannot write all of " + p.string());
}

std::vector<std::string> splitLines(std::string_view text) {
    std::vector<std::string> v;
    while (!text.empty()) {
        auto n = text.find('\n');
        auto line = text.substr(0, n);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        v.emplace_back(line);
        if (n == std::string_view::npos) break;
        text.remove_prefix(n + 1);
    }
    return v;
}

std::string toUtf8(std::string text) {
    const bool big = startsWith(text, "\xFE\xFF");
    if (!big && !startsWith(text, "\xFF\xFE")) return text;
    std::string out;
    const auto unit = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(text[i + big])) | static_cast<unsigned>(static_cast<unsigned char>(text[i + !big])) << 8; };
    const auto put = [&](unsigned byte) { out += static_cast<char>(static_cast<unsigned char>(byte)); };
    for (std::size_t i = 2; i + 1 < text.size(); i += 2) {
        unsigned c = unit(i);
        if (c >= 0xD800 && c < 0xE000) {
            const unsigned low = c < 0xDC00 && i + 3 < text.size() ? unit(i + 2) : 0;
            if (low >= 0xDC00 && low < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00); i += 2; }
            else c = 0xFFFD;
        }
        if (c < 0x80) put(c);
        else if (c < 0x800) { put(0xC0 | c >> 6); put(0x80 | (c & 63)); }
        else if (c < 0x10000) { put(0xE0 | c >> 12); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63)); }
        else { put(0xF0 | c >> 18); put(0x80 | (c >> 12 & 63)); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63)); }
    }
    return out;
}

std::string_view withoutByteOrderMark(std::string_view text) { return text.substr(startsWith(text, "\xEF\xBB\xBF") ? 3 : 0); }

std::string trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

std::string printable(std::string_view s) {
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c == '\n' || c == '\r' || c == '\t') o += ' ';
        else if (c < 0x20 || c == 0x7F) o += '?';
        else if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) < 0xA0) { o += '?'; ++i; }
        else if (c == '[' && endsWith(o, "##")) o += " [";
        else o += s[i];
    }
    // GitHub also skips spaces that are not ASCII before a command. Every letter outside ASCII counts as one here.
    const auto first = std::find_if(o.begin(), o.end(), [](char c) { return c != ' ' && static_cast<unsigned char>(c) < 0x80; });
    return (startsWith(std::string_view(o).substr(static_cast<std::size_t>(first - o.begin())), "::") ? "\\" : "") + o;
}

bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool endsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }

std::string textHash(std::string_view text) {
    std::uint64_t h = 1469598103934665603ull;
    for (char c : text) {
        if (c == '\r') continue;
        h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    return b;
}

std::string slashes(std::string p) {
#ifdef _WIN32
    std::replace(p.begin(), p.end(), '\\', '/');
#endif
    return p;
}

std::string foldCase(std::string p) {
#ifdef _WIN32
    for (char& c : p) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
#endif
    return p;
}

std::string relativeInside(const fs::path& p, const fs::path& root) {
    std::error_code ec;
    fs::path full = fs::weakly_canonical(p, ec);
    if (ec) full = p.lexically_normal();
#ifdef _WIN32
    // C:\Src and c:\src are the same place, but lexically_relative does not know that.
    const std::string whole = full.generic_string(), base = root.generic_string() + "/";
    return startsWith(foldCase(whole), foldCase(base)) ? whole.substr(base.size()) : "";
#else
    std::string rel = full.lexically_relative(root).generic_string();
    if (rel.empty() || rel == "." || rel == ".." || startsWith(rel, "../")) return "";
    return rel;
#endif
}

}  // namespace rsnr
