// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdlib>
#include <fstream>
#include <iostream>

#include "record.h"
#include "report.h"
#include "version.h"

namespace {

constexpr const char* kUsage = R"(rsneverran: find C++ tests that are in no build, and Python tests that no job ran

  rsneverran record --build DIR [options] -o FILE
      Look at one finished CMake build and write down what it did with every
      GoogleTest, Catch2, doctest and Boost.Test case in the source.

      --source DIR        repository root (default: CMake's source directory)
      --job NAME          name of this build in the report
      --config NAME       which configuration, if the build directory has several
      --log FILE          another LastTest.log of CTest, if it ran more than once (repeatable)
      --gcov PROGRAM      reads the coverage of the build, if not the one of the compiler. For Clang: llvm-cov-18
      --direct NAME       CI starts this test binary without CTest (repeatable)
      --ctest-arg ARG     pass ARG to ctest, for example -L or unit (repeatable)
      --exclude DIR       leave out a directory, named relative to the source (repeatable)
      --include DIR       read a directory that looks like third-party code (repeatable)
      --timeout SECONDS   how long a binary may take to list its tests (default 60)

  rsneverran record --pytest FILE [options] -o FILE
      Look at the result file of pytest --junitxml and write down what became of
      every test function in the Python files. Can be given together with --build.

      --pytest FILE       a result file (repeatable)
      --source DIR        repository root (default: the current directory)
      --rootdir DIR       the directory pytest calls its rootdir, if it cannot be told from the results
      --job, --exclude, --include as above

  rsneverran report --source DIR [options] RECORD...
      Merge the records and list tests that none of the jobs contains.

      --allow FILE        accepted tests, one per line, with a reason after #
      --strict            also fail on tests that skip themselves, are behind #if or a CMake condition or
                          are left out by the settings of pytest, and on checks that no run reached
      --all               print every test, not only the findings
      --json FILE         write the result as JSON
      --github            print GitHub annotations and fill the step summary

Exit codes: 0 nothing found, 1 tests in no recorded job, 2 could not check.
)";

struct Usage : std::runtime_error { using std::runtime_error::runtime_error; };

class Args {
public:
    Args(int argc, char** argv) : v_(argv + 2, argv + argc) {}
    bool next() {
        if (i_ >= v_.size()) return false;
        cur_ = v_[i_++];
        return true;
    }
    const std::string& cur() const { return cur_; }
    std::string value() {
        if (i_ >= v_.size()) throw Usage(cur_ + " needs a value");
        return v_[i_++];
    }

private:
    std::vector<std::string> v_;
    std::size_t i_ = 0;
    std::string cur_;
};

std::string cleanDir(std::string d) {
    d = rsnr::fs::path(d).lexically_normal().generic_string();
    while (!d.empty() && d.back() == '/') d.pop_back();
    return d;
}

// A slip like "-o src/main.cpp" must not cost anybody a file.
// key: something that only our own output has.
void onlyReplaceOwn(const rsnr::fs::path& p, const std::string& key) {
    std::error_code ec;
    if (!rsnr::fs::is_regular_file(p, ec) || rsnr::fs::file_size(p, ec) == 0) return;
    bool own = false;
    try {
        const auto j = rsnr::Json::parse(rsnr::readFile(p));
        own = j.isObject() && (key == "tool" ? rsnr::startsWith(j["tool"].string(), "rsNeverRan ") : j[key].isArray());
    } catch (const std::runtime_error&) {}
    if (!own) throw rsnr::CannotCheck(p.string() + " exists and this command did not write it, so it is not overwritten");
}

int record(Args a) {
    rsnr::RecordOptions o;
    rsnr::fs::path out;
    std::string ofBuild;  // the first option that only means something with --build
    while (a.next()) {
        const auto& f = a.cur();
        for (const char* x : {"--config", "--log", "--gcov", "--direct", "--ctest-arg", "--timeout"}) if (f == x && ofBuild.empty()) ofBuild = f;
        if (f == "--build") o.build = a.value();
        else if (f == "--source") o.source = a.value();
        else if (f == "--job") o.job = a.value();
        else if (f == "--config") o.configuration = a.value();
        else if (f == "--log") o.logs.emplace_back(a.value());
        else if (f == "--gcov") {
            std::string program = a.value();
            if (rsnr::fs::path(program).has_parent_path()) program = rsnr::fs::absolute(program).string();
            o.gcov = {program};
            if (rsnr::fs::path(program).filename().string().find("llvm-cov") != std::string::npos) o.gcov.push_back("gcov");
        } else if (f == "--direct") o.direct.push_back(a.value());
        else if (f == "--ctest-arg") o.ctestArgs.push_back(a.value());
        else if (f == "--pytest") o.pytest.emplace_back(a.value());
        else if (f == "--rootdir") o.pytestRoot = cleanDir(a.value());
        else if (f == "--exclude") o.scan.exclude.push_back(cleanDir(a.value()));
        else if (f == "--include") o.scan.include.push_back(cleanDir(a.value()));
        else if (f == "--timeout") {
            const std::string n = a.value();
            if (n.empty() || n.size() > 6 || n.find_first_not_of("0123456789") != n.npos || std::stoi(n) == 0) throw Usage("--timeout needs a number of seconds from 1 to 999999");
            o.listTimeout = std::chrono::seconds(std::stoi(n));
        } else if (f == "-o") out = a.value();
        else throw Usage("unknown option " + f);
    }
    if (o.build.empty() && o.pytest.empty()) throw Usage("record needs --build or --pytest");
    if (o.build.empty() && !ofBuild.empty()) throw Usage(ofBuild + " needs --build");
    if (!o.pytestRoot.empty() && o.pytest.empty()) throw Usage("--rootdir needs --pytest");
    if (out.empty()) throw Usage("record needs -o");
    onlyReplaceOwn(out, "tool");
    const auto r = rsnr::makeRecord(std::move(o));
    rsnr::writeFile(out, r.toJson().dump() + "\n");
    std::size_t all = 0, runs = 0, skipped = 0;
    for (const auto& t : r.tests) all += t.state != rsnr::State::OtherName, runs += t.state == rsnr::State::Runs, skipped += t.state == rsnr::State::Skipped;
    std::cout << "recorded " << all << " tests, " << runs << " of them in " << (r.pytest ? r.build ? "this job" : "this run" : "this build");
    if (skipped) std::cout << ". " << skipped << " more skipped " << (skipped == 1 ? "itself" : "themselves") << " when " << (r.pytest ? "the tests ran" : "CTest ran them");
    std::cout << "\n";
    if (r.hasCoverage) {
        std::size_t reached = 0, missed = 0;
        for (const auto& [_, l] : r.checks) reached += l.reached.size(), missed += l.missed.size();
        std::cout << "in the tests that ran, " << missed << " of " << reached + missed << " lines with a check were never reached\n";
    }
    if (r.usesCTest && !r.hasLog) std::cout << "CTest has not run here yet, so tests that skip themselves are not noticed\n";
    for (const auto& n : r.notes) std::cout << "note: " << rsnr::printable(n) << "\n";
    return 0;
}

int report(Args a) {
    rsnr::ReportOptions o;
    rsnr::fs::path json;
    bool all = false, github = false;
    while (a.next()) {
        const auto& f = a.cur();
        if (f == "--source") o.source = a.value();
        else if (f == "--allow") o.allowFile = a.value();
        else if (f == "--strict") o.strict = true;
        else if (f == "--all") all = true;
        else if (f == "--json") json = a.value();
        else if (f == "--github") github = true;
        else if (f.size() > 1 && f[0] == '-') throw Usage("unknown option " + f);
        else o.records.emplace_back(f);
    }
    if (o.source.empty()) throw Usage("report needs --source");
    if (o.records.empty()) throw Usage("report needs at least one record");
    onlyReplaceOwn(json, "not_seen");
    for (const auto& p : o.records)
        if (std::error_code ec; !json.empty() && rsnr::fs::equivalent(p, json, ec)) throw Usage("--json would overwrite the record " + p.string());
    const auto r = rsnr::makeReport(o);
    std::cout << rsnr::asText(r, all);
    if (!json.empty()) rsnr::writeFile(json, rsnr::asJson(r).dump() + "\n");
    if (github) {
        std::cout << rsnr::asAnnotations(r);
        if (const char* p = std::getenv("GITHUB_STEP_SUMMARY")) std::ofstream(p, std::ios::app) << rsnr::asMarkdown(r);
    }
    return r.exitCode();
}

}  // namespace

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    rsnr::stopTogether();
    try {
        if (cmd == "record") return record(Args(argc, argv));
        if (cmd == "report") return report(Args(argc, argv));
        if (cmd == "--version") { std::cout << "rsneverran " << rsnr::kVersion << "\n"; return 0; }
        if (cmd == "--help" || cmd == "-h") { std::cout << kUsage; return 0; }
        std::cerr << kUsage;
        return 2;
    } catch (const rsnr::Stopped&) {  // the last Pending has ended the program already
    } catch (const Usage& e) {
        std::cerr << "rsneverran: " << rsnr::printable(e.what()) << "\nTry rsneverran --help\n";
    } catch (const std::exception& e) {
        std::cerr << "rsneverran: could not check:";
        for (const auto& l : rsnr::splitLines(e.what())) std::cerr << " " << rsnr::printable(l) << "\n";
    }
    return 2;
}
