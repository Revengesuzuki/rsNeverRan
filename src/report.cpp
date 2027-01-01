// SPDX-License-Identifier: GPL-3.0-or-later
#include "report.h"

#include <algorithm>
#include <array>
#include <map>
#include <sstream>
#include <tuple>

#include "buildfiles.h"
#include "version.h"

namespace rsnr {
namespace {

struct CauseText { Cause cause; const char* id; const char* title; };
constexpr std::array<CauseText, 17> kCauses{{
    {Cause::NoBuildFile, "no-build-file", "File is named in no build file"},
    {Cause::CommentedOut, "commented-out", "File is commented out in the build files"},
    {Cause::NotAdded, "directory-not-added", "File is named in a CMakeLists.txt that is never used"},
    {Cause::NotBuilt, "target-not-built", "Target exists but was never built"},
    {Cause::NotInCTest, "not-in-ctest", "Built, but CTest does not start it"},
    {Cause::NotLinked, "not-linked", "Compiled, but missing from the test binary"},
    {Cause::Replaced, "replaced", "A later test with the same name replaces it"},
    {Cause::NoClass, "class-not-collected", "In a class that pytest does not collect"},
    {Cause::NotSelected, "not-selected", "pytest read the file, but no result has the test"},
    {Cause::NotRead, "file-not-collected", "No run of pytest has a test of the file"},
    {Cause::Skipped, "skipped", "Started, but skipped itself in every recorded run"},
    {Cause::ConditionFalse, "condition-false", "CMake names the file, but not in a recorded configuration"},
    {Cause::OtherBuildSystem, "other-build-system", "Named only in files rsNeverRan does not interpret"},
    {Cause::CompiledOut, "compiled-out", "Removed by #if in every recorded build"},
    {Cause::LeftOut, "left-out", "Left out by the settings of pytest"},
    {Cause::Off, "switched-off", "Switched off in the source or in CTest"},
    {Cause::Unclear, "unclear", "Could not be checked"},
}};
constexpr const char* kLostChecks = "Checks that no run with coverage reached, although their test ran";
const CauseText& text(Cause c) {
    return *std::find_if(kCauses.begin(), kCauses.end(), [&](const CauseText& t) { return t.cause == c; });
}

std::string plural(std::size_t n, const std::string& w) { return std::to_string(n) + " " + w + (n == 1 ? "" : "s"); }

// Lines look like:  tests/slow_test.cc  # needs a GPU
//              or:  tests/net_test.cc Net.Proxy*  # flaky on shared runners
struct Allow {
    std::string file, name;
    int line = 0;
    bool used = false;
};
// How the build files reach a source file: by name, or through a file that includes it.
struct Reach {
    Mention mention;
    std::string via;
};
Reach findReach(const BuildFiles& build, const SourceTree& tree, const std::string& file) {
    Reach best{build.find(file), ""};
    std::set<std::string> seen{file};
    std::vector<std::string> level{file};
    while (!level.empty() && best.mention.kind < Mention::Kind::OtherBuildSystem) {
        std::vector<std::string> next;
        for (const auto& f : level)
            for (const auto& i : includersOf(tree, f)) {
                if (!seen.insert(i).second) continue;
                next.push_back(i);
                if (const Mention m = build.find(i); m.kind > best.mention.kind) best = {m, i};
            }
        level = std::move(next);
    }
    return best;
}
std::vector<Allow> readAllowFile(const fs::path& p) {
    std::vector<Allow> v;
    int n = 0;
    for (const auto& l : splitLines(withoutByteOrderMark(readFile(p)))) {
        ++n;
        std::string t = trim(l);
        std::replace(t.begin(), t.end(), '\t', ' ');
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
    std::map<std::tuple<Cause, std::string, std::string>, std::size_t> known;
    for (const auto& c : kCauses)
        for (const auto& e : r.entries) {
            if (e.cause != c.cause) continue;
            const auto [it, isNew] = known.try_emplace({e.cause, e.test.file, e.why}, g.size());
            if (isNew) g.push_back({e.test.file, e.why, e.cause, {}});
            g[it->second].tests.push_back(&e);
        }
    return g;
}

std::string basicVerdict(const Report& r) {
    const auto n = r.findings(), u = r.count(Cause::Unclear);
    const std::string lost = r.strict && !r.lostChecks.empty() ? plural(r.lostChecks.size(), "check") + " never reached" : "";
    if (!r.seen && !r.allowed && !r.anyCompiled) return "None of the tests in the source is in a recorded " + r.noun + "; check that the tests were built";
    if (n) return plural(n, "test") + " not in any recorded " + r.noun + (lost.empty() ? "" : "; " + lost) + (u ? "; " + plural(u, "more test") + " could not be checked" : "");
    if (!lost.empty()) return lost + (u ? "; " + plural(u, "test") + " could not be checked" : "");
    if (u) return "No finding, but " + plural(u, "test") + " could not be checked";
    if (!r.entries.empty()) return "No failure; " + plural(r.entries.size(), "test") + " not in any recorded " + r.noun + " for the reasons above";
    return "Every test is in a recorded " + r.noun + (r.allowed ? " or in the allow file" : "");
}

std::string verdict(const Report& r) {
    std::size_t other = 0;
    for (const auto& [_, n] : r.outOfScope) other += n;
    return basicVerdict(r) + (other ? ". Not checked: " + plural(other, "test macro") + " of other frameworks" : "");
}

std::string escapeAnnotation(const std::string& s) {
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '%') o += "%25";
        else if (c == '\n') o += "%0A";
        else if (c == '\r') o += "%0D";
        else if (const auto u = static_cast<unsigned char>(c); u < 0x20 || u == 0x7F) o += '?';
        else if (u == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) < 0xA0) { o += '?'; ++i; }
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
    for (char c : printable(s)) {
        if (c == '\\' || c == '&' || c == '|' || c == '`' || c == '<' || c == '*' || c == '_' || c == '[') o += '\\';
        o += c;
    }
    return o;
}

// Other programs refuse a JSON file with a name from a source file in Latin-1.
std::string validUtf8(const std::string& s) {
    std::string o;
    auto at = [&](std::size_t i) { return i < s.size() ? static_cast<unsigned char>(s[i]) : 0u; };
    for (std::size_t i = 0; i < s.size();) {
        const unsigned c = at(i), next = at(i + 1);
        std::size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if ((c == 0xE0 && next < 0xA0) || (c == 0xED && next >= 0xA0) || (c == 0xF0 && next < 0x90) || (c == 0xF4 && next >= 0x90)) n = 0;
        for (std::size_t k = 1; k < n; ++k) if ((at(i + k) & 0xC0) != 0x80) n = 0;
        if (n) o.append(s, i, n);
        else o += "\xEF\xBF\xBD";
        i += std::max<std::size_t>(n, 1);
    }
    return o;
}

}  // namespace

