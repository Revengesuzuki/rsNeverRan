// SPDX-License-Identifier: GPL-3.0-or-later
// Broken input for everything that reads text. See fuzz.sh. MODE is json, scan, words, dep, cmake, report, log, gcov, python or pytest.
#include "../../src/record.cpp"
#include "python.h"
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
    } else if (mode == "python") {
        const auto f = readPython(s);
        const int lines = 1 + static_cast<int>(std::count_if(s.begin(), s.end(), [](char c) { return c == '\n' || c == '\r'; }));
        for (std::size_t i = 0; i < f.names.size(); ++i) {
            const auto& x = f.names[i];
            if (x.line < 1 || x.line > lines || x.inside >= static_cast<int>(i) || (x.inside >= 0 && !f.names[static_cast<std::size_t>(x.inside)].isClass) || x.name.empty()) std::abort();
        }
    } else if (mode == "pytest") {  // settings, results and source, with @@ between them
        const auto a = s.find("@@"), b = a == s.npos ? a : s.find("@@", a + 2);
        const std::string first = s.substr(0, a), second = a == s.npos ? s : s.substr(a + 2, b == s.npos ? b : b - a - 2), third = b == s.npos ? s : s.substr(b + 2);
        for (const char* name : {"pytest.ini", "pyproject.toml", "setup.cfg"}) { PytestSettings x; readPytestSettings(name, first, x); }
        fileNameMatch(first.substr(0, 40), second.substr(0, 100));
        fs::create_directories(dir / "py/a");
        std::ofstream(dir / "py/pyproject.toml", std::ios::binary) << first;
        std::ofstream(dir / "r.xml", std::ios::binary) << second;
        std::ofstream(dir / "py/a/test_a.py", std::ios::binary) << third;
        std::ofstream(dir / "py/test_b.py") << "from a.test_a import *\nclass TestB(TestA):\n    def test_a(self): pass\n";
        try {
            RecordOptions o;
            o.source = dir / "py";
            o.pytest = {dir / "r.xml"};
            o.scan.guessVendored = false;
            const Record r = makeRecord(o);
            std::ofstream(dir / "py.json", std::ios::binary) << r.toJson().dump();
            asText(makeReport({dir / "py", {dir / "py.json"}, {}, true}), true);
        } catch (const CannotCheck&) {}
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
