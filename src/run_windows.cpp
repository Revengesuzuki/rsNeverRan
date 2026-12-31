// SPDX-License-Identifier: GPL-3.0-or-later
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>

#include "util.h"

namespace rsnr {
namespace {

class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE h) : h_(h) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return h_; }
    HANDLE* out() { return &h_; }
    void close() {
        if (h_ && h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = nullptr;
    }

private:
    HANDLE h_ = nullptr;
};

std::atomic<int> pending = 0;
std::atomic<bool> stopped = false;
std::mutex runningJob;
HANDLE job_ = nullptr;  // of the program that run() is waiting for

// Runs in a thread of its own.
BOOL WINAPI stopBoth(DWORD event) {
    const bool again = stopped.exchange(true);
    {
        const std::lock_guard lock(runningJob);
        if (job_) TerminateJobObject(job_, 1);
    }
    if (pending == 0 || again) return FALSE;  // Windows ends us
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) Sleep(4000);  // the console goes when this returns
    return TRUE;
}
void nowRunning(HANDLE job) {
    const std::lock_guard lock(runningJob);
    job_ = job;
}

std::wstring wide(const std::string& s) { return fs::path(s).wstring(); }

// The inverse of what CommandLineToArgvW and the C runtime do.
std::wstring quote(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == a.npos) return a;
    std::wstring o = L"\"";
    std::size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        o.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        o += c;
    }
    o.append(slashes * 2, L'\\');
    return o + L"\"";
}

// Our environment with the changes applied. Windows ignores the case of names.
std::wstring environmentBlock(const Environment& env) {
    auto less = [](const std::wstring& a, const std::wstring& b) { return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN; };
    std::map<std::wstring, std::wstring, decltype(less)> all(less);
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (const wchar_t* p = block; *p; p += wcslen(p) + 1) {
            const std::wstring l = p;
            if (const auto e = l.find(L'=', 1); e != l.npos) all[l.substr(0, e)] = l.substr(e + 1);
        }
        FreeEnvironmentStringsW(block);
    }
    for (const auto& [k, v] : env) {
        if (v) all[wide(k)] = wide(*v);
        else all.erase(wide(k));
    }
    std::wstring o;
    for (const auto& [k, v] : all) o += k + L"=" + v + L'\0';
    return o + L'\0';
}

}  // namespace

RunResult run(const std::vector<std::string>& argv, const fs::path& cwd, std::chrono::seconds timeout, const Environment& env, bool withErrors, std::size_t maxOutput) {
    stopIfAsked();
    RunResult r;
    std::wstring line;
    for (const auto& a : argv) line += (line.empty() ? L"" : L" ") + quote(wide(a));
    // Without a directory, CreateProcess would look in the current one before PATH.
    std::wstring program = argv.empty() ? L"" : wide(argv[0]);
    if (program.find_first_of(L"/\\:") == program.npos) {
        const wchar_t* path = _wgetenv(L"PATH");
        wchar_t found[32768];
        const DWORD n = SearchPathW(path ? path : L"", program.c_str(), L".exe", 32768, found, nullptr);
        if (n == 0 || n >= 32768) return r;
        program = found;
    } else program.clear();

    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle readEnd, writeEnd;
    if (!CreatePipe(readEnd.out(), writeEnd.out(), &inherit, 0)) return r;
    SetHandleInformation(readEnd.get(), HANDLE_FLAG_INHERIT, 0);
    Handle null(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));

    // The job takes grandchildren down with the program when time is up.
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limit, sizeof limit);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = null.get();
    si.hStdOutput = writeEnd.get();
    si.hStdError = withErrors ? writeEnd.get() : null.get();
    PROCESS_INFORMATION pi{};
    std::wstring block = environmentBlock(env);
    // A test binary with a missing DLL must fail, not wait for somebody to press OK.
    const UINT before = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const BOOL ok = CreateProcessW(program.empty() ? nullptr : program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                   block.data(), cwd.empty() ? nullptr : fs::path(cwd).make_preferred().c_str(), &si, &pi);
    SetErrorMode(before);
    writeEnd.close();
    if (!ok) return r;
    r.started = true;
    Handle process(pi.hProcess), thread(pi.hThread);
    AssignProcessToJobObject(job.get(), process.get());
    nowRunning(job.get());
    if (stopped) TerminateJobObject(job.get(), 1);
    ResumeThread(thread.get());

    // Pipes cannot be waited for with a timeout, so another thread reads.
    std::atomic<bool> tooMuch = false;
    std::thread reader([&] {
        char buf[65536];
        DWORD got = 0;
        while (ReadFile(readEnd.get(), buf, sizeof buf, &got, nullptr) && got) {
            if (tooMuch) continue;
            r.out.append(buf, got);
            if (r.out.size() > maxOutput) { tooMuch = true; TerminateJobObject(job.get(), 1); }
        }
    });
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(timeout).count();
    if (WaitForSingleObject(process.get(), static_cast<DWORD>(ms)) != WAIT_OBJECT_0) {
        r.timedOut = true;
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(process.get(), INFINITE);
    }
    DWORD code = 0;
    GetExitCodeProcess(process.get(), &code);
    r.code = static_cast<int>(code);
    nowRunning(nullptr);
    job.close();  // ends anything left behind that still holds the pipe
    reader.join();
    r.timedOut |= tooMuch;
    stopIfAsked();
    return r;
}

void stopTogether() { SetConsoleCtrlHandler(stopBoth, TRUE); }

Pending::Pending() { ++pending; }
Pending::~Pending() {
    if (--pending == 0 && stopped) ExitProcess(static_cast<UINT>(STATUS_CONTROL_C_EXIT));
}
void stopIfAsked() {
    if (stopped) throw Stopped();
}

std::string systemName() {
    SYSTEM_INFO s{};
    GetNativeSystemInfo(&s);
    return s.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ? "Windows arm64" : s.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? "Windows x86_64" : "Windows x86";
}

bool isExecutable(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec) && foldCase(p.extension().string()) == ".exe";
}

}  // namespace rsnr