bool isFinding(Cause c, bool strict) {
    if (c <= Cause::NotRead) return true;
    return strict && c <= Cause::LeftOut;
}

std::size_t Report::count(Cause c) const {
    return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.cause == c; }));
}
std::size_t Report::findings() const {
    return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), [&](const Entry& e) { return isFinding(e.cause, strict); }));
}
int Report::exitCode() const {
    if (!seen && !allowed && !anyCompiled) return 2;  // the tests were not built, or there are none
    if (findings() || (strict && !lostChecks.empty())) return 1;
    return count(Cause::Unclear) ? 2 : 0;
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

    const bool builds = std::any_of(records.begin(), records.end(), [](const Record& r) { return r.build; });
    const bool runs = std::any_of(records.begin(), records.end(), [](const Record& r) { return r.pytest; });
    out.noun = !runs ? "build" : !builds ? "run" : "job";

    // All records must describe the checkout in front of us.
    for (std::size_t i = 0; i < records.size(); ++i)
        for (const auto& [file, hash] : records[i].hashes) {
            const auto p = root / file;
            if (!fs::is_regular_file(p, ec)) throw CannotCheck("record " + out.jobs[i] + " names " + file + ", which is not in " + root.string() + ". Is that the same --source, and the same commit?");
            if (textHash(readFile(p)) != hash) throw CannotCheck("record " + out.jobs[i] + " was made from a different version of " + file);
        }
    // And the same files, the C++ files of the builds and the Python files of the runs.
    for (const bool python : {false, true}) {
        std::size_t first = records.size();
        std::set<std::string> files;
        for (std::size_t i = 0; i < records.size(); ++i) {
            if (!(python ? records[i].pytest : records[i].build)) continue;
            std::set<std::string> here;
            if (!python) for (const auto& [file, _] : records[i].hashes) { if (!endsWith(file, ".py")) here.insert(file); }
            else for (const auto& t : records[i].tests) if (t.framework == Framework::Pytest && t.state != State::OtherName && t.state != State::LeftOut) here.insert(t.file);
            if (first == records.size()) { first = i; files = here; continue; }
            for (const auto* a : {&here, &files}) {
                const std::size_t has = a == &here ? i : first, not_ = a == &here ? first : i;
                for (const auto& file : *a)
                    // Two runs may call different functions tests, because they read different settings.
                    if (!records[not_].hashes.count(file) && (!python || std::any_of(records[not_].skippedDirs.begin(), records[not_].skippedDirs.end(), [&](const std::string& d) { return startsWith(file, d + "/"); })))
                        throw CannotCheck("records " + out.jobs[first] + " and " + out.jobs[i] + " do not cover the same test files. Only " + out.jobs[has] + " has " + file + ". Record both with the same --include and --exclude");
            }
        }
    }
    std::set<std::string> skipped;  // a job may have downloaded something that the others do not have
    for (const auto& r : records) skipped.insert(r.skippedDirs.begin(), r.skippedDirs.end());
    out.skippedDirs.assign(skipped.begin(), skipped.end());

    std::vector<Allow> allow;
    if (!options.allowFile.empty()) allow = readAllowFile(options.allowFile);
    std::set<std::string> cmakeRead, targets, addedOutside;
    for (const auto& r : records) cmakeRead.insert(r.cmakeFiles.begin(), r.cmakeFiles.end());
    for (const auto& r : records) addedOutside.insert(r.addedOutside.begin(), r.addedOutside.end());
    for (const auto& r : records) targets.insert(r.targets.begin(), r.targets.end());
    const BuildFiles buildFiles(root, out.skippedDirs, cmakeRead, std::move(targets), addedOutside);
    ScanOptions same;  // the directories the records were made with
    same.exclude = out.skippedDirs;
    same.guessVendored = false;
    const SourceTree tree = scanTree(root, same);
    std::map<std::string, Reach> reach;

    using Key = std::tuple<std::string, int, int>;  // file, line, and which of the tests in that line
    std::map<Key, RecordedTest> best;
    std::map<Key, std::string> furthest;
    for (std::size_t i = 0; i < records.size(); ++i) {
        std::map<std::pair<std::string, int>, int> inLine;
        for (const auto& t : records[i].tests) {
            const Key key{t.file, t.line, inLine[{t.file, t.line}]++};
            auto [it, isNew] = best.emplace(key, t);
            // A build that does not know the framework says nothing if another one knows it.
            const bool known = supported(t.framework), before = supported(it->second.framework);
            if (isNew || known > before || (known == before && t.state < it->second.state)) { it->second = t; furthest[key] = out.jobs[i]; }
        }
    }

    std::vector<const RecordedTest*> others;
    for (auto& [key, t] : best) {
        if (!supported(t.framework)) {
            ++out.outOfScope[frameworkName(t.framework)];
            continue;
        }
        if (t.state == State::OtherName) {  // no test for pytest, but maybe for its author
            if (!t.evidence.empty()) others.push_back(&t);
            continue;
        }
        ++out.inSource;
        out.anyCompiled |= t.framework == Framework::Pytest || t.state < State::NotBuilt;
        if (t.state == State::Runs) { ++out.seen; continue; }
        bool allowed = false;
        for (auto& a : allow) if (wildcardMatch(a.file, t.file) && wildcardMatch(a.name, t.name)) allowed = a.used = true;
        if (allowed) { ++out.allowed; continue; }

        Entry e;
        e.test = t;
        e.why = t.evidence;
        const bool ofTheSource = t.state == State::NotCompiled || t.state == State::Replaced || t.state == State::NoClass || t.state == State::NotRead || t.state == State::LeftOut;
        if (records.size() > 1 && !ofTheSource) e.why += " (" + furthest[key] + ")";
        switch (t.state) {
            case State::Skipped: e.cause = Cause::Skipped; break;
            case State::Off: e.cause = Cause::Off; break;
            case State::NotInCTest: e.cause = Cause::NotInCTest; break;
            case State::NotLinked: e.cause = Cause::NotLinked; break;
            case State::CompiledOut: e.cause = Cause::CompiledOut; break;
            case State::NotBuilt: e.cause = Cause::NotBuilt; break;
            case State::Replaced: e.cause = Cause::Replaced; break;
            case State::NoClass: e.cause = Cause::NoClass; break;
            case State::NotSelected: e.cause = Cause::NotSelected; break;
            case State::NotRead: e.cause = Cause::NotRead; break;
            case State::LeftOut: e.cause = Cause::LeftOut; break;
            case State::NotCompiled: {
                auto known = reach.find(t.file);
                if (known == reach.end()) known = reach.emplace(t.file, findReach(buildFiles, tree, t.file)).first;
                const auto& [m, via] = known->second;
                e.why = via.empty() ? m.where : "included by " + via + ", see " + m.where;
                switch (m.kind) {
                    case Mention::Kind::Nowhere:
                        e.cause = Cause::NoBuildFile;
                        e.why = "no CMake, Bazel, Make, Meson or GN file names it";
                        break;
                    case Mention::Kind::Commented: e.cause = Cause::CommentedOut; e.why += "  " + m.line; break;
                    case Mention::Kind::NotAdded: e.cause = Cause::NotAdded; e.why += ", but " + m.line; break;
                    case Mention::Kind::OtherBuildSystem: e.cause = Cause::OtherBuildSystem; break;
                    case Mention::Kind::Conditional:
                        e.cause = Cause::ConditionFalse;
                        if (!m.condition.empty()) e.why += " under " + m.condition;
                        break;
                }
                break;
            }
            default: e.cause = Cause::Unclear;
        }
        out.entries.push_back(std::move(e));
    }
    if (!others.empty()) {
        std::string note = others.size() == 1 ? "one file has test functions, but pytest does not read it, because its name fits none of " : std::to_string(others.size()) + " files have test functions, but pytest does not read them, because their names fit none of ";
        note += others[0]->evidence + ":";
        for (std::size_t i = 0; i < others.size() && i < 5; ++i) note += (i ? ", " : " ") + others[i]->file;
        out.notes.push_back(note + (others.size() > 5 ? " and more" : ""));
    }
    std::map<std::string, CheckedLines> checks;
    for (std::size_t i = 0; i < records.size(); ++i) {
        if (records[i].hasCoverage) out.covered.push_back(out.jobs[i]);
        for (const auto& [file, l] : records[i].checks) {
            checks[file].reached.insert(l.reached.begin(), l.reached.end());
            checks[file].missed.insert(l.missed.begin(), l.missed.end());
        }
    }
    for (const auto& [file, l] : checks) {
        std::set<int> lines = l.reached;
        lines.insert(l.missed.begin(), l.missed.end());
        out.checked += lines.size();
        const auto f = tree.files.find(file);
        if (f == tree.files.end()) continue;
        for (const auto& c : f->second.checks) {
            if (l.reached.count(c.line) || !lines.erase(c.line)) continue;  // of several in one line the first
            const std::string test = f->second.tests.at(c.test).fullName();
            bool allowed = false;
            for (auto& a : allow) if (wildcardMatch(a.file, file) && wildcardMatch(a.name, test)) allowed = a.used = true;
            if (allowed) ++out.checksAllowed;
            else out.lostChecks.push_back({file, test, c.text, c.line});
        }
    }
    for (const auto& a : allow)
        if (!a.used) out.notes.push_back(options.allowFile.string() + ":" + std::to_string(a.line) + " matches nothing any more");
    return out;
}

