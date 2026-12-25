// SPDX-License-Identifier: GPL-3.0-or-later
#include "report.h"

#include <algorithm>
#include <array>
#include <sstream>

#include "buildfiles.h"
#include "version.h"

namespace rsnr {
namespace {

struct CauseText { Cause cause; const char* id; const char* title; };
constexpr std::array<CauseText, 10> kCauses{{
    {Cause::NoBuildFile, "no-build-file", "File is named in no build file"},
    {Cause::CommentedOut, "commented-out", "File is commented out in the build files"},
    {Cause::NotBuilt, "target-not-built", "Target exists but was never built"},
    {Cause::NotInCTest, "not-in-ctest", "Built, but CTest does not start it"},
    {Cause::NotLinked, "not-linked", "Compiled, but missing from the test binary"},
    {Cause::ConditionFalse, "condition-false", "CMake names the file, but not in a recorded configuration"},
    {Cause::OtherBuildSystem, "other-build-system", "Named only in files rsNeverRan does not interpret"},
    {Cause::CompiledOut, "compiled-out", "Removed by #if in every recorded build"},
    {Cause::Off, "switched-off", "Switched off in the source or in CTest"},
    {Cause::Unclear, "unclear", "Could not be checked"},
}};
const CauseText& text(Cause c) {
    return *std::find_if(kCauses.begin(), kCauses.end(), [&](const CauseText& t) { return t.cause == c; });
}

std::string plural(std::size_t n, const std::string& w) { return std::to_string(n) + " " + w + (n == 1 ? "" : "s"); }

bool wildcard(std::string_view p, std::string_view s) {
    if (p.empty()) return s.empty();
    if (p[0] == '*') return wildcard(p.substr(1), s) || (!s.empty() && wildcard(p, s.substr(1)));
    return !s.empty() && p[0] == s[0] && wildcard(p.substr(1), s.substr(1));
}

// Lines look like:  tests/slow_test.cc  # needs a GPU
//              or:  tests/net_test.cc Net.Proxy*  # flaky on shared runners
struct Allow {
    std::string file, name;
    int line = 0;
    bool used = false;
};
std::vector<Allow> readAllowFile(const fs::path& p) {
    std::vector<Allow> v;
    int n = 0;
    for (const auto& l : splitLines(readFile(p))) {
        ++n;
        const std::string t = trim(l);
        if (t.empty() || t[0] == '#') continue;
        const auto h = t.find(" #");
        if (h == t.npos || trim(std::string_view(t).substr(h + 2)).empty()) throw CannotCheck(p.string() + ":" + std::to_string(n) + " has no reason; write one after #");
        const std::string rule = trim(std::string_view(t).substr(0, h));
        const auto sp = rule.find(' ');
        v.push_back({rule.substr(0, sp), sp == rule.npos ? "*" : trim(std::string_view(rule).substr(sp)), n, false});
    }
    return v;
}

struct Group {  // same file, cause and reason
    std::string file, why;
    Cause cause;
    std::vector<const Entry*> tests;
};
std::vector<Group> groups(const Report& r) {
    std::vector<Group> g;
    for (const auto& c : kCauses)
        for (const auto& e : r.entries) {
            if (e.cause != c.cause) continue;
            auto it = std::find_if(g.begin(), g.end(), [&](const Group& x) { return x.cause == e.cause && x.file == e.test.file && x.why == e.why; });
            if (it == g.end()) it = g.insert(g.end(), {e.test.file, e.why, e.cause, {}});
            it->tests.push_back(&e);
        }
    return g;
}

std::string verdict(const Report& r) {
    const auto n = r.findings(), u = r.count(Cause::Unclear);
    if (n) return plural(n, "test") + " not in any recorded build" + (u ? "; " + plural(u, "more test") + " could not be checked" : "");
    if (u) return "No finding, but " + plural(u, "test") + " could not be checked";
    return "Every test that should be in a build is in one";
}

std::string escapeAnnotation(std::string s) {
    std::string o;
    for (char c : s) {
        if (c == '%') o += "%25";
        else if (c == '\n') o += "%0A";
        else if (c == '\r') o += "%0D";
        else o += c;
    }
    return o;
}
std::string escapeProperty(const std::string& s) {
    std::string o;
    for (char c : escapeAnnotation(s)) {
        if (c == ':') o += "%3A";
        else if (c == ',') o += "%2C";
        else o += c;
    }
    return o;
}
std::string mdEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '|' || c == '`' || c == '<' || c == '*' || c == '_' || c == '[') o += '\\';
        o += c == '\n' ? ' ' : c;
    }
    return o;
}

}  // namespace

bool isFinding(Cause c, bool strict) {
    if (c <= Cause::NotLinked) return true;
    return strict && c <= Cause::CompiledOut;
}

std::size_t Report::count(Cause c) const {
    return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.cause == c; }));
}
std::size_t Report::findings() const {
    return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), [&](const Entry& e) { return isFinding(e.cause, strict); }));
}
int Report::exitCode() const {
    if (findings()) return 1;
    return count(Cause::Unclear) || inSource == 0 ? 2 : 0;
}

