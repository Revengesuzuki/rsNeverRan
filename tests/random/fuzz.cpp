// SPDX-License-Identifier: GPL-3.0-or-later
// Broken input for everything that reads text. See fuzz.sh. MODE is json, scan, words, dep, cmake, report, log or gcov.
#include "../../src/record.cpp"
#include "report.h"
#include <cstdlib>
#include <fstream>
#include <unistd.h>
using namespace rsnr;
static std::string mode = std::getenv("MODE") ? std::getenv("MODE") : "json";
extern "C" int LLVMFuzzerTestOneInput(const unsigned char* d, std::size_t n) {
    const std::string s(reinterpret_cast<const char*>(d), n);
    static const fs::path dir = [] { auto p = fs::temp_directory_path() / ("fz" + std::to_string(getpid())); fs::create_directories(p / "s/a");
        std::ofstream(p / "s/t.cpp") << std::ifstream("t.cpp").rdbuf();
        std::ofstream(p / "good.json") << std::ifstream("report/a").rdbuf();
        return p;
    }();
    if (mode == "json") {
        try { const Json j = Json::parse(s); const std::string t = j.dump(); if (Json::parse(t).dump() != t && t.find("inf") == t.npos) std::abort(); } catch (const std::runtime_error&) {}
    } else if (mode == "log") {
        std::string why;
        for (const auto& [name, r] : readTestLog(s)) r.skips("A.B", why);
        readOutput(s).skips("s/t", why);
    } else if (mode == "gcov") {
        LineCounts l;
        readGcov(s, "/b", l);
        for (const auto& [_, counts] : l) for (const auto& [n, ran] : counts) if (n < 1) std::abort();
    } else if (mode == "scan") {
        const auto f = scanText("t.cpp", s);
        const int lines = 1 + static_cast<int>(std::count(s.begin(), s.end(), '\n'));
        for (const auto& t : f.tests) if (t.line < 1 || t.endLine < t.line || t.endLine > lines) std::abort();
        for (const auto& c : f.checks) if (c.line < 1 || c.endLine < c.line || c.endLine > lines || c.test >= f.tests.size() || c.text.empty() || c.text.size() > 100) std::abort();
    } else if (mode == "words") {
        programsStarted(s); makeWord(s); directoriesAddedBy(s); printable(s);
        for (const auto& w : shellCommands(s)) { Environment e; readWrappers(w, w.size(), e); for (std::size_t i = 0; i < w.size(); ++i) { (void)i; } }
    } else if (mode == "dep") {
        for (const auto& w : readDepfile(s)) if (w.empty() && s.find("\"\"") == s.npos) std::abort();
    } else if (mode == "cmake") {
        std::ofstream(dir / "s/CMakeLists.txt", std::ios::binary) << s.substr(0, n / 2);
        std::ofstream(dir / "s/a/CMakeLists.txt", std::ios::binary) << s.substr(n / 2);
        const BuildFiles b(dir / "s", {}, {}, {});
        for (const char* f : {"a/db_test.cpp", "main.cpp", "a/x.cc"}) b.find(f);
    } else {
        std::ofstream(dir / "r.json", std::ios::binary) << s;
        try {
            const auto r = makeReport({dir / "s", {dir / "r.json"}, {}, true});
            asText(r, true); asMarkdown(r); asAnnotations(r); Json::parse(asJson(r).dump());
        } catch (const CannotCheck&) {}
        std::ofstream(dir / "allow", std::ios::binary) << s;
        try { makeReport({dir / "s", {dir / "good.json"}, dir / "allow", true}); } catch (const CannotCheck&) {}
    }
    return 0;
}