std::string asText(const Report& r, bool all) {
    std::ostringstream o;
    o << "rsNeverRan " << kVersion << ", " << plural(r.jobs.size(), "recorded " + r.noun) << ":";
    for (const auto& j : r.jobs) o << " " << printable(j);
    o << "\n\n";
    auto row = [&](std::size_t n, const std::string& w) { o << std::string(8 - std::min<std::size_t>(7, std::to_string(n).size()), ' ') << n << "  " << w << "\n"; };
    row(r.inSource, "tests in the source");
    row(r.seen, "in at least one recorded " + r.noun);
    if (r.allowed) row(r.allowed, "in the allow file");
    for (const auto& c : kCauses) if (auto n = r.count(c.cause)) row(n, std::string(c.title) + (isFinding(c.cause, r.strict) ? "" : c.cause == Cause::Unclear ? "" : " (not a failure)"));
    if (!r.covered.empty()) {
        row(r.checked, "lines with a check, in tests that ran with coverage");
        if (r.checksAllowed) row(r.checksAllowed, "never reached, but in the allow file");
        if (!r.lostChecks.empty()) row(r.lostChecks.size(), std::string(kLostChecks) + (r.strict ? "" : " (not a failure)"));
    }
    o << "\n";

    const auto gs = groups(r);
    std::size_t hidden = 0;
    const Cause* last = nullptr;
    for (const auto& g : gs) {
        if (!all && !isFinding(g.cause, r.strict) && g.cause != Cause::Unclear) { hidden += g.tests.size(); continue; }
        if (!last || *last != g.cause) o << text(g.cause).title << "\n";
        last = &g.cause;
        o << "  " << printable(g.file) << "  " << plural(g.tests.size(), "test") << "\n    " << printable(g.why) << "\n";
        std::size_t shown = 0;
        for (const auto* e : g.tests) {
            if (!all && shown++ == 5) { o << "      and " << g.tests.size() - 5 << " more\n"; break; }
            o << "      line " << e->test.line << "  " << printable(e->test.name) << "\n";
        }
    }
    const bool showChecks = !r.lostChecks.empty() && (all || r.strict);
    if (showChecks) {
        o << kLostChecks << "\n";
        std::size_t shown = 0;
        for (std::size_t i = 0; i < r.lostChecks.size(); ++i) {
            const auto& c = r.lostChecks[i];
            const bool newTest = i == 0 || r.lostChecks[i - 1].file != c.file || r.lostChecks[i - 1].test != c.test;
            if (!all && newTest && shown >= 20) { o << "  and " << r.lostChecks.size() - i << " more\n"; break; }
            if (newTest) o << "  " << printable(c.file) << "  " << printable(c.test) << "\n";
            o << "      line " << c.line << "  " << printable(c.text) << "\n";
            ++shown;
        }
    }
    if ((!gs.empty() && hidden != r.entries.size()) || showChecks) o << "\n";
    if (hidden) o << plural(hidden, "test") << " in the groups marked \"not a failure\"; --all lists them.\n";
    if (!r.lostChecks.empty() && !showChecks) o << plural(r.lostChecks.size(), "check") << " that no run reached; --all lists " << (r.lostChecks.size() == 1 ? "it" : "them") << ".\n";
    for (const auto& [f, n] : r.outOfScope) o << "Not checked: " << plural(n, "test macro") << ", " << f << ".\n";
    if (!r.skippedDirs.empty()) {
        o << "Skipped as third-party code or ignored by Git:";
        for (const auto& d : r.skippedDirs) o << " " << printable(d);
        o << "\n";
    }
    for (const auto& n : r.notes) o << "Note: " << printable(n) << "\n";
    o << (r.inSource ? verdict(r) : "No test found in the source") << ".\n";
    return o.str();
}