Report makeReport(const ReportOptions& options) {
    if (options.records.empty()) throw CannotCheck("no record given");
    std::error_code ec;
    const fs::path root = fs::canonical(options.source, ec);
    if (ec) throw CannotCheck("no source directory at " + options.source.string());

    Report out;
    out.strict = options.strict;
    std::vector<Record> records;
    for (const auto& p : options.records) {
        Json j;
        try {
            j = Json::parse(readFile(p));
        } catch (const CannotCheck&) {
            throw;
        } catch (const std::runtime_error& e) {
            throw CannotCheck(p.string() + ": " + e.what());
        }
        records.push_back(Record::fromJson(j, p.string()));
        const auto& r = records.back();
        out.jobs.push_back(r.job.empty() ? p.stem().string() : r.job);
        for (const auto& n : r.notes) out.notes.push_back(out.jobs.back() + ": " + n);
    }

    // All records must describe the checkout in front of us.
    const auto& first = records.front();
    for (std::size_t i = 0; i < records.size(); ++i) {
        for (const auto& [file, hash] : records[i].hashes) {
            const auto p = root / file;
            if (!fs::exists(p, ec) || textHash(readFile(p)) != hash) throw CannotCheck("record " + out.jobs[i] + " was made from a different version of " + file);
        }
        if (records[i].hashes != first.hashes) throw CannotCheck("records " + out.jobs[0] + " and " + out.jobs[i] + " do not cover the same test files");
    }
    out.skippedDirs = first.skippedDirs;

    std::vector<Allow> allow;
    if (!options.allowFile.empty()) allow = readAllowFile(options.allowFile);
    const BuildFiles buildFiles(root, first.skippedDirs);

    std::map<std::pair<std::string, int>, RecordedTest> best;
    std::map<std::pair<std::string, int>, std::string> furthest;
    for (std::size_t i = 0; i < records.size(); ++i)
        for (const auto& t : records[i].tests) {
            const std::pair key{t.file, t.line};
            auto [it, isNew] = best.emplace(key, t);
            // A framework known in one build is known in all of them.
            const Framework f = it->second.framework == Framework::Unknown ? t.framework : it->second.framework;
            if (isNew || t.state < it->second.state || (it->second.framework == Framework::Unknown && f != Framework::Unknown)) { it->second = t; furthest[key] = out.jobs[i]; }
            it->second.framework = f;
        }

    for (auto& [key, t] : best) {
        if (t.framework != Framework::GoogleTest && t.framework != Framework::Catch2) {
            ++out.outOfScope[frameworkName(t.framework)];
            continue;
        }
        ++out.inSource;
        if (t.state == State::Runs) { ++out.seen; continue; }
        auto rule = std::find_if(allow.begin(), allow.end(), [&](const Allow& a) { return wildcard(a.file, t.file) && wildcard(a.name, t.name); });
        if (rule != allow.end()) { rule->used = true; ++out.allowed; continue; }

        Entry e;
        e.test = t;
        e.why = t.evidence;
        if (records.size() > 1 && t.state != State::NotCompiled) e.why += " (" + furthest[key] + ")";
        switch (t.state) {
            case State::Off: e.cause = Cause::Off; break;
            case State::NotInCTest: e.cause = Cause::NotInCTest; break;
            case State::NotLinked: e.cause = Cause::NotLinked; break;
            case State::CompiledOut: e.cause = Cause::CompiledOut; break;
            case State::NotBuilt: e.cause = Cause::NotBuilt; break;
            case State::NotCompiled: {
                const Mention m = buildFiles.find(t.file);
                switch (m.kind) {
                    case Mention::Kind::Nowhere:
                        e.cause = Cause::NoBuildFile;
                        e.why = "no CMake, Bazel, Make, Meson or GN file names it";
                        break;
                    case Mention::Kind::Commented: e.cause = Cause::CommentedOut; e.why = m.where; break;
                    case Mention::Kind::OtherBuildSystem: e.cause = Cause::OtherBuildSystem; e.why = m.where; break;
                    case Mention::Kind::Conditional: e.cause = Cause::ConditionFalse; e.why = m.where + (m.condition.empty() ? "" : " under " + m.condition); break;
                }
                break;
            }
            default: e.cause = Cause::Unclear;
        }
        out.entries.push_back(std::move(e));
    }
    for (const auto& a : allow)
        if (!a.used) out.notes.push_back(options.allowFile.string() + ":" + std::to_string(a.line) + " matches nothing any more");
    return out;
}

