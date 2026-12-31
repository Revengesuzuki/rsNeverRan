// SPDX-License-Identifier: GPL-3.0-or-later
#include "results.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <optional>
#include <vector>

#include "util.h"

namespace rsnr {
namespace {

std::string bare(std::string_view s) {
    std::string o;
    std::copy_if(s.begin(), s.end(), std::back_inserter(o), [](char c) { return !std::isspace(static_cast<unsigned char>(c)); });
    return o;
}

// Without the codes for colours.
std::string plain(std::string_view s) {
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\x1B' || i + 1 >= s.size() || s[i + 1] != '[') { o += s[i]; continue; }
        for (i += 2; i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == ';'); ++i) {}
    }
    return o;
}

// [       OK ] Suite.Name (0 ms)   [  FAILED  ] Suite.Name, where GetParam() = 1 (0 ms)
// A test may have written something before it in the same line. The list at the end has no time.
std::optional<std::string> gtestName(const std::string& line, std::string_view mark) {
    const auto at = line.rfind(mark);
    if (at == line.npos || !endsWith(line, " ms)")) return std::nullopt;
    std::string name = line.substr(at + mark.size(), line.rfind(" (") - at - mark.size());
    return bare(name.substr(0, name.find(", where ")));
}

struct Catch {  // the report of one Catch2 program
    std::vector<std::string> header;
    bool inHeader = false;
    std::map<std::string, std::string> skipped;
    std::set<std::string> partly;

    std::string name() const {
        std::string n;
        for (const auto& h : header) if (!startsWith(h, "  ")) n += bare(h);
        return n;
    }
    bool inSection() const { return std::any_of(header.begin(), header.end(), [](const std::string& h) { return startsWith(h, "  "); }); }
};

}  // namespace

void Results::add(const Results& other) {
    ran.insert(other.ran.begin(), other.ran.end());
    skipped.insert(other.skipped.begin(), other.skipped.end());
    if (all.empty()) all = other.all;
}

bool Results::skips(const std::string& name, std::string& why) const {
    const std::string key = bare(name);
    if (ran.count(key)) return false;
    if (const auto it = skipped.find(key); it != skipped.end()) { why = it->second; return true; }
    for (auto slash = key.rfind('/'); slash != key.npos && slash > 0; slash = key.rfind('/', slash - 1))
        if (const auto it = skipped.find(key.substr(0, slash + 1)); it != skipped.end()) { why = it->second; return true; }
    why = all;
    return !all.empty();
}

Results readOutput(std::string_view output) {
    Results r;
    std::vector<std::string> lines = splitLines(output);
    for (auto& l : lines) l = plain(l);

    std::string reason;  // of the skipped test whose lines we are in
    bool waiting = false, running = false, ended = false, any = false;
    Catch c;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string& l = lines[i];
        // GoogleTest
        if (l.find("[ RUN      ] ") != l.npos) { reason.clear(); waiting = false; any = true; }
        if (startsWith(l, "[==========] Running ") && !startsWith(l, "[==========] Running 0 ")) running = true;
        if (startsWith(l, "[==========] ") && l.find(" ran.") != l.npos) ended = true;
        if (endsWith(l, ": Skipped") && reason.empty()) { waiting = true; continue; }  // file.cpp:7: Skipped
        for (const char* mark : {"[       OK ] ", "[  FAILED  ] "}) if (const auto n = gtestName(l, mark)) { r.ran.insert(*n); any = true; }
        if (const auto n = gtestName(l, "[  SKIPPED ] ")) { r.skipped.emplace(*n, reason); any = true; waiting = false; }
        else if (waiting && !trim(l).empty()) { reason = trim(l); waiting = false; }
        // Boost.Test, if it logs that much
        for (const std::string kind : {"Test case \"", "Test suite \""}) {
            const std::string is = "\" is skipped because ";
            const auto from = l.find(kind), to = l.find(is);
            if (from == l.npos || to == l.npos || to < from + kind.size() || endsWith(l, "because disabled")) continue;
            r.skipped.emplace(bare(l.substr(from + kind.size(), to - from - kind.size())) + (kind[5] == 's' ? "/" : ""), l.substr(to + is.size()));
        }
        // Catch2
        if (l == std::string(79, '-')) {
            if (!c.inHeader) c.header.clear();
            c.inHeader = !c.inHeader;
        } else if (c.inHeader) {
            c.header.push_back(l);
            if (c.header.size() > 100) c.inHeader = false;
        } else if (endsWith(l, ": SKIPPED:") && !c.header.empty()) {
            const bool said = i + 2 < lines.size() && trim(lines[i + 1]) == "explicitly with message:";
            // Only a section is skipped then, and nobody says whether another one ran.
            if (c.inSection()) c.partly.insert(c.name());
            else c.skipped.emplace(c.name(), said ? trim(lines[i + 2]) : "");
        } else if (startsWith(l, "test cases: ")) {
            // A name that looks like something else must not pass for a skipped test.
            std::size_t all = c.partly.size(), told = 0;
            for (const auto& [n, _] : c.skipped) all += !c.partly.count(n);
            if (const auto s = l.find(" skipped"); s != l.npos) told = static_cast<std::size_t>(std::atoi(l.c_str() + l.rfind(' ', s - 1)));
            for (const auto& [n, why] : c.skipped) if (all == told && !c.partly.count(n)) r.skipped.emplace(n, why);
            c = {};
        }
    }
    // GoogleTest calls them all passed then.
    if (running && ended && !any) r.all = reason.empty() ? "its environment skips all tests" : reason;
    return r;
}

std::map<std::string, Results> readTestLog(std::string_view log) {
    std::map<std::string, Results> all;
    std::string name;
    bool inside = false;
    std::size_t from = 0;
    for (std::size_t at = 0; at < log.size();) {
        const std::size_t end = std::min(log.find('\n', at), log.size());
        std::string_view line = log.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (inside) {
            // The program may not have ended its last line.
            if (endsWith(line, "<end of output>")) {
                all[name].add(readOutput(log.substr(from, at + line.size() - 15 - from)));
                inside = false;
                name.clear();
            }
        } else if (const auto t = line.find(" Testing: "); t != line.npos && t > 0 && line.substr(0, t).find_first_not_of("0123456789/") == line.npos) name = line.substr(t + 10);
        else if (line == "Output:" && !name.empty()) { inside = true; from = std::min(end + 1, log.size()); }
        at = end + 1;
    }
    return all;
}

}  // namespace rsnr