std::string asMarkdown(const Report& r) {
    std::ostringstream o;
    o << "### rsNeverRan: " << (r.inSource ? verdict(r) : "no test found") << "\n\n";
    o << r.seen << " of " << r.inSource << " tests in the source are in at least one of " << plural(r.jobs.size(), "recorded " + r.noun) << ".\n\n";
    const auto gs = groups(r);
    if (!gs.empty()) {
        o << "| Tests | File | Cause | Evidence |\n|---:|---|---|---|\n";
        std::size_t n = 0;
        for (const auto& g : gs) {
            if (n++ == 100) { o << "\nOnly the first 100 of " << gs.size() << " rows are shown.\n"; break; }
            o << "| " << g.tests.size() << " | " << mdEscape(g.file) << " | " << (isFinding(g.cause, r.strict) ? "**" : "") << text(g.cause).title << (isFinding(g.cause, r.strict) ? "**" : "") << " | " << mdEscape(g.why) << " |\n";
        }
    }
    if (!r.lostChecks.empty()) {
        o << "\n" << kLostChecks << ": " << r.lostChecks.size() << " of " << r.checked << " lines.\n\n| Test | Check |\n|---|---|\n";
        std::size_t n = 0;
        for (const auto& c : r.lostChecks) {
            if (n++ == 100) { o << "\nOnly the first 100 are shown.\n"; break; }
            o << "| " << mdEscape(c.test) << " | " << mdEscape(c.file) << ":" << c.line << " " << mdEscape(c.text) << " |\n";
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
        o << (bad ? "::error" : "::warning") << " file=" << escapeProperty(g.file) << ",line=" << g.tests.front()->test.line << ",title=" << escapeProperty(plural(g.tests.size(), "test") + (bad ? " not in any recorded " + r.noun : " could not be checked"))
          << "::" << escapeAnnotation(std::string(text(g.cause).title) + ": " + g.why) << "\n";
    }
    if (r.strict)
        for (std::size_t i = 0; i < r.lostChecks.size(); ++i) {
            const auto& c = r.lostChecks[i];
            if (i > 0 && r.lostChecks[i - 1].file == c.file) continue;
            const auto n = std::count_if(r.lostChecks.begin(), r.lostChecks.end(), [&](const LostCheck& x) { return x.file == c.file; });
            o << "::error file=" << escapeProperty(c.file) << ",line=" << c.line << ",title=" << escapeProperty(plural(static_cast<std::size_t>(n), "check") + " never reached") << "::" << escapeAnnotation(c.test + ": " + c.text) << "\n";
        }
    return o.str();
}

Json asJson(const Report& r) {
    Json j = Json::object(), jobs = Json::array(), e = Json::array(), notes = Json::array();
    for (const auto& x : r.jobs) jobs.push(validUtf8(x));
    for (const auto& x : r.notes) notes.push(validUtf8(x));
    for (const auto& x : r.entries) {
        Json o = Json::object();
        o.set("file", validUtf8(x.test.file));
        o.set("line", x.test.line);
        o.set("name", validUtf8(x.test.name));
        o.set("framework", frameworkName(x.test.framework));
        o.set("cause", text(x.cause).id);
        o.set("finding", isFinding(x.cause, r.strict));
        o.set("evidence", validUtf8(x.why));
        e.push(std::move(o));
    }
    j.set("jobs", std::move(jobs));
    j.set("notes", std::move(notes));
    j.set("in_source", r.inSource);
    j.set("seen", r.seen);
    j.set("allowed", r.allowed);
    j.set("findings", r.findings());
    j.set("not_seen", std::move(e));
    if (!r.covered.empty()) {
        Json lost = Json::array(), with = Json::array(), checks = Json::object();
        for (const auto& c : r.lostChecks) {
            Json o = Json::object();
            o.set("file", validUtf8(c.file));
            o.set("line", c.line);
            o.set("test", validUtf8(c.test));
            o.set("text", validUtf8(c.text));
            lost.push(std::move(o));
        }
        for (const auto& x : r.covered) with.push(validUtf8(x));
        checks.set("jobs", std::move(with));
        checks.set("lines", r.checked);
        checks.set("allowed", r.checksAllowed);
        checks.set("not_reached", std::move(lost));
        j.set("checks", std::move(checks));
    }
    return j;
}

}  // namespace rsnr