std::string asText(const Report& r, bool all) {
    std::ostringstream o;
    o << "rsNeverRan " << kVersion << ", " << plural(r.jobs.size(), "recorded build") << ":";
    for (const auto& j : r.jobs) o << " " << j;
    o << "\n\n";
    auto row = [&](std::size_t n, const std::string& w) { o << std::string(8 - std::min<std::size_t>(7, std::to_string(n).size()), ' ') << n << "  " << w << "\n"; };
    row(r.inSource, "tests in the source");
    row(r.seen, "in at least one recorded build");
    if (r.allowed) row(r.allowed, "in the allow file");
    for (const auto& c : kCauses) if (auto n = r.count(c.cause)) row(n, std::string(c.title) + (isFinding(c.cause, r.strict) ? "" : c.cause == Cause::Unclear ? "" : " (not a failure)"));
    o << "\n";

    const auto gs = groups(r);
    std::size_t hidden = 0;
    const Cause* last = nullptr;
    for (const auto& g : gs) {
        if (!all && !isFinding(g.cause, r.strict) && g.cause != Cause::Unclear) { hidden += g.tests.size(); continue; }
        if (!last || *last != g.cause) o << text(g.cause).title << "\n";
        last = &g.cause;
        o << "  " << g.file << "  " << plural(g.tests.size(), "test") << "\n    " << g.why << "\n";
        std::size_t shown = 0;
        for (const auto* e : g.tests) {
            if (!all && shown++ == 5) { o << "      and " << g.tests.size() - 5 << " more\n"; break; }
            o << "      line " << e->test.line << "  " << e->test.name << "\n";
        }
    }
    if (!gs.empty() && hidden != r.entries.size()) o << "\n";
    if (hidden) o << plural(hidden, "test") << " in the groups marked \"not a failure\"; --all lists them.\n";
    for (const auto& [f, n] : r.outOfScope) o << "Not checked: " << plural(n, "test macro") << ", " << f << ".\n";
    if (!r.skippedDirs.empty()) {
        o << "Skipped as third-party code:";
        for (const auto& d : r.skippedDirs) o << " " << d;
        o << "\n";
    }
    for (const auto& n : r.notes) o << "Note: " << n << "\n";
    o << (r.inSource ? verdict(r) : "No GoogleTest or Catch2 test found in the source") << ".\n";
    return o.str();
}

std::string asMarkdown(const Report& r) {
    std::ostringstream o;
    o << "### rsNeverRan: " << (r.inSource ? verdict(r) : "no GoogleTest or Catch2 test found") << "\n\n";
    o << r.seen << " of " << r.inSource << " tests in the source are in at least one of " << plural(r.jobs.size(), "recorded build") << ".\n\n";
    const auto gs = groups(r);
    if (!gs.empty()) {
        o << "| Tests | File | Cause | Evidence |\n|---:|---|---|---|\n";
        std::size_t n = 0;
        for (const auto& g : gs) {
            if (n++ == 100) { o << "\nOnly the first 100 of " << gs.size() << " rows are shown.\n"; break; }
            o << "| " << g.tests.size() << " | " << mdEscape(g.file) << " | " << (isFinding(g.cause, r.strict) ? "**" : "") << text(g.cause).title << (isFinding(g.cause, r.strict) ? "**" : "") << " | " << mdEscape(g.why) << " |\n";
        }
    }
    for (const auto& [f, n] : r.outOfScope) o << "\nNot checked: " << plural(n, "test macro") << ", " << f << ".\n";
    for (const auto& n : r.notes) o << "\nNote: " << mdEscape(n) << "\n";
    return o.str();
}

std::string asAnnotations(const Report& r) {
    std::ostringstream o;
    for (const auto& g : groups(r)) {
        const bool bad = isFinding(g.cause, r.strict);
        if (!bad && g.cause != Cause::Unclear) continue;
        o << (bad ? "::error" : "::warning") << " file=" << escapeProperty(g.file) << ",line=" << g.tests.front()->test.line << ",title=" << escapeProperty(plural(g.tests.size(), "test") + (bad ? " not in any recorded build" : " could not be checked"))
          << "::" << escapeAnnotation(std::string(text(g.cause).title) + ": " + g.why) << "\n";
    }
    return o.str();
}

Json asJson(const Report& r) {
    Json j = Json::object(), jobs = Json::array(), e = Json::array(), notes = Json::array();
    for (const auto& x : r.jobs) jobs.push(x);
    for (const auto& x : r.notes) notes.push(x);
    for (const auto& x : r.entries) {
        Json o = Json::object();
        o.set("file", x.test.file);
        o.set("line", x.test.line);
        o.set("name", x.test.name);
        o.set("framework", frameworkName(x.test.framework));
        o.set("cause", text(x.cause).id);
        o.set("finding", isFinding(x.cause, r.strict));
        o.set("evidence", x.why);
        e.push(std::move(o));
    }
    j.set("jobs", std::move(jobs));
    j.set("notes", std::move(notes));
    j.set("in_source", r.inSource);
    j.set("seen", r.seen);
    j.set("allowed", r.allowed);
    j.set("findings", r.findings());
    j.set("not_seen", std::move(e));
    return j;
}

}  // namespace rsnr
