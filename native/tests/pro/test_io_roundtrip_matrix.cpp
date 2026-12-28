// Frame native CPU I/O round-trip, corruption, and real-fixture contract matrix.
// Standalone C++23: link this translation unit against frame_test_core + meshoptimizer.
// Build/run instructions, capability boundaries and active failures: work/pro-w3a-io-matrix.md.
// All checks are active under NDEBUG. A failure is never an expected-pass allowlist entry.
// Linux fork/wait4 watchdogs are required for malformed inputs; no renderer/GPU dependency.
// Exit 0: all selected cases pass; 1: contract failures; 2: infrastructure failure.
#include <bit>
#include <cstdint>
#include <utility>
#include <iostream>

// Process isolation and JSON reporting for the I/O contract matrix.
#include <chrono>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <cerrno>
#include <cstring>
#include <limits>
#if defined(__linux__)
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#undef near
#undef far
#endif

namespace matrix_runner {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Body = std::function<void()>;
using CaseList = std::vector<std::pair<std::string, Body>>;
constexpr std::uint64_t fixtureLimitBytes = 30'000'000;
constexpr std::uint64_t MiB = 1024 * 1024;
struct InfrastructureError : std::runtime_error { using std::runtime_error::runtime_error; };

std::string jsonString(std::string_view text) {
    std::ostringstream s;
    s << '"';
    for (unsigned char c : text) {
        switch (c) {
        case '"': s << "\\\""; break;
        case '\\': s << "\\\\"; break;
        case '\b': s << "\\b"; break;
        case '\f': s << "\\f"; break;
        case '\n': s << "\\n"; break;
        case '\r': s << "\\r"; break;
        case '\t': s << "\\t"; break;
        default:
            if (c < 32) s << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(c) << std::dec;
            else s << char(c);
        }
    }
    s << '"';
    return s.str();
}

struct Limits {
    unsigned wallMs = 90'000;
    std::uint64_t addressBytes = 3 * 1024 * MiB;
    std::uint64_t maxRssKiB = 0;
    std::uint64_t fileBytes = 128 * MiB;
};
struct TestCase {
    std::string id;
    std::string group;
    Body body;
    Limits limits;
};
struct Result {
    std::string id, group, status, message, log;
    double elapsedMs = 0, cpuMs = 0;
    std::uint64_t peakRssKiB = 0;
    int signal = 0, exitCode = 0;
};

std::string readLog(const fs::path& path, size_t limit = 8192) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::string text(limit, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(in.gcount()));
    if (in.peek() != std::char_traits<char>::eof()) text += "\n[child log truncated at 8192 bytes]";
    return text;
}

#if defined(__linux__) || defined(_WIN32)
struct Packet {
    std::uint32_t magic = 0x49334d58;
    std::uint32_t code = 0;
    std::uint32_t length = 0;
    char message[3000]{};
};
static_assert(sizeof(Packet) < 4096);
#endif

#if defined(__linux__)
bool setLimit(int resource, std::uint64_t value) {
    const rlimit r{static_cast<rlim_t>(value), static_cast<rlim_t>(value)};
    return ::setrlimit(resource, &r) == 0;
}

// Fork before constructing JobSystem: no worker, mutex or active importer is
// inherited from the parent. Each child has its own output and temporary files.
Result isolated(const TestCase& test, const fs::path& logFile) {
    Result r;
    r.id = test.id; r.group = test.group;
    int descriptors[2];
    if (::pipe(descriptors) != 0) throw std::runtime_error("pipe: " + std::string(std::strerror(errno)));
    std::cout.flush(); std::cerr.flush();
    const auto started = Clock::now();
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(descriptors[0]); ::close(descriptors[1]);
        throw std::runtime_error("fork: " + std::string(std::strerror(errno)));
    }
    if (pid == 0) {
        ::close(descriptors[0]);
        Packet p;
        auto fail = [&](unsigned code, const char* text) {
            p.code = code;
            p.length = static_cast<std::uint32_t>(std::min(std::strlen(text), sizeof(p.message) - 1));
            std::memcpy(p.message, text, p.length);
        };
        const int log = ::open(logFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (log < 0 || ::dup2(log, STDOUT_FILENO) < 0 || ::dup2(log, STDERR_FILENO) < 0) {
            fail(3, "Cannot redirect child output");
        } else {
            ::close(log);
            const bool limitsOk = setLimit(RLIMIT_CORE, 0) &&
                setLimit(RLIMIT_AS, test.limits.addressBytes) &&
                setLimit(RLIMIT_CPU, (test.limits.wallMs + 999) / 1000 + 1) &&
                setLimit(RLIMIT_FSIZE, test.limits.fileBytes);
            if (!limitsOk) fail(3, "Cannot enforce child resource limits");
            else {
                try { test.body(); }
                catch (const InfrastructureError& e) { fail(3, e.what()); }
                catch (const std::bad_alloc&) { fail(2, "Importer escaped with std::bad_alloc under the address-space budget"); }
                catch (const std::exception& e) { fail(1, e.what()); }
                catch (...) { fail(1, "Unexpected non-standard exception"); }
            }
        }
        std::cout.flush(); std::cerr.flush();
        const char* data = reinterpret_cast<const char*>(&p);
        size_t sent = 0;
        while (sent < sizeof(p)) {
            const auto n = ::write(descriptors[1], data + sent, sizeof(p) - sent);
            if (n > 0) sent += static_cast<size_t>(n);
            else if (errno != EINTR) break;
        }
        ::close(descriptors[1]);
        ::_exit(p.code == 0 ? 0 : (p.code == 3 ? 2 : 1));
    }
    ::close(descriptors[1]);
    int status = 0;
    rusage usage{};
    bool timedOut = false;
    for (;;) {
        const auto w = ::wait4(pid, &status, WNOHANG, &usage);
        if (w == pid) break;
        if (w < 0 && errno != EINTR) {
            ::kill(pid, SIGKILL);
            while (::wait4(pid, &status, 0, &usage) < 0 && errno == EINTR) {}
            ::close(descriptors[0]);
            throw std::runtime_error("wait4 failed");
        }
        if (Clock::now() - started > std::chrono::milliseconds(test.limits.wallMs)) {
            timedOut = true;
            ::kill(pid, SIGKILL);
            while (::wait4(pid, &status, 0, &usage) < 0 && errno == EINTR) {}
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    r.elapsedMs = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    r.cpuMs = 1000.0 * (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
        (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1000.0;
    r.peakRssKiB = static_cast<std::uint64_t>(usage.ru_maxrss);
    Packet p;
    size_t received = 0;
    while (received < sizeof(p)) {
        const auto n = ::read(descriptors[0], reinterpret_cast<char*>(&p) + received, sizeof(p) - received);
        if (n > 0) received += static_cast<size_t>(n);
        else if (n == 0 || errno != EINTR) break;
    }
    ::close(descriptors[0]);
    r.log = readLog(logFile);
    if (timedOut) {
        r.status = "TIMEOUT";
        r.message = "Wall watchdog exceeded " + std::to_string(test.limits.wallMs) + " ms; child killed and reaped";
    } else if (WIFSIGNALED(status)) {
        r.status = "CRASH"; r.signal = WTERMSIG(status);
        r.message = "Child terminated by signal " + std::to_string(r.signal);
    } else if (!WIFEXITED(status) || received != sizeof(p) || p.magic != Packet{}.magic || p.length >= sizeof(p.message)) {
        r.status = "ERROR"; r.message = "Child exited without a complete result packet";
    } else {
        r.exitCode = WEXITSTATUS(status);
        r.status = (p.code == 0 && r.exitCode == 0) ? "PASS" : (p.code == 3 ? "ERROR" : "FAIL");
        r.message.assign(p.message, p.length);
    }
    if (test.limits.maxRssKiB && r.peakRssKiB > test.limits.maxRssKiB) {
        if (r.status == "PASS") r.status = "FAIL";
        r.message += "; peak RSS " + std::to_string(r.peakRssKiB) + " KiB exceeds tiny-input budget " +
            std::to_string(test.limits.maxRssKiB) + " KiB";
    }
    return r;
}

void verifyIsolation(const fs::path& temp) {
    auto verify = [&](std::string id, Body fn, std::string expected, unsigned wallMs = 1000) {
        TestCase t{id, "harness", std::move(fn), {wallMs, 128 * MiB, 0, MiB}};
        const auto r = isolated(t, temp / (id + ".log"));
        if (r.status != expected) throw std::runtime_error("Isolation self-check " + id + ": expected " + expected + ", got " + r.status + " " + r.message);
    };
    verify("control-pass", [] {}, "PASS");
    verify("control-failure", [] { throw std::runtime_error("intentional harness assertion"); }, "FAIL");
    verify("control-signal", [] { ::raise(SIGABRT); }, "CRASH");
    verify("control-timeout", [] { for (;;) ::pause(); }, "TIMEOUT", 100);
    verify("control-allocation", [] { std::vector<unsigned char> data(1024 * MiB); data.back() = 1; }, "FAIL");
}
#elif defined(_WIN32)
struct WinChildConfig {
    fs::path repo;
    fs::path tempRoot;
    unsigned fixtureTimeoutMs = 90'000;
};
WinChildConfig gWinChildConfig;

std::wstring quoteWinArg(const std::wstring& s) {
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t ch : s) {
        if (ch == L'\\') { ++backslashes; }
        else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(ch);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(0, n)), L'\0');
    if (n > 0) ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

Result isolatedWinSpawn(const std::string& id, const std::string& group, const Limits& limits,
                        const std::wstring& childArgFlag, const fs::path& logFile) {
    Result r;
    r.id = id; r.group = group;
    std::cout.flush(); std::cerr.flush();
    wchar_t exePath[32768]{};
    const DWORD exeLen = ::GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
    if (exeLen == 0 || exeLen >= std::size(exePath)) throw std::runtime_error("GetModuleFileNameW failed");
    const fs::path pktFile = logFile.parent_path() / (logFile.filename().string() + ".pkt");
    { std::error_code ec; fs::remove(pktFile, ec); }

    std::wstring cmd = quoteWinArg(std::wstring(exePath, exeLen));
    cmd += L" " + childArgFlag;
    cmd += L" " + quoteWinArg(L"--repo-root=" + gWinChildConfig.repo.wstring());
    cmd += L" " + quoteWinArg(L"--win-temp=" + gWinChildConfig.tempRoot.wstring());
    cmd += L" " + quoteWinArg(L"--win-pkt=" + pktFile.wstring());
    cmd += L" --fixture-timeout-ms=" + std::to_wstring(gWinChildConfig.fixtureTimeoutMs);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hLog = ::CreateFileW(logFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hLog == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create child log file");

    HANDLE hJob = ::CreateJobObjectW(nullptr, nullptr);
    if (!hJob) { ::CloseHandle(hLog); throw std::runtime_error("CreateJobObjectW failed"); }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
    jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    jeli.ProcessMemoryLimit = static_cast<SIZE_T>(limits.addressBytes);
    if (!::SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli))) {
        ::CloseHandle(hJob); ::CloseHandle(hLog);
        throw std::runtime_error("SetInformationJobObject failed");
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = INVALID_HANDLE_VALUE;
    si.hStdOutput = hLog;
    si.hStdError  = hLog;
    PROCESS_INFORMATION pi{};
    const auto started = Clock::now();
    const BOOL ok = ::CreateProcessW(
        nullptr, cmd.data(), nullptr, nullptr, TRUE,
        CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    ::CloseHandle(hLog);
    if (!ok) {
        ::CloseHandle(hJob);
        throw std::runtime_error("CreateProcessW failed: " + std::to_string(::GetLastError()));
    }
    if (!::AssignProcessToJobObject(hJob, pi.hProcess)) {
        ::TerminateProcess(pi.hProcess, 1);
        ::CloseHandle(pi.hThread); ::CloseHandle(pi.hProcess); ::CloseHandle(hJob);
        throw std::runtime_error("AssignProcessToJobObject failed");
    }
    ::ResumeThread(pi.hThread);
    ::CloseHandle(pi.hThread);

    const DWORD waitRes = ::WaitForSingleObject(pi.hProcess, limits.wallMs);
    bool timedOut = false;
    if (waitRes == WAIT_TIMEOUT) {
        timedOut = true;
        ::TerminateJobObject(hJob, 124);
        ::WaitForSingleObject(pi.hProcess, 5000);
    }
    r.elapsedMs = std::chrono::duration<double, std::milli>(Clock::now() - started).count();

    FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
    if (::GetProcessTimes(pi.hProcess, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
        auto toMs = [](FILETIME ft) -> double {
            ULARGE_INTEGER u{}; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
            return static_cast<double>(u.QuadPart) / 10000.0;
        };
        r.cpuMs = toMs(ftKernel) + toMs(ftUser);
    }
    PROCESS_MEMORY_COUNTERS pmc{};
    if (::GetProcessMemoryInfo(pi.hProcess, &pmc, sizeof(pmc))) {
        r.peakRssKiB = static_cast<std::uint64_t>(pmc.PeakWorkingSetSize / 1024u);
    }
    DWORD exitCode = 0;
    ::GetExitCodeProcess(pi.hProcess, &exitCode);
    ::CloseHandle(pi.hProcess);
    ::CloseHandle(hJob);

    Packet p{};
    bool gotPacket = false;
    {
        std::ifstream pin(pktFile, std::ios::binary);
        if (pin && pin.read(reinterpret_cast<char*>(&p), sizeof(p)) && pin.gcount() == sizeof(p) &&
            p.magic == Packet{}.magic && p.length < sizeof(p.message)) {
            gotPacket = true;
        }
        std::error_code ec; fs::remove(pktFile, ec);
    }
    r.log = readLog(logFile);
    if (timedOut) {
        r.status = "TIMEOUT";
        r.message = "Wall watchdog exceeded " + std::to_string(limits.wallMs) + " ms; child job terminated";
    } else if (!gotPacket && (exitCode >= 0x80000000u || exitCode == 3u)) {
        r.status = "CRASH";
        r.signal = static_cast<int>(exitCode);
        r.message = "Child crashed with exit code " + std::to_string(exitCode);
    } else if (!gotPacket) {
        r.status = "ERROR";
        r.message = "Child exited without a complete result packet (exitCode=" + std::to_string(exitCode) + ")";
    } else {
        r.exitCode = static_cast<int>(exitCode);
        r.status = (p.code == 0 && exitCode == 0) ? "PASS" : (p.code == 3 ? "ERROR" : "FAIL");
        r.message.assign(p.message, p.length);
    }
    if (limits.maxRssKiB && r.peakRssKiB > limits.maxRssKiB) {
        if (r.status == "PASS") r.status = "FAIL";
        r.message += "; peak RSS " + std::to_string(r.peakRssKiB) + " KiB exceeds tiny-input budget " +
            std::to_string(limits.maxRssKiB) + " KiB";
    }
    return r;
}

Result isolated(const TestCase& test, const fs::path& logFile) {
    return isolatedWinSpawn(test.id, test.group, test.limits,
                            quoteWinArg(L"--win-child-id=" + utf8ToWide(test.id)), logFile);
}

void verifyIsolation(const fs::path& temp) {
    auto verify = [&](std::string id, std::string expected, unsigned wallMs = 1000) {
        const Limits lim{wallMs, 128 * MiB, 0, MiB};
        const auto r = isolatedWinSpawn(id, "harness", lim,
                                        quoteWinArg(L"--win-selftest=" + utf8ToWide(id)),
                                        temp / (id + ".log"));
        if (r.status != expected) {
            throw std::runtime_error("Isolation self-check " + id + ": expected " + expected + ", got " + r.status + " " + r.message);
        }
    };
    verify("control-pass", "PASS", 5000);
    verify("control-failure", "FAIL", 5000);
    verify("control-signal", "CRASH", 5000);
    verify("control-timeout", "TIMEOUT", 250);
    verify("control-allocation", "FAIL", 5000);
}
#endif

std::string resultJson(const Result& r) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(3)
        << "{\"id\":" << jsonString(r.id) << ",\"group\":" << jsonString(r.group)
        << ",\"status\":" << jsonString(r.status) << ",\"message\":" << jsonString(r.message)
        << ",\"elapsed_ms\":" << r.elapsedMs << ",\"cpu_ms\":" << r.cpuMs
        << ",\"peak_rss_kib\":" << r.peakRssKiB << ",\"signal\":" << r.signal
        << ",\"exit_code\":" << r.exitCode << ",\"log\":" << jsonString(r.log) << '}';
    return out.str();
}

struct Options {
    fs::path repo = fs::current_path();
    fs::path json;
    std::string filter, exact;
    unsigned fixtureTimeoutMs = 90'000;
    bool list = false, keepTemp = false, selfTestOnly = false;
#if defined(_WIN32)
    std::string winChildId;
    std::string winSelfTest;
    fs::path winTemp;
    fs::path winPkt;
#endif
};
Options parseOptions(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a.starts_with("--repo-root=")) o.repo = a.substr(12);
        else if (a.starts_with("--json=")) o.json = a.substr(7);
        else if (a.starts_with("--filter=")) o.filter = a.substr(9);
        else if (a.starts_with("--case=")) o.exact = a.substr(7);
#if defined(_WIN32)
        else if (a.starts_with("--win-child-id=")) o.winChildId = a.substr(15);
        else if (a.starts_with("--win-selftest=")) o.winSelfTest = a.substr(15);
        else if (a.starts_with("--win-temp=")) o.winTemp = a.substr(11);
        else if (a.starts_with("--win-pkt=")) o.winPkt = a.substr(10);
#endif
        else if (a.starts_with("--fixture-timeout-ms=")) {
            size_t consumed = 0;
            const auto value = std::stoul(a.substr(21), &consumed);
            if (consumed != a.size() - 21 || value < 100 || value > 3'600'000) throw std::runtime_error("Invalid fixture timeout");
            o.fixtureTimeoutMs = static_cast<unsigned>(value);
        } else if (a == "--list") o.list = true;
        else if (a == "--keep-temp") o.keepTemp = true;
        else if (a == "--self-test") o.selfTestOnly = true;
        else if (a == "--help") {
            std::cout << "Frame I/O matrix (C++23 CPU core, Linux process isolation)\n"
                "  --repo-root=PATH        repository with real fixtures and index.html\n"
                "  --json=PATH             write full structured result (stdout is JSONL)\n"
                "  --filter=SUBSTRING      run matching IDs; unmatched filter exits 2\n"
                "  --case=ID               run one exact, deterministic reproducer\n"
                "  --fixture-timeout-ms=N  corpus wall watchdog (100..3600000, default 90000)\n"
                "  --list                  list discovered cases; does not qualify execution\n"
                "  --keep-temp             retain isolated child files for diagnosis\n"
                "  --self-test             verify pass/failure/signal/timeout/allocation isolation\n"
                "Exit: 0 all selected cases pass; 1 contract failures/crashes/timeouts; 2 infrastructure error.\n";
            std::exit(0);
        } else throw std::runtime_error("Unknown option: " + a);
    }
    o.repo = fs::absolute(o.repo).lexically_normal();
    if (!fs::is_regular_file(o.repo / "native/src/io/hash_codec.cpp") || !fs::is_regular_file(o.repo / "index.html"))
        throw std::runtime_error("--repo-root must point to a complete Frame checkout");
    if (!o.exact.empty() && !o.filter.empty()) throw std::runtime_error("Use either --case or --filter");
    return o;
}

struct TempDirectory {
    fs::path path;
    bool keep = false;
    ~TempDirectory() { if (!keep) { std::error_code ec; fs::remove_all(path, ec); } }
};
} // namespace matrix_runner


// Synthetic I/O contracts. Each registered function is independently isolated by the harness.
#include "core/job_system.hpp"
#include "core/utf8_path.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_patch.hpp"
#include "io/hash_codec.hpp"
#include "io/gzip_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/gltf_io.hpp"
#include "io/extra_io.hpp"
#include "io/step_io.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace rt {
using namespace frame;
using Case = std::pair<std::string, std::function<void()>>;
void expect(bool ok, const std::string& message) { if (!ok) throw std::runtime_error(message); }
std::string number(double v) { std::ostringstream s; s << std::setprecision(17) << v; return s.str(); }
void near(double a, double b, double tolerance, const std::string& what) {
    expect(std::isfinite(a) && std::isfinite(b) && std::abs(a-b) <= tolerance,
           what + ": expected=" + number(a) + ", actual=" + number(b) + ", tolerance=" + number(tolerance));
}
void sameVec(Vec3d a, Vec3d b, double tol, const std::string& what) {
    near(a.x,b.x,tol,what+".x"); near(a.y,b.y,tol,what+".y"); near(a.z,b.z,tol,what+".z");
}
void sameMatrix(const Mat4d& a, const Mat4d& b, const std::string& what) {
    for (unsigned i=0;i<16;++i) near(a.m[i],b.m[i],2e-12*std::max(1.0,std::abs(a.m[i])),what+"["+std::to_string(i)+"]");
}
std::vector<u8> bytes(const std::string& s) { return {s.begin(),s.end()}; }
void writeBytes(const std::filesystem::path& path, std::span<const u8> data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path,std::ios::binary);
    expect(bool(out),"create temporary fixture " + pathToUtf8(path));
    out.write(reinterpret_cast<const char*>(data.data()),static_cast<std::streamsize>(data.size()));
    expect(bool(out),"write temporary fixture " + pathToUtf8(path));
}
struct Bundle {
    JobSystem jobs{1};
    SceneStore scene;
    std::vector<CanonicalMesh> meshes;
    ViewportCamera viewport;
    Bundle() { scene.setCanonicalMeshesRef(&meshes); }
};
Guid128 guid(u64 n) { return Guid128::fromSeed(0x573341000000ull+n); }
EntityId add(Bundle& b, const std::string& name, u64 n, EntityKind kind,
             EntityId parent=EntityId::invalid(), Mat4d local=Mat4d::identity()) {
    EntityCreateDesc d; d.name=name; d.guid=guid(n); d.kind=kind; d.parent=parent; d.local=local;
    return b.scene.createEntity(d);
}
CanonicalMesh tetra() {
    CanonicalMesh m; m.name="Asymmetric tetrahedron";
    m.positions={{0,0,0},{.016f,0,0},{0,.027f,0},{0,0,.043f}};
    m.indices={0,2,1, 0,1,3, 0,3,2, 1,2,3};
    m.creaseAngleDeg=37.125f;
    std::vector<Vec2f> corners={{.02f,.03f},{.9f,.04f},{.2f,.8f}, {.11f,.22f},{.87f,.1f},{.7f,.76f},
                              {.12f,.09f},{.9f,.19f},{.51f,.97f}, {.01f,.51f},{.62f,.4f},{.89f,.92f}};
    m.computeCreaseNormals(corners); m.hasAuthoredUv=true; m.recomputeBounds();
    return m;
}
void makeExchange(Bundle& b, bool reflected=false, bool rich=false) {
    // Explicit deterministic identity, four-level hierarchy, non-orthogonal affine frames and independent pivots.
    Mat4d a=Mat4d::translation({.10234567890123,-.06345678901234,.02123456789012});
    a.m[4]=.125; a.m[8]=-.03125; a.m[9]=.0625;
    auto g0=add(b,"Assembly",1,EntityKind::Group,EntityId::invalid(),a);
    auto g1=add(b,"Subassembly",2,EntityKind::Group,g0,Mat4d::translation({.01,.02,-.03}));
    auto g2=add(b,"Fixture",3,EntityKind::Group,g1,Mat4d::scale({1.25,.875,1.125}));
    b.scene.setLocalPivot(g0,Mat4d::translation({.007123456789012,.008234567890123,-.009345678901234}));
    MaterialRecord red; red.uid=guid(101); red.name="Red PBR"; red.h=0; red.s=100; red.l=50; red.rough=23; red.metal=41;
    MaterialRecord blue=red; blue.uid=guid(102); blue.name="Blue masked PBR"; blue.h=240; blue.rough=68; blue.metal=7;
    if (rich) {
        TextureAssetRecord asset; asset.uid=guid(201); asset.path=""; // Embedded assets use bytes; external assets below retain paths.
        expect(hash::decodeBase64Url("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Y9ZlWQAAAAASUVORK5CYII=",asset.encodedBytes),"decode embedded PNG fixture");
        asset.width=asset.height=1;
        const u32 ai=b.scene.addTextureAsset(asset);
        for (u32 slot=0;slot<kMapSlotCount;++slot) { red.mapAssets[slot]=ai; red.mapGuids[slot]=asset.uid; }
        TextureAssetRecord external; external.uid=guid(202); external.path="textures/внешняя.png";
        const u32 extIndex=b.scene.addTextureAsset(external); blue.mapAssets[kMapColor]=extIndex; blue.mapGuids[kMapColor]=external.uid;
        red.emm=3.5; red.bump=2.5; red.opacityChannel=3; red.roughChannel=1; red.metalChannel=2; red.aoChannel=0;
        red.alphaMode=2; red.alphaCutoff=31; red.aoStrength=71; red.heightBump=1.5; red.normalY=-1; red.ior=1.61; red.sss=8; red.sssRadius=.25;
    }
    const u32 mi0=b.scene.addMaterial(red), mi1=b.scene.addMaterial(blue);
    b.meshes.push_back(tetra());
    auto mesh=add(b,"Модель — tetrahedron",4,EntityKind::Mesh,g2,reflected?Mat4d::scale({-1,1,1}):Mat4d::identity());
    b.scene.setMeshIndex(mesh,0,b.meshes[0].sphere); b.scene.setEntityMaterial(mesh,mi0);
    Mat4d pivot=Mat4d::translation({.003456789012345,.007654321098765,.005555555555555}); pivot.m[4]=.0625;
    b.scene.setLocalPivot(mesh,pivot);
    b.scene.setMaterialTags(mesh,{{guid(301),mi0,{},{}},{guid(302),mi1,{1,3},{}}});
    b.scene.applyMaterialTagsToMesh(mesh,b.meshes[0]);
    b.meshes[0].hasCustomUvProjection=true;
    b.meshes[0].uvProjectionMatrix=Mat4d::translation({.01,.02,.03});
    b.meshes[0].uvProjectionMatrix.m[4]=.125;
    b.scene.evaluateHierarchy(b.jobs);
}
void makeRich(Bundle& b) {
    makeExchange(b,false,true);
    const auto mesh=b.scene.findByGuid(guid(4));
    auto patch=add(b,"Organic Patch",5,EntityKind::SplinePatch);
    SplinePatchParams pp; pp.mode=SplinePatchMode::Organic; pp.subdiv=4; pp.autoLod=false;
    pp.hasPatchUV=true; pp.patchUV.byIndex={{{0,0},{1,0},{1,1},{0,1}}};
    pp.patchUV.byKey["cell-witness"]={{.1f,.2f},{.3f,.4f}};
    b.scene.setSplinePatchParams(patch,pp);
    auto spline=add(b,"Editable cage",6,EntityKind::Spline,patch);
    SplineNodeData sd; sd.cage=makeTestCurvedCubeCage(.011f,.0025f);
    sd.cage.approxAngle=7.25; sd.cage.nextId=1001;
    sd.cage.freeHandles.push_back({0,{.001,.002,.003},{-.002,.001,-.003}});
    if (!sd.cage.segments.empty()) { sd.cage.segments[0].approxAngle=5.5; sd.cage.segments[0].hasSoft=true; sd.cage.segments[0].soft=true; }
    b.scene.setSplineData(spline,sd);
    auto camera=add(b,"Camera authoring",7,EntityKind::Camera,EntityId::invalid(),Mat4d::translation({.4,.5,.6}));
    CameraParams cp; cp.resX=1234; cp.resY=567; cp.samples=19; cp.fovDeg=53.125; cp.nearClip=.002; cp.farClip=3000;
    cp.realtime=false; cp.realtimeDuringNav=false; cp.projection="orthographic"; cp.environment="off";
    b.scene.setCameraParams(camera,cp);
    auto light=add(b,"Point light",8,EntityKind::Light,EntityId::invalid(),Mat4d::translation({1,2,3}));
    LightParams lp; lp.kind=LightKind::Point; lp.intensity=3.25f; lp.radius=.125f; lp.color={1,1,1}; lp.showHelper=false;
    b.scene.setLightParams(light,lp);
    auto empty=add(b,"Empty authoring group",9,EntityKind::Group);
    b.scene.setVisible(empty,false); b.scene.setEnabled(empty,false);
    auto& curv=b.scene.ensureCurvatureTag(mesh); curv.mode=CurvatureMode::Gaussian; curv.smooth=.0007; curv.angleDeg=17; curv.deviation=.0002; curv.maskedFaces={0,2};
    auto& morph=b.scene.ensureMorphTag(mesh); morph.uid=guid(401).toHex(); morph.mode=MorphMode::Modelling;
    morph.capturePolygonRest(b.meshes[0]);
    MorphPose pose; pose.id="pose-a"; pose.name="Asymmetric smile"; pose.weight=0; pose.minWeight=-.5; pose.maxWeight=1.5;
    pose.deltas={{0,{.0003f,.0002f,-.0001f}}}; morph.poses.push_back(pose); morph.activePoseId=pose.id;
    auto& physics=b.scene.ensurePhysicsTag(spline); physics.enabled=false; physics.gravity={.2,-4.5,.1}; physics.damping=.93;
    physics.vertexMass=2.5; physics.namedMasses={{sd.cage.vertices[0].id,0}}; physics.vertexMasses.assign(sd.cage.vertices.size(),2.5); physics.vertexMasses[0]=0;
    physics.iterations=9; physics.groundY=-.25; physics.colliderEntityGuids={guid(4)};
    b.scene.animation().setKey(guid(8),AnimChannelKind::LightIntensity,0,3.25,InterpMode::Linear);
    b.scene.animation().setKey(guid(8),AnimChannelKind::LightIntensity,90,7.5,InterpMode::Step);
    b.scene.animation().setPropertyKey(guid(7),"camera.fov",0,53.125,InterpMode::Linear);
    b.scene.animation().setPropertyKey(guid(7),"camera.fov",90,75.5,InterpMode::CubicBezier);
    auto* track=b.scene.animation().findTrack(guid(7),AnimChannelKind::CustomProperty,"camera.fov");
    expect(track!=nullptr,"create camera track");
    track->keys[1].autoTangent=false; track->keys[1].hasInTangent=true; track->keys[1].inTangent={-7,1.25};
    track->keys[0].autoTangent=false; track->keys[0].hasOutTangent=true; track->keys[0].outTangent={4,.75};
    auto& timeline=b.scene.animation().timeline(); timeline.endFrame=137; timeline.currentFrame=37; timeline.loop=false;
    b.scene.setSavedShadingMode(8); b.scene.setSavedDisplayUnit(1);
    b.viewport.setTargetAndAngles({12.34567890123,4.56789012345,-2.67890123456},.625,.375,7.125);
    b.viewport.setRollRad(.125); b.viewport.setFovDeg(51);
    UnknownHashRecord unknown; unknown.id=guid(9001); unknown.type=0; unknown.encoding=0;
    unknown.rawPayload={0,255,'F','u','t','u','r','e',0,1,2,3}; b.scene.unknownHashRecords().push_back(unknown);
    UnknownHashRecord zipped; zipped.id=guid(9002); zipped.type=0; zipped.encoding=hash::kFlagZip;
    const std::vector<u8> raw(4096,0x63); expect(io::gzipCompress(raw,zipped.rawPayload),"gzip opaque HASH record");
    b.scene.unknownHashRecords().push_back(zipped);
    b.scene.documentation().setText("I/O round-trip: кириллица, UTF-8, opaque records",false);
    b.scene.animation().evaluateIntoScene(b.scene,timeline.currentFrame);
    b.scene.evaluateHierarchy(b.jobs);
    std::vector<u32> rebuilt; b.scene.evaluateCadGenerators(b.meshes,rebuilt,{}, {},&b.jobs);
    b.scene.evaluateHierarchy(b.jobs);
}
struct Triangle {
    std::array<Vec3d,3> p{};
    std::array<Vec2f,3> uv{};
    Vec3f color{};
    bool authoredUv=false;
    double rough=0,metal=0;
};
std::vector<Triangle> triangles(const Bundle& b) {
    std::vector<EvaluatedOccurrence> occurrences; b.scene.collectEvaluatedOccurrences(occurrences,false);
    std::vector<Triangle> result;
    for (const auto& occ:occurrences) {
        if (occ.meshIndex>=b.meshes.size()) continue;
        const auto& m=b.meshes[occ.meshIndex];
        expect(m.indices.size()%3==0,"triangle index length is divisible by three");
        for (size_t t=0;t<m.indices.size()/3;++t) {
            Triangle tri; tri.authoredUv=m.hasAuthoredUv;
            for (unsigned c=0;c<3;++c) {
                const unsigned cc=occ.world.determinant3x3()<0 && c?3-c:c;
                const u32 index=m.indices[t*3+cc]; expect(index<m.positions.size(),"valid geometry index");
                const auto p=m.positions[index]; tri.p[c]=occ.world.transformPoint({p.x,p.y,p.z});
                expect(std::isfinite(tri.p[c].x)&&std::isfinite(tri.p[c].y)&&std::isfinite(tri.p[c].z),"finite world coordinate");
                if (index<m.uvs.size()) tri.uv[c]=m.uvs[index];
            }
            u32 material=occ.materialId;
            if (t<m.triMaterialIds.size() && m.triMaterialIds[t] && m.triMaterialIds[t]<=m.materialPalette.size()) material=m.materialPalette[m.triMaterialIds[t]-1];
            if (material<b.scene.materials().size()) {
                const auto& mr=b.scene.materials()[material]; tri.color=MaterialRecord::hslToSrgb(mr.h,mr.s,mr.l); tri.rough=mr.rough; tri.metal=mr.metal;
            }
            result.push_back(tri);
        }
    }
    return result;
}
struct Metrics { Vec3d min{INFINITY,INFINITY,INFINITY},max{-INFINITY,-INFINITY,-INFINITY}; double volume=0,area=0; size_t triangles=0; };
Metrics metrics(const std::vector<Triangle>& tris) {
    Metrics m; m.triangles=tris.size();
    for (const auto& t:tris) {
        for (auto p:t.p) {
            m.min.x=std::min(m.min.x,p.x);m.min.y=std::min(m.min.y,p.y);m.min.z=std::min(m.min.z,p.z);
            m.max.x=std::max(m.max.x,p.x);m.max.y=std::max(m.max.y,p.y);m.max.z=std::max(m.max.z,p.z);
        }
        // Independent double-precision triangle integral, no importer-reported bbox or volume used.
        m.volume+=dot(t.p[0],cross(t.p[1],t.p[2]))/6.0;
        m.area+=length(cross(t.p[1]-t.p[0],t.p[2]-t.p[0]))*.5;
    }
    return m;
}
void compareGeometry(const Bundle& a,const Bundle& b,double tol=2e-7,bool exactTriangles=true) {
    const auto x=metrics(triangles(a)),y=metrics(triangles(b));
    expect(x.triangles>0,"source geometry is nonempty"); expect(y.triangles>0,"loaded geometry is nonempty");
    if (exactTriangles) expect(x.triangles==y.triangles,"triangle count: expected="+std::to_string(x.triangles)+", actual="+std::to_string(y.triangles));
    sameVec(x.min,y.min,tol,"world bbox minimum"); sameVec(x.max,y.max,tol,"world bbox maximum");
    near(x.area,y.area,std::max(1e-10,x.area*5e-5),"surface area");
    near(x.volume,y.volume,std::max(1e-12,std::abs(x.volume)*1e-4),"signed enclosed volume / winding");
}
void compareAppearance(const Bundle& a,const Bundle& b,bool checkUv,bool checkColors,bool checkPbr=false) {
    const auto aa=triangles(a),bb=triangles(b); expect(aa.size()==bb.size(),"appearance triangle count");
    std::vector<bool> used(bb.size());
    for (size_t i=0;i<aa.size();++i) {
        size_t match=bb.size(); unsigned shift=0;
        for (size_t j=0;j<bb.size()&&match==bb.size();++j) if (!used[j]) {
            for (unsigned k=0;k<3;++k) {
                bool fits=true;
                for (unsigned c=0;c<3;++c) fits&=length(aa[i].p[c]-bb[j].p[(c+k)%3])<2e-6;
                if (fits) { match=j;shift=k;break; }
            }
        }
        expect(match<bb.size(),"no orientation-preserving triangle correspondence for material/UV comparison"); used[match]=true;
        const auto& aTri=aa[i]; const auto& bTri=bb[match];
        if (checkUv) {
            expect(bTri.authoredUv,"authored UV flag lost");
            for (unsigned c=0;c<3;++c) { near(aTri.uv[c].x,bTri.uv[(c+shift)%3].x,2e-6,"corner U");near(aTri.uv[c].y,bTri.uv[(c+shift)%3].y,2e-6,"corner V"); }
        }
        if (checkColors) { near(aTri.color.x,bTri.color.x,.006,"face material red");near(aTri.color.y,bTri.color.y,.006,"face material green");near(aTri.color.z,bTri.color.z,.006,"face material blue"); }
        if (checkPbr) { near(aTri.rough,bTri.rough,.001,"roughness");near(aTri.metal,bTri.metal,.001,"metalness"); }
    }
}
void sameCage(const SplineCageData& a,const SplineCageData& b,const std::string& label) {
    expect(a.vertices.size()==b.vertices.size(),label+" vertex count");expect(a.segments.size()==b.segments.size(),label+" segment count");
    expect(a.sourceCells.size()==b.sourceCells.size(),label+" source cell count"); expect(a.sequences.size()==b.sequences.size(),label+" sequence count");
    expect(a.freeHandles.size()==b.freeHandles.size(),label+" free handle count"); near(a.approxAngle,b.approxAngle,1e-12,label+" approximation");
    for (size_t i=0;i<a.vertices.size();++i) { expect(a.vertices[i].id==b.vertices[i].id,label+" vertex ID");sameVec(a.vertices[i].pos,b.vertices[i].pos,2e-12,label+" control"); }
    for (size_t i=0;i<a.segments.size();++i) { const auto& x=a.segments[i];const auto& y=b.segments[i];
        expect(x.id==y.id&&x.a==y.a&&x.b==y.b&&x.sequence==y.sequence,label+" edge identity/connectivity");
        sameVec(x.ha,y.ha,2e-12,label+" handle a");sameVec(x.hb,y.hb,2e-12,label+" handle b");
        expect(x.hasSoft==y.hasSoft&&x.soft==y.soft&&x.hasBoundary==y.hasBoundary&&x.boundary==y.boundary,label+" edge flags");
        expect(x.approxAngle==y.approxAngle,label+" edge approximation");
    }
    for (size_t i=0;i<a.sequences.size();++i) {const auto& x=a.sequences[i];const auto& y=b.sequences[i];expect(x.id==y.id&&x.closed==y.closed&&x.first==y.first&&x.segments==y.segments,label+" sequence topology");}
    for (size_t i=0;i<a.sourceCells.size();++i) {expect(a.sourceCells[i].loops.size()==b.sourceCells[i].loops.size(),label+" cell loop count");
        for (size_t j=0;j<a.sourceCells[i].loops.size();++j) {const auto& x=a.sourceCells[i].loops[j];const auto& y=b.sourceCells[i].loops[j];expect(x.size()==y.size(),label+" cell loop length");
            for(size_t k=0;k<x.size();++k) expect(x[k].edge==y[k].edge&&x[k].reversed==y[k].reversed,label+" oriented source cell edge");}}
    for(size_t i=0;i<a.freeHandles.size();++i) {expect(a.freeHandles[i].vertex==b.freeHandles[i].vertex,label+" free handle owner");sameVec(a.freeHandles[i].in,b.freeHandles[i].in,2e-12,label+" free handle in");sameVec(a.freeHandles[i].out,b.freeHandles[i].out,2e-12,label+" free handle out");}
}
std::vector<u8> extractPlayerHash(std::span<const u8> data) {
    std::string s(data.begin(),data.end());
    expect(s.find("<meta name=\"frame-player\" content=\"1\">")!=std::string::npos,"authentic HTML Player shell marker");
    const std::string marker="<script type=\"application/octet-stream\" data-frame-player-bytes=\"0\">";
    std::vector<u8> hashBytes; size_t pos=0,blocks=0;
    while((pos=s.find(marker,pos))!=std::string::npos) { pos+=marker.size(); const auto end=s.find("</script>",pos); expect(end!=std::string::npos,"complete HTML data block");
        std::vector<u8> part;expect(hash::decodeBase64Url(std::string_view(s).substr(pos,end-pos),part),"HTML embedded base64 block");hashBytes.insert(hashBytes.end(),part.begin(),part.end());pos=end+9;++blocks; }
    expect(blocks>0&&!hashBytes.empty(),"HTML contains primary HASH bytes"); return hashBytes;
}
void hashRoundtrip(Bundle& a,Bundle& b,const std::string& transport,const std::filesystem::path& repo={},const std::filesystem::path& temp={}) {
    makeRich(a); std::vector<u8> packed; std::string error; hash::HashImportResult result;
    if (transport=="share") {
        std::string url;expect(hash::encodeSceneToShareUrl(a.scene,a.meshes,url,&a.viewport),"ShareURL export");
        expect(url.find("#scene=v1.")!=std::string::npos,"ShareURL v1 prefix");
        expect(hash::importShareUrlToScene(url,b.scene,b.meshes,b.jobs,result,.001,&b.viewport),"ShareURL import");return;
    }
    if (transport=="html") {
        // W4A-02 requires HTML Player export to embed every referenced external texture asset (and fail if missing).
        // Stage an isolated temporary application root with the fixture's UTF-8 external PNG companion so the repo stays clean.
        const auto htmlRoot = temp / "html-app-root";
        std::filesystem::create_directories(htmlRoot / "wasm");
        std::filesystem::create_directories(htmlRoot / "textures");
        std::filesystem::copy_file(repo / "index.html", htmlRoot / "index.html", std::filesystem::copy_options::overwrite_existing);
        std::filesystem::copy_file(repo / "wasm" / "frame-core.wasm", htmlRoot / "wasm" / "frame-core.wasm", std::filesystem::copy_options::overwrite_existing);
        std::vector<u8> extPng;
        expect(hash::decodeBase64Url("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Y9ZlWQAAAAASUVORK5CYII=", extPng), "decode external PNG fixture");
        writeBytes(htmlRoot / pathFromUtf8("textures/внешняя.png"), extPng);
        const auto prevCwd = std::filesystem::current_path();
        std::filesystem::current_path(htmlRoot);
        const bool ok = io::exportSceneToHtmlPlayerBytes(a.scene,a.meshes,packed,"Matrix кириллица",nullptr,&error);
        std::filesystem::current_path(prevCwd);
        expect(ok,"HTML Player export: "+error);
        packed=extractPlayerHash(packed);
    }
    else expect(hash::exportSceneToHash(a.scene,a.meshes,packed,1000,transport=="compressed",&a.viewport),"HASH export");
    hash::HashDocument doc;expect(hash::decodeHashBytes(packed,doc,&error),"HASH decode: "+error);
    expect(hash::importHashToScene(doc,b.scene,b.meshes,b.jobs,result,.001,&b.viewport),"HASH scene installation");
}
void compareHashProperty(const Bundle& a,const Bundle& b,const std::string& property) {
    const auto& x=a.scene; const auto& y=b.scene;
    if(property=="identity_hierarchy") {
        expect(x.count()==y.count(),"entity count: "+std::to_string(x.count())+" -> "+std::to_string(y.count()));
        for(size_t i=0;i<x.count();++i) {auto eid=y.findByGuid(x.guids()[i]);expect(eid.isValid(),"GUID lost: "+x.guids()[i].toHex());auto j=y.toDense(eid);
            expect(x.kinds()[i]==y.kinds()[j],"entity kind changed for "+x.names()[i]); expect(x.names()[i]==y.names()[j],"UTF-8 entity name lost");
            const auto xp=x.parentSlots()[i],yp=y.parentSlots()[j];
            expect((xp==kInvalidU32)==(yp==kInvalidU32),"parent existence changed"); if(xp!=kInvalidU32)expect(x.guids()[xp]==y.guids()[yp],"parent GUID changed");
            expect((x.flags()[i]&(kEntityVisible|kEntityEnabled))==(y.flags()[j]&(kEntityVisible|kEntityEnabled)),"visibility/enabled changed");
        }
    } else if(property=="float64_affine_pivots") {
        for(size_t i=0;i<x.count();++i) {auto id=y.findByGuid(x.guids()[i]);expect(id.isValid(),"affine owner exists");const auto j=y.toDense(id);
            sameMatrix(x.localTransforms()[i],y.localTransforms()[j],x.names()[i]+" local");sameMatrix(x.worldTransforms()[i],y.worldTransforms()[j],x.names()[i]+" world");sameMatrix(x.localPivots()[i],y.localPivots()[j],x.names()[i]+" separate pivot");}
    } else if(property=="geometry_bbox_volume") compareGeometry(a,b,3e-7);
    else if(property=="crease_uv_projection") {
        auto xId=x.findByGuid(guid(4)),yId=y.findByGuid(guid(4));expect(yId.isValid(),"mesh owner exists");
        const auto& xm=a.meshes.at(x.meshIndices().at(x.toDense(xId)));const auto& ym=b.meshes.at(y.meshIndices().at(y.toDense(yId)));
        near(xm.creaseAngleDeg,ym.creaseAngleDeg,1e-6,"creaseAngle");expect(ym.hasAuthoredUv,"authored UV flag");
        expect(xm.indices.size()==ym.indices.size(),"UV corner count");
        for(size_t k=0;k<xm.indices.size();++k){const auto u=xm.uvs.at(xm.indices[k]),v=ym.uvs.at(ym.indices[k]);near(u.x,v.x,1e-7,"HASH corner U");near(u.y,v.y,1e-7,"HASH corner V");}
        expect(ym.hasCustomUvProjection,"custom UV projection flag");sameMatrix(xm.uvProjectionMatrix,ym.uvProjectionMatrix,"UV projection");
    } else if(property=="materials_textures") {
        expect(x.materials().size()==y.materials().size(),"material library count"); expect(x.textureAssets().size()==y.textureAssets().size(),"texture asset count");
        for(const auto& mat:x.materials()) { const auto index=y.findMaterialByGuid(mat.uid);expect(index<y.materials().size(),"material GUID lost: "+mat.name); const auto& found=y.materials()[index];
            expect(mat.name==found.name,"material name"); const auto p=mat.toParamsArray(),q=found.toParamsArray();for(size_t k=0;k<p.size();++k)near(p[k],q[k],1e-12,"material parameter "+std::to_string(k));
            for(u32 k=0;k<kMapSlotCount;++k) {const auto ai=mat.mapAssets[k];if(ai==kInvalidU32)continue;const auto bi=found.mapAssets[k];expect(bi<y.textureAssets().size(),"texture slot lost: "+std::to_string(k));const auto& aa=x.textureAssets().at(ai);const auto& bb=y.textureAssets().at(bi);expect(aa.uid==bb.uid&&aa.path==bb.path&&aa.encodedBytes==bb.encodedBytes,"texture GUID/path/encoded bytes changed");}
        }
    } else if(property=="face_masks") {
        compareAppearance(a,b,false,true);
        const auto* original=x.materialTags(x.findByGuid(guid(4)));
        const auto* restored=y.materialTags(y.findByGuid(guid(4)));
        expect(original&&restored&&original->size()==restored->size(),"material tag count");
        for(size_t i=0;i<original->size();++i) {
            const auto& p=(*original)[i];const auto& q=(*restored)[i];
            expect(p.tagUid==q.tagUid&&p.faceIndices==q.faceIndices&&p.cellIndices==q.cellIndices,"material tag UID/face/cell mask");
            expect(p.materialId<x.materials().size()&&q.materialId<y.materials().size(),"material tag reference resolves");
            expect(x.materials()[p.materialId].uid==y.materials()[q.materialId].uid,"material tag retains material GUID");
        }
    }
    else if(property=="spline_cells") {
        const auto* xs=x.splineData(x.findByGuid(guid(6)));const auto* ys=y.splineData(y.findByGuid(guid(6)));expect(xs&&ys,"editable spline preserved");sameCage(xs->cage,ys->cage,"spline cage");
        const auto* xp=x.splinePatchParams(x.findByGuid(guid(5)));const auto* yp=y.splinePatchParams(y.findByGuid(guid(5)));expect(xp&&yp,"SplinePatch owner preserved");
        expect(xp->mode==yp->mode&&xp->subdiv==yp->subdiv&&xp->autoLod==yp->autoLod,"SplinePatch mode/subdivision/AutoLOD");
        expect(xp->hasPatchUV==yp->hasPatchUV&&xp->patchUV.byIndex.size()==yp->patchUV.byIndex.size()&&xp->patchUV.byKey.size()==yp->patchUV.byKey.size(),"SplinePatch UV table metadata");
        for(size_t i=0;i<xp->patchUV.byIndex.size();++i){const auto& u=xp->patchUV.byIndex[i];const auto& v=yp->patchUV.byIndex[i];expect(u.size()==v.size(),"patch UV cell corners");for(size_t k=0;k<u.size();++k){near(u[k].x,v[k].x,1e-7,"patch U");near(u[k].y,v[k].y,1e-7,"patch V");}}
        for(const auto& [key,uv]:xp->patchUV.byKey) {
            const auto found=yp->patchUV.byKey.find(key);
            expect(found!=yp->patchUV.byKey.end()&&found->second.size()==uv.size(),"patch UV keyed cell identity");
            for(size_t k=0;k<uv.size();++k) {near(uv[k].x,found->second[k].x,1e-7,"keyed patch U");near(uv[k].y,found->second[k].y,1e-7,"keyed patch V");}
        }
    } else if(property=="camera_light") {
        const auto* xc=x.cameraParams(x.findByGuid(guid(7)));const auto* yc=y.cameraParams(y.findByGuid(guid(7)));expect(xc&&yc,"authored camera preserved");
        expect(xc->resX==yc->resX&&xc->resY==yc->resY&&xc->samples==yc->samples,"camera resolution/samples");near(xc->fovDeg,yc->fovDeg,1e-10,"camera FOV");near(xc->nearClip,yc->nearClip,1e-10,"camera near");near(xc->farClip,yc->farClip,1e-10,"camera far");
        expect(xc->projection==yc->projection&&xc->environment==yc->environment&&xc->realtime==yc->realtime&&xc->realtimeDuringNav==yc->realtimeDuringNav,"camera authoring settings");
        const auto* xl=x.lightParams(x.findByGuid(guid(8)));const auto* yl=y.lightParams(y.findByGuid(guid(8)));expect(xl&&yl,"light preserved");expect(xl->kind==yl->kind,"point light kind");near(xl->intensity,yl->intensity,1e-7,"light intensity");near(xl->radius,yl->radius,1e-7,"light radius");expect(xl->showHelper==yl->showHelper,"light helper visibility lost");
    } else if(property=="viewport_camera") {
        sameVec(a.viewport.targetWorld(),b.viewport.targetWorld(),1e-10,"viewport target");sameVec(a.viewport.positionWorld(),b.viewport.positionWorld(),2e-6,"viewport position");near(a.viewport.distance(),b.viewport.distance(),1e-10,"viewport orbit distance"); // Canonical 27-Float64 viewport record has no roll/FOV slots; authored Camera values are tested separately.
    } else if(property=="animation") {
        const auto& xa=x.animation();const auto& ya=y.animation();expect(xa.tracks().size()==ya.tracks().size(),"animation track count");
        near(xa.timeline().currentFrame,ya.timeline().currentFrame,1e-12,"playhead");near(xa.timeline().endFrame,ya.timeline().endFrame,1e-12,"timeline length");expect(xa.timeline().loop==ya.timeline().loop,"timeline loop");
        for(const auto& t:xa.tracks()) {const auto* q=ya.findTrack(t.targetGuid,t.channel,t.propertyPath);expect(q,"animation target/channel/property");expect(t.keys.size()==q->keys.size(),"animation key count");
            for(size_t k=0;k<t.keys.size();++k){const auto& u=t.keys[k];const auto& v=q->keys[k];near(u.frame,v.frame,1e-12,"key frame");near(u.value,v.value,1e-10,"key value");expect(u.interp==v.interp,"key interpolation");expect(u.hasInTangent==v.hasInTangent&&u.hasOutTangent==v.hasOutTangent,"explicit tangent flags");if(u.hasInTangent){near(u.inTangent.x,v.inTangent.x,1e-12,"key tangent time");near(u.inTangent.y,v.inTangent.y,1e-12,"key tangent value");}if(u.hasOutTangent){near(u.outTangent.x,v.outTangent.x,1e-12,"key outgoing tangent time");near(u.outTangent.y,v.outTangent.y,1e-12,"key outgoing tangent value");}}
        }
    } else if(property=="tags") {
        const auto xid=x.findByGuid(guid(4)),yid=y.findByGuid(guid(4));const auto* xc=x.curvatureTag(xid);const auto* yc=y.curvatureTag(yid);expect(xc&&yc,"curvature tag");expect(xc->mode==yc->mode&&xc->maskedFaces==yc->maskedFaces,"curvature mode/face mask");near(xc->smooth,yc->smooth,1e-12,"curvature smoothing");near(xc->deviation,yc->deviation,1e-12,"curvature deviation");
        const auto* xm=x.morphTag(xid);const auto* ym=y.morphTag(yid);expect(xm&&ym,"morph tag");expect(xm->uid==ym->uid&&xm->mode==ym->mode&&xm->poses.size()==ym->poses.size(),"morph identity/mode/poses");
        expect(xm->restPositions.size()==ym->restPositions.size(),"morph rest size");for(size_t i=0;i<xm->restPositions.size();++i){auto u=xm->restPositions[i],v=ym->restPositions[i];sameVec({u.x,u.y,u.z},{v.x,v.y,v.z},1e-7,"morph rest");}
        for(size_t i=0;i<xm->poses.size();++i){const auto& u=xm->poses[i];const auto& v=ym->poses[i];expect(u.id==v.id&&u.name==v.name&&u.deltas.size()==v.deltas.size(),"morph pose identity/delta count");near(u.weight,v.weight,1e-12,"morph weight");for(size_t k=0;k<u.deltas.size();++k){expect(u.deltas[k].first==v.deltas[k].first,"morph vertex index");auto p=u.deltas[k].second,q=v.deltas[k].second;sameVec({p.x,p.y,p.z},{q.x,q.y,q.z},1e-7,"morph delta");}}
        const auto* xp=x.physicsTag(x.findByGuid(guid(6)));const auto* yp=y.physicsTag(y.findByGuid(guid(6)));expect(xp&&yp,"physics tag");expect(xp->enabled==yp->enabled&&xp->iterations==yp->iterations,"physics enable/iterations");near(xp->vertexMass,yp->vertexMass,1e-12,"physics vertex mass");near(xp->damping,yp->damping,1e-12,"physics damping");sameVec(xp->gravity,yp->gravity,1e-10,"physics gravity");expect(xp->namedMasses==yp->namedMasses,"physics named pin masses");expect(xp->colliderEntityGuids==yp->colliderEntityGuids,"physics collider references");
    } else if(property=="unknown_records") {
        expect(x.unknownHashRecords().size()==y.unknownHashRecords().size(),"unknown HASH record count");
        for(const auto& r:x.unknownHashRecords()){const auto it=std::find_if(y.unknownHashRecords().begin(),y.unknownHashRecords().end(),[&](const auto& q){return q.id==r.id;});expect(it!=y.unknownHashRecords().end(),"unknown record ID");expect(r.encoding==it->encoding&&r.type==it->type&&r.rawPayload==it->rawPayload,"unknown record compressed payload/type/flags changed");}
    } else expect(false,"unknown property "+property);
}
void exchangeRoundtrip(const std::string& format,Bundle& a,Bundle& b,const std::filesystem::path& temp,bool reflected=false,bool textured=false) {
    makeExchange(a,reflected,textured);std::vector<u8> data;std::string error;io::MeshImportResult result;
    const auto file=temp/pathFromUtf8("модель_"+format+(reflected?"-reflected":"")+(textured?"-textured":"")+"."+(format=="ply_ascii"?"ply":format));
    bool exported=false,loaded=false;
    if(format=="glb") {exported=io::saveGlbFile(file,a.scene,a.meshes,&error);if(exported)loaded=io::loadGlbFile(file,b.scene,b.meshes,b.jobs,result,false,&error);}
    else if(format=="obj") {exported=io::saveObjFile(file,a.scene,a.meshes,1000,&error);if(exported)loaded=io::loadObjFile(file,b.scene,b.meshes,b.jobs,result,false,.001,&error);}
    else if(format=="stl") {exported=io::saveStlFile(file,a.scene,a.meshes,1000,&error);if(exported)loaded=io::loadStlFile(file,b.scene,b.meshes,b.jobs,result,false,.001,&error);}
    else if(format=="ply_ascii") {exported=io::exportSceneToPlyBytes(a.scene,a.meshes,data,false);if(exported){writeBytes(file,data);loaded=io::loadExtraFormatFile(file,b.scene,b.meshes,b.jobs,result,false,.001,&error);}}
    else {exported=io::saveExtraFormatFile(file,a.scene,a.meshes,1000,&error);if(exported)loaded=io::loadExtraFormatFile(file,b.scene,b.meshes,b.jobs,result,false,.001,&error);}
    expect(exported,"export "+format+": "+error);expect(loaded,"import "+format+": "+error);expect(result.importedEntities>0&&result.importedMeshes>0,"import result has geometry");
}
void compareTextureContent(const Bundle& a,const Bundle& b) {
    expect(!a.scene.textureAssets().empty(),"source contains embedded image");
    for(const auto& asset:a.scene.textureAssets()){if(asset.encodedBytes.empty())continue;bool found=false;for(const auto& q:b.scene.textureAssets())if(q.encodedBytes==asset.encodedBytes)found=true;expect(found,"embedded texture byte content lost");}
    bool hasColorMap=false;for(const auto& m:b.scene.materials())if(m.mapAssets[kMapColor]<b.scene.textureAssets().size())hasColorMap=true;
    expect(hasColorMap,"base-color texture binding lost");
}
void svgRoundtrip(Bundle& a,Bundle& b) {
    const auto source=bytes("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40mm\" height=\"30mm\" viewBox=\"0 0 40 30\"><path d=\"M3 5 C9 2 17 20 29 24 L35 7\" fill=\"none\"/></svg>");
    io::MeshImportResult r;std::string error;expect(io::importSvgBytes(source,"outlined source",a.scene,a.jobs,r,false,.001,&error),"SVG source import: "+error);
    std::vector<u8> output;expect(io::exportSceneToSvgBytes(a.scene,a.meshes,output),"SVG export");
    expect(io::importSvgBytes(output,"reopened contours",b.scene,b.jobs,r,false,.001,&error),"SVG reimport: "+error);
    auto sampled=[](const Bundle& b){std::vector<Vec3d> out;for(size_t i=0;i<b.scene.count();++i)if(const auto* sd=b.scene.splineData(b.scene.entityIds()[i]))for(const auto& s:sd->cage.segments){
        const auto p=sd->cage.vertices.at(s.a).pos,q=sd->cage.vertices.at(s.b).pos;for(int k=0;k<=8;++k){const double t=k/8.0,u=1-t;const auto v=p*(u*u*u)+(p+s.ha)*(3*u*u*t)+(q+s.hb)*(3*u*t*t)+q*(t*t*t);out.push_back(b.scene.worldTransforms()[i].transformPoint(v));}}return out;};
    const auto x=sampled(a),y=sampled(b);expect(x.size()==y.size(),"SVG cubic sample count");
    auto zSpan=[](const auto& points){double lo=INFINITY,hi=-INFINITY;for(auto p:points){lo=std::min(lo,p.z);hi=std::max(hi,p.z);}return hi-lo;};
    near(zSpan(x),zSpan(y),2e-7,"SVG XZ curve extent after export/import");for(size_t i=0;i<x.size();++i)sameVec(x[i],y[i],2e-7,"SVG XZ cubic sample "+std::to_string(i));
}
// A codec oracle inspects the actual record wire flags and independently compares typed payload bits.
template<class T> std::vector<u8> typedBytes(const std::vector<T>& values) {
    std::vector<u8> out(values.size()*sizeof(T));
    if(!out.empty())std::memcpy(out.data(),values.data(),out.size());
    return out;
}
u64 wireUnsigned(std::span<const u8> data,size_t at,unsigned count) {
    expect(at<=data.size()&&count<=data.size()-at,"bounded HASH wire header inspection");u64 value=0;
    for(unsigned i=0;i<count;++i)value|=u64(data[at+i])<<(i*8);
    return value;
}
void codecRoundtrip(bool compressed,bool chunked,const std::filesystem::path& temp) {
    const size_t count=chunked?hash::kChunkBytes/sizeof(float)+96:768;
    std::vector<float> positions(count);std::vector<u32> indices(count);
    // Finite Float32 extremes, subnormal and signed zero, repeated so gzip/prediction must activate.
    const u32 patterns[]={0,0x80000000u,1,0x3f800000u,0x3f000000u,0x3e000000u,0xbf800000u,0x7f7fffffu};
    for(size_t i=0;i<count;++i){const u32 word=patterns[i%8];std::memcpy(&positions[i],&word,4);indices[i]=u32(i%3);}
    std::vector<double> matrix={1,-0.0,0,.123456789012345,1,0,-.0625,.03125,1,1234567.89012345,-.000000000123456,.007654321098765};
    ViewportCamera viewport;viewport.setTargetAndAngles({.125,.25,-.5},.375,.5,7.25);
    const auto cameraArray=viewport.toWebHashCameraArray();std::vector<double> camera(cameraArray.begin(),cameraArray.end());
    camera[3]=-0.0; // A legitimate zero pan is bitwise preserved by the codec.
    const Guid128 oid=guid(9900);std::vector<u8> ids(16);oid.toWireBytes(ids.data());
    const std::vector<hash::RawHashRecord> records={
        {hash::K::version,hash::RecordType::Uint32,0,typedBytes(std::vector<u32>{1})},
        {hash::K::all,hash::RecordType::Ids,0,ids},
        {hash::address(oid,hash::K::positions),hash::RecordType::Float32,0,typedBytes(positions)},
        {hash::address(oid,hash::K::indices),hash::RecordType::Uint32,0,typedBytes(indices)},
        {hash::address(oid,hash::K::matrix),hash::RecordType::Float64,0,typedBytes(matrix)},
        {hash::K::camera,hash::RecordType::Float64,0,typedBytes(camera)}
    };
    std::vector<u8> packed;expect(hash::encodeHashRecords(records,packed,compressed),"typed HASH record encoding");
    std::map<std::string,u16> flags;size_t at=0;bool sawChunkGzip=false;
    while(at<packed.size()){
        expect(packed.size()-at>=26,"complete HASH header");const auto encoding=u16(wireUnsigned(packed,at,2));
        const auto id=Guid128::fromWireBytes(packed.data()+at+2);const u64 length=wireUnsigned(packed,at+18,8);at+=26;
        expect(length<=packed.size()-at,"bounded HASH record payload");flags[id.toHex()]=encoding;
        if(encoding&hash::kFlagChunked){
            const u32 n=u32(wireUnsigned(packed,at+12,4));expect(n>=2,"chunked record has multiple blocks");
            expect(16ull+u64(n)*8<=length,"bounded HASH chunk directory");
            for(u32 j=0;j<n;++j)sawChunkGzip|=(wireUnsigned(packed,at+20+size_t(j)*8,4)&hash::kFlagZip)!=0;
        }
        at+=size_t(length);
    }
    expect(flags.size()==records.size(),"one wire record per typed input");
    for(const auto& record:records){const u16 observed=flags.at(record.id.toHex());expect((observed&255)==u16(record.type),"wire base type");
        if(!compressed)expect(observed==u16(record.type),"uncompressed export contains no gzip/predict/chunk flags");
        else if(record.payload.size()>hash::kChunkBytes)expect((observed&hash::kFlagChunked)!=0,"large HASH record actually uses chunking");
        else if(record.payload.size()>=128)expect((observed&hash::kFlagZip)!=0,"compressible typed HASH record actually uses gzip");
    }
    if(compressed&&chunked)expect(sawChunkGzip,"chunk data actually compressed");
    hash::HashDocument doc;std::string error;expect(hash::decodeHashBytes(packed,doc,&error),"typed HASH decode: "+error);
    expect(doc.objects.size()==1,"typed HASH object count");const auto& object=doc.objects[0];
    expect(typedBytes(object.positions)==typedBytes(positions),"Float32 positions preserve every bit including subnormal and signed zero");
    expect(object.indices==indices,"Uint32 indices preserve every bit");
    const int matrixSlots[]={0,1,2,4,5,6,8,9,10,12,13,14};std::vector<double> recovered;for(int slot:matrixSlots)recovered.push_back(object.matrix.m[slot]);
    expect(typedBytes(recovered)==typedBytes(matrix),"Float64 affine matrix preserves every bit");expect(typedBytes(doc.camera)==typedBytes(camera),"Float64 camera record preserves every bit");
    const auto file=temp/pathFromUtf8(std::string("матрица_")+(compressed?"gzip":"raw")+(chunked?"_chunked":"")+".hash");
    expect(hash::saveHashFile(file,records,compressed,&error),"Unicode HASH save wrapper: "+error);hash::HashDocument disk;
    expect(hash::loadHashFile(file,disk,&error),"Unicode HASH load wrapper: "+error);
    expect(disk.objects.size()==1&&typedBytes(disk.objects[0].positions)==typedBytes(positions)&&disk.objects[0].indices==indices&&typedBytes(disk.camera)==typedBytes(camera),"Unicode HASH file wrappers preserve typed content");
}

std::vector<Case> buildRoundtripCases(const std::filesystem::path& repo,const std::filesystem::path& temp) {
    std::filesystem::create_directories(temp);std::vector<Case> cases;
    const std::vector<std::string> properties={"identity_hierarchy","float64_affine_pivots","geometry_bbox_volume","crease_uv_projection","materials_textures","face_masks","spline_cells","camera_light","viewport_camera","animation","tags","unknown_records"};
    for(const std::string transport:{"uncompressed","compressed","share","html"})for(const auto& property:properties){
        if(transport=="html"&&property=="viewport_camera")continue; // Native HTML export has no viewport argument; its own contract is tested below.
        cases.emplace_back("roundtrip/"+transport+"/"+property,[transport,property,repo,temp]{std::filesystem::current_path(repo);Bundle a,b;hashRoundtrip(a,b,transport,repo,temp);compareHashProperty(a,b,property);});
    }
    for(const std::string format:{"glb","gltf","obj","stl","ply","ply_ascii","vtk","3mf","step","dxf"})for(bool reflected:{false,true})
        cases.emplace_back("roundtrip/"+format+(reflected?"/reflected_geometry":"/geometry"),[format,reflected,temp]{Bundle a,b;exchangeRoundtrip(format,a,b,temp,reflected);compareGeometry(a,b,1e-6);});
    for(const std::string format:{"glb","gltf","obj"}) {
        cases.emplace_back("roundtrip/"+format+"/corner_uv",[format,temp]{Bundle a,b;exchangeRoundtrip(format,a,b,temp);compareAppearance(a,b,true,false);});
        cases.emplace_back("roundtrip/"+format+"/face_materials",[format,temp]{Bundle a,b;exchangeRoundtrip(format,a,b,temp);compareAppearance(a,b,false,true,format!="obj");});
        cases.emplace_back("roundtrip/"+format+"/embedded_texture",[format,temp]{Bundle a,b;exchangeRoundtrip(format,a,b,temp,false,true);compareTextureContent(a,b);});
    }
    cases.emplace_back("roundtrip/3mf/face_colors",[temp]{Bundle a,b;exchangeRoundtrip("3mf",a,b,temp);compareAppearance(a,b,false,true);});
    cases.emplace_back("roundtrip/svg/cubic_contours_xz",[]{Bundle a,b;svgRoundtrip(a,b);});
    cases.emplace_back("roundtrip/stl_ascii/import_binary_export",[]{Bundle a,b;io::MeshImportResult r;std::string error;
        // Authored ASCII STL is independent of the native binary-only exporter. Source mm/Z-up -> metres/Y-up.
        const std::string source="solid tetra\nfacet normal 0 0 -1\nouter loop\nvertex 0 0 0\nvertex 0 27 0\nvertex 16 0 0\nendloop\nendfacet\nfacet normal 0 -1 0\nouter loop\nvertex 0 0 0\nvertex 16 0 0\nvertex 0 0 43\nendloop\nendfacet\nfacet normal -1 0 0\nouter loop\nvertex 0 0 0\nvertex 0 0 43\nvertex 0 27 0\nendloop\nendfacet\nfacet normal 1 1 1\nouter loop\nvertex 16 0 0\nvertex 0 27 0\nvertex 0 0 43\nendloop\nendfacet\nendsolid tetra\n";
        expect(io::importStlBytes(bytes(source),"ASCII tetra",a.scene,a.meshes,a.jobs,r,false,.001,&error),"ASCII STL import: "+error);
        const auto m=metrics(triangles(a));near(.016,m.max.x,2e-9,"ASCII STL x units");near(.043,m.max.y,2e-9,"ASCII STL Z-up to Y-up");near(-.027,m.min.z,2e-9,"ASCII STL orientation");near(.016*.027*.043/6,m.volume,1e-12,"ASCII STL analytic tetra volume");
        std::vector<u8> data;expect(io::exportSceneToStlBytes(a.scene,a.meshes,data),"STL binary export from ASCII");expect(io::importStlBytes(data,"binary reopen",b.scene,b.meshes,b.jobs,r,false,.001,&error),"binary STL reimport: "+error);compareGeometry(a,b);
    });
    cases.emplace_back("roundtrip/hash/empty_scene",[]{Bundle a,b;std::vector<u8> data;expect(hash::exportSceneToHash(a.scene,a.meshes,data,1000,true),"empty HASH export");hash::HashDocument doc;std::string err;expect(hash::decodeHashBytes(data,doc,&err),"empty HASH decode: "+err);hash::HashImportResult r;expect(hash::importHashToScene(doc,b.scene,b.meshes,b.jobs,r),"empty HASH import");expect(b.scene.count()==0&&b.meshes.empty(),"empty HASH remains empty");});
    cases.emplace_back("roundtrip/hash/zero_triangle_mesh_owner",[]{Bundle a,b;auto id=add(a,"Zero triangle polygon",77,EntityKind::Mesh);a.meshes.emplace_back();a.scene.setMeshIndex(id,0,{});a.scene.evaluateHierarchy(a.jobs);std::vector<u8> data;expect(hash::exportSceneToHash(a.scene,a.meshes,data,1000,true),"zero triangle HASH export");hash::HashDocument doc;expect(hash::decodeHashBytes(data,doc),"zero triangle HASH decode");hash::HashImportResult r;expect(hash::importHashToScene(doc,b.scene,b.meshes,b.jobs,r),"zero triangle HASH import");const auto restored=b.scene.findByGuid(guid(77));expect(restored.isValid(),"zero triangle owner GUID retained");expect(b.scene.kinds()[b.scene.toDense(restored)]==EntityKind::Mesh,"zero triangle polygon owner changes kind to Group");});
    cases.emplace_back("contract/hash/spline_patch_cell_material_tag_identity",[repo]{
        std::filesystem::current_path(repo);Bundle a,b;makeRich(a);
        const auto patch=a.scene.findByGuid(guid(5)),spline=a.scene.findByGuid(guid(6));
        const auto* sourceCage=a.scene.splineData(spline);
        expect(patch.isValid()&&sourceCage&&!sourceCage->cage.sourceCells.empty()&&
               !sourceCage->cage.sourceCells[0].loops.empty(),"cell-mask witness has authored source cell 0");
        const auto parent=a.scene.parentSlots()[a.scene.toDense(spline)];
        expect(parent!=kInvalidU32&&a.scene.guids()[parent]==guid(5),"cell 0 belongs to the target SplinePatch");
        const u32 material=a.scene.findMaterialByGuid(guid(102));
        expect(material<a.scene.materials().size(),"cell-mask material GUID resolves");
        a.scene.setMaterialTags(patch,{{guid(303),material,{}, {0}}});
        std::vector<u8> data;std::string error;hash::HashDocument doc;hash::HashImportResult imported;
        expect(hash::exportSceneToHash(a.scene,a.meshes,data,1000,true),"cell-mask HASH compressed export");
        expect(hash::decodeHashBytes(data,doc,&error),"cell-mask HASH decode: "+error);
        expect(hash::importHashToScene(doc,b.scene,b.meshes,b.jobs,imported,.001),"cell-mask HASH scene import");
        const auto restored=b.scene.findByGuid(guid(5));expect(restored.isValid(),"cell-mask patch GUID preserved");
        const auto* original=a.scene.materialTags(patch);const auto* found=b.scene.materialTags(restored);
        expect(original&&found&&original->size()==1&&found->size()==1,"cell-mask tag count: expected 1, actual "+std::to_string(found?found->size():0));
        const auto& p=original->front();const auto& q=found->front();
        expect(p.cellIndices==std::vector<u32>{0}&&p.cellIndices==q.cellIndices,"nonempty cell-mask indices preserved");
        expect(p.faceIndices==q.faceIndices,"cell-only tag has no polygon-face mask");
        expect(q.materialId<b.scene.materials().size()&&a.scene.materials()[p.materialId].uid==b.scene.materials()[q.materialId].uid,"cell-mask material GUID preserved");
        // Check identity last so a UID failure independently witnesses successful count/cell/material preservation.
        expect(p.tagUid==q.tagUid,"cell material tag UID: expected="+p.tagUid.toHex()+", actual="+q.tagUid.toHex());
    });
    cases.emplace_back("roundtrip/dxf/cubic_curve_shape",[]{
        Bundle a,b;auto id=add(a,"Cubic DXF witness",800,EntityKind::Spline);SplineNodeData sd;
        sd.cage.vertices={{"v0",{0,0,0}},{"v1",{.03,.01,.02}}};
        SplineSegment seg;seg.id="cubic";seg.a=0;seg.b=1;seg.ha={.005,.02,.004};seg.hb={-.004,-.01,-.003};sd.cage.segments.push_back(seg);
        a.scene.setSplineData(id,sd);a.scene.evaluateHierarchy(a.jobs);std::vector<u8> data;std::string error;io::MeshImportResult r;
        expect(io::exportSceneToDxfBytes(a.scene,a.meshes,data),"cubic DXF export");expect(io::importDxfBytes(data,"cubic reopen",b.scene,b.meshes,b.jobs,r,false,.001,&error),"cubic DXF import: "+error);
        auto sample=[](const Bundle& b){std::vector<std::pair<Vec3d,Vec3d>> lines;for(size_t i=0;i<b.scene.count();++i)if(const auto* d=b.scene.splineData(b.scene.entityIds()[i]))for(const auto& s:d->cage.segments){
            auto p=d->cage.vertices.at(s.a).pos,q=d->cage.vertices.at(s.b).pos;auto eval=[&](double t){const double u=1-t;return b.scene.worldTransforms()[i].transformPoint(p*(u*u*u)+(p+s.ha)*(3*u*u*t)+(q+s.hb)*(3*u*t*t)+q*(t*t*t));};
            for(int k=0;k<128;++k)lines.push_back({eval(k/128.0),eval((k+1)/128.0)});}return lines;};
        auto x=sample(a),y=sample(b);expect(!x.empty()&&!y.empty(),"DXF curve samples");
        auto deviation=[](const auto& source,const auto& target){double worst=0;for(auto [p,q]:source){(void)q;double closest=INFINITY;for(auto [a,b]:target){const auto d=b-a;const double t=std::clamp(dot(p-a,d)/std::max(1e-30,dot(d,d)),0.0,1.0);closest=std::min(closest,length(p-(a+d*t)));}worst=std::max(worst,closest);}return worst;};
        near(0,std::max(deviation(x,y),deviation(y,x)),1e-5,"DXF cubic bidirectional geometric deviation (metres)");
    });
    for(int units:{4,1,6}) cases.emplace_back("contract/dxf/units_"+std::to_string(units),[units]{
        Bundle b;const auto source=bytes("0\nSECTION\n2\nHEADER\n9\n$INSUNITS\n70\n"+std::to_string(units)+"\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\nLINE\n10\n1\n20\n2\n30\n3\n11\n4\n21\n5\n31\n6\n0\nENDSEC\n0\nEOF\n");
        io::MeshImportResult r;std::string error;expect(io::importDxfBytes(source,"units witness",b.scene,b.meshes,b.jobs,r,false,.001,&error),"DXF unit fixture: "+error);
        const SplineNodeData* d=nullptr;for(auto id:b.scene.entityIds())if(b.scene.splineData(id)){d=b.scene.splineData(id);break;}expect(d&&!d->cage.vertices.empty(),"DXF line cage");
        const double scale=units==1?.0254:units==6?1:.001;
        // Independent source-space oracle matches tests/dxf-import.mjs: physical units and Z-up -> Frame Y-up.
        sameVec({scale,3*scale,-2*scale},d->cage.vertices[0].pos,1e-12,"DXF physical units and Z-up conversion");
    });
    for(bool compressed:{false,true})for(bool chunked:{false,true})
        cases.emplace_back(std::string("codec/hash/")+(compressed?"gzip":"uncompressed")+(chunked?"_chunked":"_typed_bits"),[compressed,chunked,temp]{codecRoundtrip(compressed,chunked,temp);});
    return cases;
}
} // namespace rt


// Negative-input and recovery matrix. The caller isolates each callback in a
// watchdog subprocess before invoking it; no JobSystem exists while forking.
namespace neg {
using namespace frame;
using Bytes = std::vector<u8>;
using Tests = std::vector<std::pair<std::string, std::function<void()>>>;

Bytes text(std::string_view s) { return {s.begin(), s.end()}; }
void u16le(Bytes& b, u16 v) { b.push_back(u8(v)); b.push_back(u8(v >> 8)); }
void u32le(Bytes& b, u32 v) { for (unsigned i=0;i<4;++i) b.push_back(u8(v >> (8*i))); }
void u64le(Bytes& b, u64 v) { for (unsigned i=0;i<8;++i) b.push_back(u8(v >> (8*i))); }
void put32(Bytes& b, size_t p, u32 v) { for (unsigned i=0;i<4;++i) b.at(p+i)=u8(v >> (8*i)); }
void put64(Bytes& b, size_t p, u64 v) { for (unsigned i=0;i<8;++i) b.at(p+i)=u8(v >> (8*i)); }
Bytes floats(std::initializer_list<float> a) { Bytes b; for (float v:a) u32le(b,std::bit_cast<u32>(v)); return b; }
Bytes words(std::initializer_list<u32> a) { Bytes b; for (u32 v:a) u32le(b,v); return b; }
Bytes ids(std::initializer_list<Guid128> a) { Bytes b(a.size()*16); size_t n=0; for(auto v:a) {v.toWireBytes(b.data()+n);n+=16;} return b; }
Bytes replaced(Bytes b,std::string_view from,std::string_view to) {
    const auto it=std::search(b.begin(),b.end(),from.begin(),from.end());
    if(it==b.end()) throw std::runtime_error("negative fixture mutation target missing: "+std::string(from));
    const size_t p=size_t(it-b.begin()); b.erase(b.begin()+p,b.begin()+p+from.size()); b.insert(b.begin()+p,to.begin(),to.end()); return b;
}
std::string s(const Bytes& b) { return {b.begin(),b.end()}; }
Bytes joined(Bytes a,const Bytes& b) { a.insert(a.end(),b.begin(),b.end()); return a; }
Bytes prefix(Bytes a,size_t n) { a.resize(std::min(a.size(),n)); return a; }

const Guid128 oid=Guid128::fromHexLiteral("10000000000000000000000000000001");
const Guid128 oid2=Guid128::fromHexLiteral("10000000000000000000000000000002");
std::vector<hash::RawHashRecord> hashRecords() {
    using namespace hash;
    return {{K::version,RecordType::Uint32,0,words({1})},
            {K::all,RecordType::Ids,0,ids({oid})},
            {address(oid,K::type),RecordType::Bytes,0,Bytes{1}},
            {address(oid,K::name),RecordType::Text,0,text("Recovery triangle")},
            {address(oid,K::positions),RecordType::Float32,0,floats({0,0,0,2,0,0,0,3,0})},
            {address(oid,K::indices),RecordType::Uint32,0,words({0,1,2})}};
}
Bytes encodedHash(const std::vector<hash::RawHashRecord>& r) {
    Bytes b; if(!hash::encodeHashRecords(r,b,false)) throw std::runtime_error("negative fixture HASH encoding failed"); return b;
}
Bytes glb(Bytes json,Bytes bin) {
    while(json.size()%4) json.push_back(' ');
    while(bin.size()%4) bin.push_back(0);
    Bytes b; u32le(b,0x46546c67u); u32le(b,2); u32le(b,u32(28+json.size()+bin.size()));
    u32le(b,u32(json.size())); u32le(b,0x4e4f534au); b=joined(std::move(b),json);
    u32le(b,u32(bin.size())); u32le(b,0x004e4942u); return joined(std::move(b),bin);
}
Bytes gltf(Bytes json,const Bytes& bin) {
    std::string b64=hash::encodeBase64Url(bin);
    std::replace(b64.begin(),b64.end(),'-','+'); std::replace(b64.begin(),b64.end(),'_','/');
    while(b64.size()%4) b64.push_back('=');
    return replaced(std::move(json),"\"buffers\":[{","\"buffers\":[{\"uri\":\"data:application/octet-stream;base64,"+b64+"\",");
}
Bytes zip(const std::vector<std::pair<std::string,Bytes>>& entries) {
    Bytes b,cd;
    for(const auto& [name,data]:entries) {
        const u32 at=u32(b.size()),crc=io::crc32(data),n=u32(data.size());
        u32le(b,0x04034b50);u16le(b,20);u16le(b,0);u16le(b,0);u16le(b,0);u16le(b,0);
        u32le(b,crc);u32le(b,n);u32le(b,n);u16le(b,u16(name.size()));u16le(b,0);
        b=joined(std::move(b),text(name));b=joined(std::move(b),data);
        u32le(cd,0x02014b50);u16le(cd,20);u16le(cd,20);u16le(cd,0);u16le(cd,0);u16le(cd,0);u16le(cd,0);
        u32le(cd,crc);u32le(cd,n);u32le(cd,n);u16le(cd,u16(name.size()));u16le(cd,0);u16le(cd,0);
        u16le(cd,0);u16le(cd,0);u32le(cd,0);u32le(cd,at);cd=joined(std::move(cd),text(name));
    }
    const u32 at=u32(b.size()),sz=u32(cd.size());b=joined(std::move(b),cd);
    u32le(b,0x06054b50);u16le(b,0);u16le(b,0);u16le(b,u16(entries.size()));u16le(b,u16(entries.size()));
    u32le(b,sz);u32le(b,at);u16le(b,0);return b;
}
Bytes threeMf(const Bytes& xml) {
    return zip({{"[Content_Types].xml",text("<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/></Types>")},
                {"_rels/.rels",text("<?xml version=\"1.0\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"r0\" Target=\"/3D/3dmodel.model\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>")},
                {"3D/3dmodel.model",xml}});
}

struct Parsed { bool ok=false, hasErrorParameter=true; std::string error; Bytes decompressed; };
Parsed parse(std::string_view format,const Bytes& data,SceneStore& scene,std::vector<CanonicalMesh>& meshes,
             JobSystem& jobs,const std::filesystem::path& dir) {
    io::MeshImportResult r; Parsed p; const std::string name="matrix recovery";
    if(format=="stl" || format=="stl-ascii") p.ok=io::importStlBytes(data,name,scene,meshes,jobs,r,false,0.001,&p.error);
    else if(format=="obj") p.ok=io::importObjBytes(data,name,{},scene,meshes,jobs,r,false,0.001,&p.error);
    else if(format=="ply" || format=="ply-binary") p.ok=io::importPlyBytes(data,name,scene,meshes,jobs,r,false,0.001,&p.error);
    else if(format=="vtk") p.ok=io::importVtkBytes(data,name,scene,meshes,jobs,r,false,0.001,&p.error);
    else if(format=="3mf") p.ok=io::import3mfBytes(data,name,scene,meshes,jobs,r,false,0.001,&p.error);
    else if(format=="step") p.ok=io::importStepBytes(data,name,scene,meshes,jobs,r,false,&p.error);
    else if(format=="svg") p.ok=io::importSvgBytes(data,name,scene,jobs,r,false,0.001,&p.error);
    else if(format=="dxf") p.ok=io::importDxfBytes(data,name,scene,meshes,jobs,r,false,0.001,&p.error);
    else if(format=="glb") p.ok=io::importGlbBytes(data,name,scene,meshes,jobs,r,false,&p.error);
    else if(format=="gltf") {
        const auto path=dir/std::filesystem::path(std::u8string(u8"модель_восстановление.gltf"));
        std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));f.close();
        if(!f) throw std::runtime_error("could not write glTF negative fixture");
        p.ok=io::importGltfJsonFile(path,scene,meshes,jobs,r,false,&p.error);
    } else if(format=="hash") {
        hash::HashDocument d; p.ok=hash::decodeHashBytes(data,d,&p.error);
        if(p.ok) {hash::HashImportResult hr;p.hasErrorParameter=false;p.ok=hash::importHashToScene(d,scene,meshes,jobs,hr);}
    } else if(format=="share") {
        hash::HashImportResult hr;p.hasErrorParameter=false;p.ok=hash::importShareUrlToScene(s(data),scene,meshes,jobs,hr);
    } else if(format=="gzip") p.ok=io::gzipDecompress(data,p.decompressed,8u*1024u*1024u,&p.error);
    else throw std::runtime_error("unimplemented negative parser: "+std::string(format));
    return p;
}

u64 fingerprint(const SceneStore& scene,const std::vector<CanonicalMesh>& meshes) {
    u64 h=1469598103934665603ull;
    auto mix=[&](u64 v){ h=(h^v)*1099511628211ull; };
    mix(scene.count());mix(meshes.size());
    for(size_t n=0;n<scene.count();++n) {
        mix(u64(scene.kinds()[n]));mix(scene.flags()[n]);mix(scene.parentSlots()[n]);
        for(unsigned char c:scene.names()[n])mix(c);
        for(double v:scene.localTransforms()[n].m) {if(!std::isfinite(v))throw std::runtime_error("recovery published non-finite matrix");mix(std::bit_cast<u64>(v));}
        for(double v:scene.localPivots()[n].m) {if(!std::isfinite(v))throw std::runtime_error("recovery published non-finite pivot");mix(std::bit_cast<u64>(v));}
        if(const auto* sd=scene.splineData(scene.entityIds()[n])) {
            mix(sd->cage.vertices.size());mix(sd->cage.segments.size());
            for(const auto& v:sd->cage.vertices) {if(!std::isfinite(v.pos.x)||!std::isfinite(v.pos.y)||!std::isfinite(v.pos.z))throw std::runtime_error("recovery published non-finite cage");mix(std::bit_cast<u64>(v.pos.x));mix(std::bit_cast<u64>(v.pos.y));mix(std::bit_cast<u64>(v.pos.z));}
        }
    }
    for(const auto& m:meshes) {
        mix(m.positions.size());mix(m.indices.size());
        for(auto p:m.positions) {
            if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z)) throw std::runtime_error("recovery published non-finite position");
            mix(std::bit_cast<u32>(p.x));mix(std::bit_cast<u32>(p.y));mix(std::bit_cast<u32>(p.z));
        }
        for(auto i:m.indices) {if(i>=m.positions.size()) throw std::runtime_error("recovery published invalid index");mix(i);}
    }
    return h;
}

// False + nonempty diagnostics are mandatory wherever the public API has an
// error output. Recovery is attempted before asserting that contract, so a
// malformed-input acceptance does not hide a subsequent-load regression.
void exercise(const std::string& format,const Bytes& bad,const Bytes& good,const std::filesystem::path& dir,
              const std::string& source,bool expectAccepted=false,bool preserveOnReject=true) {
    std::filesystem::create_directories(dir);
    JobSystem jobs(1);SceneStore scene;std::vector<CanonicalMesh> meshes;
    auto before=parse(format,good,scene,meshes,jobs,dir);
    if(!before.ok) throw std::runtime_error("HARNESS good seed rejected: "+before.error);
    const u64 signature=fingerprint(scene,meshes);
    Bytes beforeHash;
    if(!hash::exportSceneToHash(scene,meshes,beforeHash,1000,false))throw std::runtime_error("HARNESS baseline snapshot failed");
    Parsed invalid;std::string failures;bool threw=false;
    try {invalid=parse(format,bad,scene,meshes,jobs,dir);}
    catch(const std::exception& e) {threw=true;failures+="parser threw instead of returning false: "+std::string(e.what())+"; ";}
    if(!threw && invalid.ok!=expectAccepted) failures += expectAccepted?"legal boundary rejected; ":"accepted malformed input; ";
    if(expectAccepted && invalid.ok) {
        try {(void)fingerprint(scene,meshes);}
        catch(const std::exception& e){failures+="unsafe accepted boundary: "+std::string(e.what())+"; ";}
    }
    if(!threw && !expectAccepted && !invalid.ok && invalid.hasErrorParameter && invalid.error.empty()) failures+="false without error diagnostic; ";
    if(preserveOnReject && !invalid.ok) {
        Bytes afterHash;
        if(!hash::exportSceneToHash(scene,meshes,afterHash,1000,false)||afterHash!=beforeHash)failures+="failed import changed destination scene; ";
    }
    auto recovered=parse(format,good,scene,meshes,jobs,dir);
    if(!recovered.ok) failures+="same-process valid recovery rejected: "+recovered.error+"; ";
    else if(fingerprint(scene,meshes)!=signature || recovered.decompressed!=before.decompressed) failures+="same-process valid recovery differs from baseline; ";
    if(!failures.empty()) throw std::runtime_error(failures+"source="+source+"; inputBytes="+std::to_string(bad.size()));
}

Tests buildNegativeCases(const std::filesystem::path& repo,const std::filesystem::path& temp) {
    (void)repo; Tests tests;
    const Bytes obj=text("o Recovery\nv 0 0 0\nv 2 0 0\nv 0 3 0\nf 1 2 3\n");
    const Bytes stlAscii=text("solid Recovery\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 2 0 0\nvertex 0 3 0\nendloop\nendfacet\nendsolid Recovery\n");
    Bytes stl(80,0);u32le(stl,1);stl=joined(std::move(stl),floats({0,0,1,0,0,0,2,0,0,0,3,0}));u16le(stl,0);
    const std::string plyHeader="ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n";
    const Bytes ply=text(plyHeader+"0 0 0\n2 0 0\n0 3 0\n3 0 1 2\n");
    Bytes plyBin=replaced(text(plyHeader),"ascii","binary_little_endian");
    const size_t plyBinBody=plyBin.size();plyBin=joined(std::move(plyBin),floats({0,0,0,2,0,0,0,3,0}));plyBin.push_back(3);plyBin=joined(std::move(plyBin),words({0,1,2}));
    const std::string vtkHeader="# vtk DataFile Version 3.0\nRecovery\nASCII\nDATASET POLYDATA\n";
    const Bytes vtk=text(vtkHeader+"POINTS 3 float\n0 0 0\n2 0 0\n0 3 0\nPOLYGONS 1 4\n3 0 1 2\n");
    const Bytes svg=text("<svg xmlns=\"http://www.w3.org/2000/svg\"><path d=\"M 0 0 L 2 0 L 0 3 Z\"/></svg>");
    const Bytes dxf=text("0\nSECTION\n2\nENTITIES\n0\nLINE\n10\n0\n20\n0\n30\n0\n11\n2\n21\n3\n31\n0\n0\nENDSEC\n0\nEOF\n");
    const Bytes step=text("ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('matrix'),'2;1');\nFILE_NAME('matrix','2026-01-01',(''),(''),'Frame','','');\nFILE_SCHEMA(('AP242_MANAGED_MODEL_BASED_3D_ENGINEERING_MIM_LF'));\nENDSEC;\nDATA;\n#1=COORDINATES_LIST('',3,((0.,0.,0.),(2.,0.,0.),(0.,3.,0.)));\n#2=TRIANGULATED_FACE('',#1,3,$,$,((1,2,3)));\nENDSEC;\nEND-ISO-10303-21;\n");
    const Bytes json=text(R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":48}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":12}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[2,3,0]},{"bufferView":1,"componentType":5125,"count":3,"type":"SCALAR"}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})");
    const Bytes bin=joined(floats({0,0,0,2,0,0,0,3,0}),words({0,1,2}));
    const Bytes goodGlb=glb(json,bin),goodGltf=gltf(json,bin);
    const Bytes xml=text(R"(<?xml version="1.0"?><model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02"><resources><object id="1" type="model"><mesh><vertices><vertex x="0" y="0" z="0"/><vertex x="2" y="0" z="0"/><vertex x="0" y="3" z="0"/></vertices><triangles><triangle v1="0" v2="1" v3="2"/></triangles></mesh></object></resources><build><item objectid="1"/></build></model>)");
    const Bytes mf=threeMf(xml),hashGood=encodedHash(hashRecords());
    Bytes zipped; if(!io::gzipCompress(hashGood,zipped)) throw std::runtime_error("gzip seed construction failed");
    const Bytes share=text("https://frame.invalid/#scene=v1."+hash::encodeBase64Url(zipped));
    const std::map<std::string,Bytes> good={{"obj",obj},{"stl",stl},{"stl-ascii",stlAscii},{"ply",ply},{"ply-binary",plyBin},
        {"vtk",vtk},{"svg",svg},{"dxf",dxf},{"step",step},{"glb",goodGlb},{"gltf",goodGltf},{"3mf",mf},{"hash",hashGood},{"gzip",zipped},{"share",share}};
    const std::map<std::string,std::string> source={{"obj","native/src/io/mesh_io.cpp:365-585"},{"stl","native/src/io/mesh_io.cpp:160-287"},
        {"stl-ascii","native/src/io/mesh_io.cpp:224-255"},{"ply","native/src/io/extra_io.cpp:231-410"},{"ply-binary","native/src/io/extra_io.cpp:336-402"},
        {"vtk","native/src/io/extra_io.cpp:458-671"},{"svg","native/src/io/extra_io.cpp:1357-1825"},{"dxf","native/src/io/extra_io.cpp:1953-2593"},
        {"step","native/src/io/step_io.cpp:1077-1220"},{"glb","native/src/io/gltf_io.cpp:232-1033"},{"gltf","native/src/io/extra_io.cpp:2598-2642"},
        {"3mf","native/src/io/extra_io.cpp:738-1060"},{"hash","native/src/io/hash_codec.cpp:567-873,1243-2659"},
        {"gzip","native/src/io/gzip_codec.cpp"},{"share","native/src/io/hash_codec.cpp:4045-4065"}};
    auto add=[&](std::string format,std::string label,Bytes bytes,bool boundary=false,bool preserve=true){
        const std::string id=(boundary?"boundary/":"negative/")+format+"/"+label;
        const auto dir=temp/("negative-"+std::to_string(tests.size()));
        tests.emplace_back(id,[format,bytes=std::move(bytes),g=good.at(format),dir,ref=source.at(format),boundary,preserve]{
            exercise(format,bytes,g,dir,ref,boundary,preserve);
        });
    };
    // These are actual parser invocations, with a successful same-parser load
    // before and after each malformed input, not source-pattern checks.
    for(const auto& [fmt,g]:good) {
        add(fmt,"empty",{});
        add(fmt,"garbage",text("not-a-model\n\xff\0broken"));
        add(fmt,"truncated-half",prefix(g,g.size()/2));
    }

    add("obj","positive-index-out-of-range",replaced(obj,"f 1 2 3","f 1 2 99"));
    add("obj","negative-index-out-of-range",replaced(obj,"f 1 2 3","f -9 -2 -1"));
    add("obj","zero-index",replaced(obj,"f 1 2 3","f 0 2 3"));
    add("obj","half-face-record",replaced(obj,"f 1 2 3","f 1 2"));
    add("obj","partial-accept-invalid-second-face",joined(obj,text("f 1 2 999\n")));
    add("obj","float32-overflow",replaced(obj,"v 2 0 0","v 1e300 0 0"));
    add("obj","nan-coordinate",replaced(obj,"v 2 0 0","v nan 0 0"));
    add("obj","inf-coordinate",replaced(obj,"v 2 0 0","v inf 0 0"));
    add("obj","zero-triangles",text("v 0 0 0\nv 2 0 0\nv 0 3 0\n"));
    add("obj","failed-load-preserves-scene",text("# invalid replacement\nf 999 2 3\n"),false,true);

    {auto b=stl;put32(b,80,0xffffffffu);add("stl","huge-triangle-count",b);}
    {auto b=stl;put32(b,80,0);b.resize(84);add("stl","zero-triangles",b);}
    {auto b=stl;put32(b,96,0x7fc00000);add("stl","nan-coordinate",b);}
    {auto b=stl;put32(b,96,0x7f800000);add("stl","inf-coordinate",b);}
    {auto b=stl;put32(b,80,2);b.insert(b.end(),stl.begin()+84,stl.end());put32(b,146,0x7fc00000);add("stl","partial-accept-invalid-second-triangle",b);}
    add("stl-ascii","half-facet",prefix(stlAscii,s(stlAscii).find("vertex 0 3")));
    add("stl-ascii","missing-facet-structure",text("vertex 0 0 0\nvertex 2 0 0\nvertex 0 3 0\n"));
    add("stl-ascii","partial-accept-truncated-second-facet",joined(stlAscii,text("facet normal 0 0 1\nouter loop\nvertex 0 0")));
    add("stl-ascii","zero-triangles",text("solid Empty\nendsolid Empty\n"));

    add("ply","huge-vertex-count",text("ply\nformat ascii 1.0\nelement vertex 4294967295\nproperty float x\nproperty float y\nproperty float z\nend_header\n"));
    add("ply","huge-face-list-count",replaced(ply,"3 0 1 2","4294967295 0 1 2"));
    add("ply","negative-face-list-count",replaced(ply,"3 0 1 2","-1 0 1 2"));
    add("ply","missing-final-header-newline",text("ply\nformat ascii 1.0\nend_header"));
    add("ply","truncated-face-indices",replaced(ply,"3 0 1 2","3 0 1"));
    add("ply","index-out-of-range",replaced(ply,"3 0 1 2","3 0 1 99"));
    add("ply","partial-accept-invalid-second-face",replaced(joined(ply,text("3 0 1 99\n")),"element face 1","element face 2"));
    add("ply","float32-overflow",replaced(ply,"2 0 0","1e300 0 0"));
    add("ply","zero-triangles",text("ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face 0\nend_header\n0 0 0\n2 0 0\n0 3 0\n"));
    add("ply-binary","huge-vertex-count",replaced(plyBin,"element vertex 3","element vertex 4294967295"));
    add("ply-binary","half-coordinate-record",prefix(plyBin,plyBinBody+6));
    add("ply-binary","half-face-record",prefix(plyBin,plyBin.size()-6));
    {auto b=plyBin;put32(b,plyBinBody,0x7fc00000);add("ply-binary","nan-coordinate",b);}
    {auto b=plyBin;put32(b,plyBinBody,0x7f800000);add("ply-binary","inf-coordinate",b);}

    add("vtk","huge-point-count",text(vtkHeader+"POINTS 4294967295 float\n0 0 0\n"));
    add("vtk","huge-polygon-list-count",replaced(vtk,"3 0 1 2","4294967295 0 1 2"));
    add("vtk","huge-v51-offset-count",text(vtkHeader+"POINTS 3 float\n0 0 0\n2 0 0\n0 3 0\nPOLYGONS 4294967295 3\nOFFSETS vtktypeint64\n0 3\nCONNECTIVITY vtktypeint64\n0 1 2\n"));
    add("vtk","huge-v51-connectivity-count",text(vtkHeader+"POINTS 3 float\n0 0 0\n2 0 0\n0 3 0\nPOLYGONS 2 4294967295\nOFFSETS vtktypeint64\n0 3\nCONNECTIVITY vtktypeint64\n0 1 2\n"));
    add("vtk","truncated-polygon",replaced(vtk,"3 0 1 2","3 0 1"));
    add("vtk","index-out-of-range",replaced(vtk,"3 0 1 2","3 0 1 99"));
    add("vtk","partial-accept-invalid-second-polygon",replaced(joined(vtk,text("3 0 1 99\n")),"POLYGONS 1 4","POLYGONS 2 8"));
    add("vtk","float32-overflow",replaced(vtk,"2 0 0","1e300 0 0"));
    add("vtk","zero-triangles",text(vtkHeader+"POINTS 1 float\n0 0 0\nPOLYGONS 0 0\n"));

    auto addGl=[&](std::string id,Bytes j,Bytes b){add("glb",id,glb(j,b));add("gltf",id,gltf(j,b));};
    addGl("missing-position-component-type",replaced(json,"\"componentType\":5126,",""),bin);
    addGl("missing-position-count",replaced(json,"\"count\":3,",""),bin);
    {auto j=replaced(replaced(json,"\"bufferView\":0,",""),"\"max\":[2,3,0]","\"max\":[0,0,0]");add("glb","zero-initialized-accessor",glb(j,bin),true);add("gltf","zero-initialized-accessor",gltf(j,bin),true);}
    addGl("huge-accessor-count",replaced(json,"\"count\":3","\"count\":4294967295"),bin);
    addGl("accessor-stride-smaller-than-vector",replaced(json,"\"byteLength\":36","\"byteLength\":36,\"byteStride\":1"),bin);
    addGl("self-parent-cycle",replaced(json,"\"nodes\":[{\"mesh\":0}]","\"nodes\":[{\"mesh\":0,\"children\":[0]}]"),bin);
    addGl("two-node-parent-cycle",replaced(json,"\"nodes\":[{\"mesh\":0}]","\"nodes\":[{\"mesh\":0,\"children\":[1]},{\"children\":[0]}]"),bin);
    addGl("nodes-wrong-type",replaced(json,"\"nodes\":[{\"mesh\":0}]","\"nodes\":null"),bin);
    addGl("out-of-range-child",replaced(json,"\"nodes\":[{\"mesh\":0}]","\"nodes\":[{\"mesh\":0,\"children\":[999]}]"),bin);
    {auto b=bin;put32(b,44,999);addGl("index-out-of-range",json,b);}
    {auto b=bin;put32(b,0,0x7fc00000);addGl("nan-binary-coordinate",json,b);}
    {auto b=bin;put32(b,0,0x7f800000);addGl("inf-binary-coordinate",json,b);}
    {auto b=goodGlb;put32(b,8,0xffffffffu);add("glb","oversized-declared-file-length",b);}
    {auto b=goodGlb;put32(b,12,0xffffffffu);add("glb","oversized-json-chunk-length",b);}
    {auto b=goodGlb;put32(b,4,99);add("glb","unsupported-version",b);}
    add("gltf","missing-external-buffer",replaced(goodGltf,s(goodGltf).substr(s(goodGltf).find("data:application"),s(goodGltf).find('"',s(goodGltf).find("data:application"))-s(goodGltf).find("data:application")),"does-not-exist.bin"));
    add("gltf","trailing-json-garbage",joined(goodGltf,text(" INVALID")));

    add("3mf","index-out-of-range",threeMf(replaced(xml,"v3=\"2\"","v3=\"999\"")));
    add("3mf","nan-coordinate",threeMf(replaced(xml,"x=\"2\"","x=\"nan\"")));
    add("3mf","inf-coordinate",threeMf(replaced(xml,"x=\"2\"","x=\"inf\"")));
    add("3mf","float32-overflow",threeMf(replaced(xml,"x=\"2\"","x=\"1e300\"")));
    add("3mf","missing-model-xml",zip({{"random.txt",text("missing model")}}));
    add("3mf","half-xml-triangle-record",threeMf(prefix(xml,s(xml).find("v3=")+4)));
    add("3mf","cyclic-component-reference",threeMf(replaced(xml,"</mesh></object>","</mesh><components><component objectid=\"1\"/></components></object>")));
    add("3mf","missing-build-object",threeMf(replaced(xml,"<item objectid=\"1\"/>","<item objectid=\"999\"/>")));
    add("3mf","zero-triangles",threeMf(replaced(xml,"<triangle v1=\"0\" v2=\"1\" v3=\"2\"/>","")));
    {auto b=mf;const auto where=std::search(b.begin(),b.end(),xml.begin(),xml.end());const size_t at=size_t(where-b.begin());b.at(at+s(xml).find("x=\"2\"")+3)='4';add("3mf","zip-crc-mismatch",b);}

    add("step","missing-data-section",text("ISO-10303-21;\nHEADER;\nENDSEC;\nEND-ISO-10303-21;\n"));
    add("step","half-entity-record",prefix(step,s(step).find("#2=")+24));
    add("step","invalid-reference",replaced(step,"'',#1,3","'',#999,3"));
    add("step","index-out-of-range",replaced(step,"((1,2,3))","((1,2,999))"));
    add("step","negative-index",replaced(step,"((1,2,3))","((1,2,-1))"));
    add("step","coordinate-overflow",replaced(step,"(2.,0.,0.)","(1e300,0.,0.)"));
    add("step","missing-end-marker",prefix(step,s(step).find("END-ISO-10303-21")));
    add("step","zero-triangles",replaced(step,"((1,2,3))","()"));

    add("svg","half-path-command",text("<svg><path d=\"M 0 0 L 2 0 C 1 2\"/></svg>"));
    add("svg","missing-root",text("<path d=\"M 0 0 L 2 0\"/>"));
    add("svg","nan-coordinate",text("<svg><path d=\"M 0 0 L nan 1\"/></svg>"));
    add("svg","inf-coordinate",text("<svg><path d=\"M 0 0 L inf 1\"/></svg>"));
    add("svg","nonfinite-shape-length",text("<svg><rect x=\"nan\" y=\"0\" width=\"2\" height=\"3\"/></svg>"));
    add("svg","malformed-transform",text("<svg><g transform=\"matrix(1 0 0)\"><path d=\"M 0 0 L 2 0\"/></g></svg>"));
    add("svg","script-only-no-geometry",text("<svg><script>throw new Error('never execute imported SVG')</script></svg>"));
    add("dxf","half-code-value-pair",prefix(dxf,s(dxf).find("11\n")+3));
    add("dxf","nan-coordinate",replaced(dxf,"11\n2","11\nnan"));
    add("dxf","inf-coordinate",replaced(dxf,"11\n2","11\ninf"));
    add("dxf","missing-end-marker",prefix(dxf,s(dxf).find("0\nENDSEC")));
    add("dxf","empty-entities-section",text("0\nSECTION\n2\nENTITIES\n0\nENDSEC\n0\nEOF\n"));

    {auto r=hashRecords();r[0].payload=words({2});add("hash","unsupported-version",encodedHash(r));}
    {auto b=hashGood;put64(b,18,std::numeric_limits<u64>::max());add("hash","oversized-record-length",b);}
    {auto r=hashRecords();r.push_back(r.front());add("hash","duplicate-record-id",encodedHash(r));}
    {
        // The writer rejects misaligned typed data. Corrupt the encoded record
        // so the reader sees a 37-byte Float32 payload and an intact next record.
        auto rows=hashRecords();
        auto bytes=hashGood;
        const auto size=rows[4].payload.size();
        rows.resize(4);
        const auto header=encodedHash(rows).size();
        put64(bytes,header+18,size+1);
        bytes.insert(bytes.begin()+header+26+size,0);
        add("hash","misaligned-position-payload",bytes);
    }
    {auto r=hashRecords();r[5].payload=words({0,1,999});add("hash","index-out-of-range",encodedHash(r));}
    {auto r=hashRecords();put32(r[4].payload,0,0x7fc00000);add("hash","nan-uncompressed-position",encodedHash(r));}
    {auto r=hashRecords();put32(r[4].payload,0,0x7f800000);add("hash","inf-uncompressed-position",encodedHash(r));}
    {auto r=hashRecords();r.push_back({hash::address(oid,hash::K::parent),hash::RecordType::Ids,0,ids({oid})});add("hash","self-parent-cycle",encodedHash(r));}
    {auto r=hashRecords();r[1].payload=ids({oid,oid2});r.push_back({hash::address(oid,hash::K::parent),hash::RecordType::Ids,0,ids({oid2})});r.push_back({hash::address(oid2,hash::K::parent),hash::RecordType::Ids,0,ids({oid})});r.push_back({hash::address(oid2,hash::K::type),hash::RecordType::Bytes,0,Bytes{0}});add("hash","two-node-parent-cycle",encodedHash(r));}
    {auto r=hashRecords();Bytes m;for(int i=0;i<12;++i)u64le(m,std::bit_cast<u64>(i==0?std::numeric_limits<double>::quiet_NaN():(i%4==0?1.:0.)));r.push_back({hash::address(oid,hash::K::matrix),hash::RecordType::Float64,0,m});add("hash","nan-affine-matrix",encodedHash(r));}
    {auto b=hashGood;b[0]=u8(u16(hash::RecordType::Uint32)|hash::kFlagZip);b[1]=u8((u16(hash::RecordType::Uint32)|hash::kFlagZip)>>8);add("hash","invalid-gzip-record",b);}
    {auto b=zipped;b.at(b.size()-8)^=1;add("gzip","crc-mismatch",b);}
    {auto b=zipped;b.at(b.size()-4)^=1;add("gzip","isize-mismatch",b);}
    {auto b=zipped;b.at(2)=0;add("gzip","invalid-compression-method",b);}
    add("gzip","truncated-trailer",prefix(zipped,zipped.size()-4));
    add("gzip","reserved-deflate-block",Bytes{0x1f,0x8b,8,0,0,0,0,0,0,3,7,0,0,0,0,0,0,0,0});
    add("share","invalid-base64",text("#scene=v1.!!!!!!"));
    add("share","invalid-gzip",text("#scene=v1."+hash::encodeBase64Url(text("not gzip"))));
    add("share","unsupported-version",replaced(share,"#scene=v1.","#scene=v99."));
    {auto b=zipped;b.at(b.size()-8)^=1;add("share","gzip-crc-mismatch",text("#scene=v1."+hash::encodeBase64Url(b)));}

    // Legal boundaries are separately named and are not counted as negatives.
    {auto r=hashRecords();r.resize(2);r[1].payload.clear();add("hash","empty-scene",encodedHash(r),true);}
    {auto r=hashRecords();r[5].payload.clear();add("hash","zero-triangle-mesh",encodedHash(r),true);}
    add("glb","empty-group-node",glb(text(R"({"asset":{"version":"2.0"},"nodes":[{"name":"Empty group"}],"scenes":[{"nodes":[0]}],"scene":0})"),{}),true);
    add("obj","utf8-object-name",replaced(obj,"Recovery","\xD0\x94\xD0\xB5\xD1\x82\xD0\xB0\xD0\xBB\xD1\x8C"),true);
    return tests;
}
} // namespace neg


// Semantics, not iteration order, define HASH metadata equivalence. Only the explicitly
// identified top-level collections below are unordered; arbitrary payload/key arrays are ordered.
namespace corpus {
using namespace frame;
bool semanticFrameValueEqual(const hash::FrameValue& a, const hash::FrameValue& b,
                             bool global, std::string* firstDifference = nullptr) {
    using V = hash::FrameValue;
    auto fail = [&](const std::string& path, const std::string& reason) {
        if (firstDifference && firstDifference->empty()) *firstDifference = path + ": " + reason;
        return false;
    };
    std::function<bool(const V&, const V&, const std::string&)> compare;
    compare = [&](const V& x, const V& y, const std::string& path) -> bool {
        if (x.kind != y.kind) return fail(path, "value type changed");
        switch (x.kind) {
        case V::Kind::Null: case V::Kind::Undefined: return true;
        case V::Kind::Bool: return x.boolVal == y.boolVal || fail(path, "boolean changed");
        case V::Kind::Int: return x.intVal == y.intVal || fail(path, "integer changed");
        case V::Kind::Double:
            return (std::isfinite(x.dblVal) && std::isfinite(y.dblVal) && x.dblVal == y.dblVal) || fail(path, "number changed");
        case V::Kind::String: return x.strVal == y.strVal || fail(path, "string changed");
        case V::Kind::TypedBytes:
            return (x.typedVal.arrayKind == y.typedVal.arrayKind && x.typedVal.bytes == y.typedVal.bytes) || fail(path, "typed payload changed");
        case V::Kind::Object: {
            if (x.objectVal.size() != y.objectVal.size()) return fail(path, "object member count changed");
            std::map<std::string, const V*> xx, yy;
            for (const auto& [key, value] : x.objectVal)
                if (!xx.emplace(key, &value).second) return fail(path, "duplicate source object key");
            for (const auto& [key, value] : y.objectVal)
                if (!yy.emplace(key, &value).second) return fail(path, "duplicate restored object key");
            for (const auto& [key, value] : xx) {
                const auto it = yy.find(key);
                if (it == yy.end()) return fail(path + "." + key, "object key lost");
                if (!compare(*value, *it->second, path + "." + key)) return false;
            }
            return true;
        }
        case V::Kind::Array: {
            if (x.arrayVal.size() != y.arrayVal.size()) return fail(path, "array size changed");
            const bool records = path == "$.authorData.records";
            const bool retired = path == "$.authorData.retired";
            const bool tracks = global && path == "$.tracks";
            if (records || retired || tracks) {
                auto identity = [&](const V& v, std::string& out) -> bool {
                    if (retired) {
                        if (v.kind != V::Kind::String) return false;
                        out = v.strVal; return true;
                    }
                    const auto* id = v.findKey(records ? "id" : "target");
                    if (!id || id->kind != V::Kind::String) return false;
                    out = id->strVal;
                    if (tracks) {
                        const auto* channel = v.findKey("channel");
                        if (!channel || (channel->kind != V::Kind::Int && channel->kind != V::Kind::Double)) return false;
                        const auto n = channel->asNumber();
                        if (!std::isfinite(n) || std::floor(n) != n || n < 0 || n > 15) return false;
                        out += '\0'; out += std::to_string(static_cast<unsigned>(n)); out += '\0';
                        if (const auto* p = v.findKey("propertyPath")) {
                            if (p->kind != V::Kind::String) return false;
                            out += p->strVal;
                        }
                    }
                    return true;
                };
                std::map<std::string, const V*> xx, yy;
                for (const auto& value : x.arrayVal) {
                    std::string id;
                    if (!identity(value, id) || !xx.emplace(id, &value).second) return fail(path, "invalid/duplicate source identity");
                }
                for (const auto& value : y.arrayVal) {
                    std::string id;
                    if (!identity(value, id) || !yy.emplace(id, &value).second) return fail(path, "invalid/duplicate restored identity");
                }
                for (const auto& [id, value] : xx) {
                    const auto it = yy.find(id);
                    if (it == yy.end()) return fail(path, "identity lost");
                    // This path is intentionally distinct from the top-level special paths above.
                    if (!compare(*value, *it->second, path + "[identity]")) return false;
                }
                return true;
            }
            for (size_t i = 0; i < x.arrayVal.size(); ++i)
                if (!compare(x.arrayVal[i], y.arrayVal[i], path + "[" + std::to_string(i) + "]")) return false;
            return true;
        }
        }
        return fail(path, "unknown value kind");
    };
    return compare(a, b, "$");
}
} // namespace corpus


// Real repository fixture matrix. Every fixture is independently isolated by the runner.
#include <fstream>
#include <iomanip>
#include <set>
#include <map>
#include <sstream>
#include <functional>
#include <filesystem>
#include <limits>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <unordered_map>
#include <cstring>
namespace corpus {
using namespace frame;
namespace fs = std::filesystem;
constexpr std::uintmax_t fixtureByteLimit = 30000000; // Decimal MB, checked before reading.
struct Fixture {
    fs::path path;
    std::string relative;
    std::uintmax_t bytes = 0; // Logical model bytes (LFS size when the checkout contains a pointer).
    bool expectedReject = false;
    std::uintmax_t checkoutBytes = 0;
    bool lfsPointer = false;
};
std::string lower(std::string s) { for (char& c:s) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
std::string utf8(const fs::path& p) { const auto s=p.generic_u8string(); return {reinterpret_cast<const char*>(s.data()),s.size()}; }
const std::vector<std::string> fixtureSubdirs={"dxf","svg","step","ply","obj-import","print-formats"};
std::vector<std::string> missingDirectories(const fs::path& repo) {
    std::vector<std::string> out;
    for (const auto& k:fixtureSubdirs) if(!fs::is_directory(repo/"scenes"/k)) out.push_back("scenes/"+k);
    return out;
}
std::vector<Fixture> inventory(const fs::path& repo) {
    std::set<fs::path> paths;
    const std::set<std::string> ext={".hash",".glb",".gltf",".obj",".stl",".ply",".vtk",".3mf",".step",".stp",".dxf",".svg"};
    // The named corpus directories are the required minimum. Include every other real model
    // below the three fixture roots too (Khronos GLBs, external-buffer glTFs, UTF-8 filenames).
    for(const auto& base:{"models","scenes","tests/scenes"}) {
        if(!fs::is_directory(repo/base)) continue;
        for(const auto& e:fs::recursive_directory_iterator(repo/base))
            if(e.is_regular_file()&&ext.contains(lower(utf8(e.path().extension())))) paths.insert(e.path());
    }
    std::vector<Fixture> out;
    // These are pre-existing, documented rejection oracles, not an observed-failure allowlist:
    // tests/scenes/dxf/{README.md,sources.json}, tests/scenes/step/sources.json.
    const std::set<std::string> reject={"tests/scenes/dxf/bin_dxf_r2000.dxf","tests/scenes/dxf/small_r14.dxf",
        "tests/scenes/dxf/visibility.dxf","tests/scenes/step/cax-if-io1-tu-203.stp"};
    for(const auto& p:paths) {
        const auto rel=utf8(fs::relative(p,repo));
        const auto size=fs::file_size(p);
        Fixture f{p,rel,size,reject.contains(rel),size,false};
        // A small Git LFS pointer is not a malformed 3D model. Honor the declared
        // logical model size without downloading a fixture over the user's limit.
        if(size<=1024) {
            std::ifstream input(p,std::ios::binary);
            std::string first,line;
            if(std::getline(input,first) && first=="version https://git-lfs.github.com/spec/v1") {
                f.lfsPointer=true;
                bool sawSize=false;
                while(std::getline(input,line)) if(line.starts_with("size ")) {
                    size_t consumed=0;
                    try { f.bytes=std::stoull(line.substr(5),&consumed); }
                    catch(const std::exception&) { throw matrix_runner::InfrastructureError("Invalid LFS size: "+rel); }
                    if(consumed!=line.size()-5)throw matrix_runner::InfrastructureError("Invalid LFS size suffix: "+rel);
                    sawSize=true;
                }
                if(!sawSize)throw matrix_runner::InfrastructureError("LFS model size absent: "+rel);
            }
        }
        out.push_back(std::move(f));
    }
    std::sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.relative<b.relative;});
    return out;
}
void require(bool ok,const std::string& msg) { if(!ok) throw std::runtime_error(msg); }
void requireIo(bool ok,const std::string& stage,const std::string& error) { if(!ok)throw std::runtime_error(stage+": "+error); }
struct Checks {
    std::vector<std::string> failures; size_t totalFailures=0;
    void check(bool ok,const std::string& m) { if(!ok) {++totalFailures; if(failures.size()<12) failures.push_back(m);} }
    void finish(const std::string& stage) const {
        if(!totalFailures) return;
        std::ostringstream s; s<<stage<<": "; for(size_t i=0;i<failures.size();++i) s<<(i?"; ":"")<<failures[i];
        if(totalFailures>failures.size()) s<<"; +"<<(totalFailures-failures.size())<<" further mismatches";
        throw std::runtime_error(s.str());
    }
};
std::vector<u8> read(const fs::path& p,bool isFixture=true) {
    const auto n=fs::file_size(p); require(!isFixture||n<=fixtureByteLimit,"fixture exceeds explicit 30,000,000-byte read limit");
    std::ifstream f(p,std::ios::binary); require(f.good(),"cannot read "+utf8(p));
    std::vector<u8> b(static_cast<size_t>(n)); if(n) f.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(n));
    require(f.good(),"short read "+utf8(p)); return b;
}
struct Model { SceneStore scene; std::vector<CanonicalMesh> meshes; };
bool importBytes(const std::vector<u8>& b,const std::string& ext,const fs::path& path,Model& m,JobSystem& jobs,std::string& error) {
    io::MeshImportResult r;
    const auto name=utf8(path.stem());
    if(ext==".hash") {
        hash::HashDocument d; hash::HashImportResult hr;
        if(!hash::decodeHashBytes(b,d,&error)) return false;
        const bool ok=hash::importHashToScene(d,m.scene,m.meshes,jobs,hr,1.0); // Exact authored mm for HASH corpus.
        if(!ok) error="importHashToScene returned false (API has no error argument)";
        return ok;
    }
    if(ext==".obj") return io::importObjBytes(b,name,path.parent_path(),m.scene,m.meshes,jobs,r,false,.001,&error);
    if(ext==".stl") return io::importStlBytes(b,name,m.scene,m.meshes,jobs,r,false,.001,&error);
    if(ext==".glb") return io::importGlbBytes(b,name,m.scene,m.meshes,jobs,r,false,&error);
    if(ext==".gltf") return io::importGltfJsonFile(path,m.scene,m.meshes,jobs,r,false,&error);
    if(ext==".ply") return io::importPlyBytes(b,name,m.scene,m.meshes,jobs,r,false,.001,&error);
    if(ext==".vtk") return io::importVtkBytes(b,name,m.scene,m.meshes,jobs,r,false,.001,&error);
    if(ext==".3mf") return io::import3mfBytes(b,name,m.scene,m.meshes,jobs,r,false,.001,&error);
    if(ext==".dxf") return io::importDxfBytes(b,name,m.scene,m.meshes,jobs,r,false,.001,&error);
    if(ext==".svg") return io::importSvgBytes(b,name,m.scene,jobs,r,false,.001,&error);
    if(ext==".step"||ext==".stp") return io::importStepBytes(b,name,m.scene,m.meshes,jobs,r,false,&error);
    error="unhandled corpus extension: "+ext; return false;
}
bool finite(Vec3d v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
Vec3d point(Vec3f v) { return {v.x,v.y,v.z}; }
bool near(double a,double b,double rel=2e-12,double abs=1e-12) {
    return std::isfinite(a)&&std::isfinite(b)&&std::abs(a-b)<=abs+rel*std::max(std::abs(a),std::abs(b));
}
void compareMat(Checks& c,const Mat4d& a,const Mat4d& b,const std::string& label) {
    for(size_t i=0;i<16;++i) c.check(near(a.m[i],b.m[i]),label+"["+std::to_string(i)+"]");
}
Guid128 parentGuid(const SceneStore& s,u32 i) {
    const auto parent=s.parentOf(s.entityIds()[i]);
    return parent.isValid()?s.guids()[s.toDense(parent)]:Guid128{};
}
void validate(const Model& m) {
    Checks c;
    c.check(m.scene.count()>0,"no entities after successful import");
    std::set<std::string> ids;
    for(u32 i=0;i<m.scene.count();++i) {
        c.check(ids.insert(m.scene.guids()[i].toHex()).second,"duplicate GUID");
        for(double v:m.scene.localTransforms()[i].m) c.check(std::isfinite(v),"nonfinite local matrix");
        for(double v:m.scene.worldTransforms()[i].m) c.check(std::isfinite(v),"nonfinite world matrix");
        for(double v:m.scene.localPivots()[i].m) c.check(std::isfinite(v),"nonfinite pivot");
        const auto* sd=m.scene.splineData(m.scene.entityIds()[i]);
        if(sd) {
            for(const auto& v:sd->cage.vertices) c.check(finite(v.pos),"nonfinite spline control");
            for(const auto& e:sd->cage.segments) {
                c.check(e.a<sd->cage.vertices.size()&&e.b<sd->cage.vertices.size(),"spline endpoint out of range");
                c.check(finite(e.ha)&&finite(e.hb),"nonfinite spline handle");
            }
        }
        const auto mi=m.scene.meshIndices()[i];
        c.check(mi==kInvalidU32||mi<m.meshes.size(),"mesh index out of range");
    }
    for(const auto& mesh:m.meshes) {
        c.check(mesh.indices.size()%3==0,"incomplete triangle index list");
        for(auto p:mesh.positions) c.check(finite(point(p)),"nonfinite polygon coordinate");
        for(auto i:mesh.indices) c.check(i<mesh.positions.size(),"polygon index out of range");
        for(auto uv:mesh.uvs) c.check(std::isfinite(uv.x)&&std::isfinite(uv.y),"nonfinite UV");
        c.check(mesh.uvs.empty()||mesh.uvs.size()==mesh.positions.size(),"UV ownership mismatch");
        c.check(mesh.triMaterialIds.empty()||mesh.triMaterialIds.size()==mesh.indices.size()/3,"face-mask size mismatch");
        for(auto slot:mesh.triMaterialIds) c.check(slot==0||slot<=mesh.materialPalette.size(),"face material slot out of range");
        for(auto mat:mesh.materialPalette) c.check(mat<m.scene.materials().size(),"material palette entry out of range");
    }
    c.finish("finite/topology");
}
struct Bounds {
    bool any=false; Vec3d lo{INFINITY,INFINITY,INFINITY},hi{-INFINITY,-INFINITY,-INFINITY};
    void add(Vec3d p) { any=true; lo={std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)}; hi={std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)}; }
};
struct Metrics { Bounds polygon,curve; u64 triangles=0,segments=0; long double volume=0,area=0,curveLength=0; };
Metrics metrics(const Model& m) {
    Metrics out;
    std::vector<EvaluatedOccurrence> occs; m.scene.collectEvaluatedOccurrences(occs,false);
    // Independent world triangle bounds, area and signed tetrahedral integral about one fixed origin.
    // The integral is a physical volume only for closed oriented surfaces; its preservation is still
    // an orientation-sensitive round-trip check for open surfaces. No producer bounds are trusted.
    for(const auto& occ:occs) {
        if(occ.meshIndex>=m.meshes.size()) continue;
        const auto& mesh=m.meshes[occ.meshIndex];
        if(mesh.positions.empty()) continue;
        const Vec3d reference{0,0,0};
        for(size_t t=0;t+2<mesh.indices.size();t+=3) {
            require(mesh.indices[t]<mesh.positions.size()&&mesh.indices[t+1]<mesh.positions.size()&&mesh.indices[t+2]<mesh.positions.size(),"metrics: bad indices");
            Vec3d a=occ.world.transformPoint(point(mesh.positions[mesh.indices[t]]));
            Vec3d b=occ.world.transformPoint(point(mesh.positions[mesh.indices[t+1]]));
            Vec3d c=occ.world.transformPoint(point(mesh.positions[mesh.indices[t+2]]));
            out.polygon.add(a);out.polygon.add(b);out.polygon.add(c);++out.triangles;
            out.area+=length(cross(b-a,c-a))*.5L;
            // Negative-determinant occurrences reverse winding in every geometry exporter.
            const long double sign=occ.world.determinant3x3()<0?-1.0L:1.0L;
            out.volume+=sign*static_cast<long double>(dot(a-reference,cross(b-reference,c-reference)))/6.0L;
        }
    }
    for(u32 i=0;i<m.scene.count();++i) {
        if((m.scene.flags()[i]&kEntityVisible)==0) continue;
        const auto* sd=m.scene.splineData(m.scene.entityIds()[i]); if(!sd)continue;
        const Mat4d& w=m.scene.worldTransforms()[i];
        for(const auto& e:sd->cage.segments) {
            require(e.a<sd->cage.vertices.size()&&e.b<sd->cage.vertices.size(),"metrics: invalid cage");
            const Vec3d a=sd->cage.vertices[e.a].pos,b=sd->cage.vertices[e.b].pos,ha=a+e.ha,hb=b+e.hb;
            Vec3d previous=w.transformPoint(a);++out.segments;
            // Equal fixed sampling on both sides; no producer's stored bounds are trusted.
            for(unsigned k=0;k<=64;++k) {
                const double t=double(k)/64.0,u=1-t;
                const Vec3d p=w.transformPoint(a*(u*u*u)+ha*(3*u*u*t)+hb*(3*u*t*t)+b*(t*t*t));
                out.curve.add(p); if(k)out.curveLength+=length(p-previous); previous=p;
            }
        }
    }
    return out;
}
void compareBounds(Checks& c,const Bounds& a,const Bounds& b,const std::string& name,double rel,double abs) {
    c.check(a.any==b.any,name+" existence"); if(!a.any||!b.any)return;
    c.check(near(a.lo.x,b.lo.x,rel,abs)&&near(a.lo.y,b.lo.y,rel,abs)&&near(a.lo.z,b.lo.z,rel,abs),name+" minimum changed");
    c.check(near(a.hi.x,b.hi.x,rel,abs)&&near(a.hi.y,b.hi.y,rel,abs)&&near(a.hi.z,b.hi.z,rel,abs),name+" maximum changed");
}
std::string number(double v) { std::ostringstream s;s<<std::setprecision(17)<<v;return s.str(); }
void compareMetrics(const Metrics& a,const Metrics& b,const std::string& label,bool step=false,bool svg=false) {
    Checks c;
    // Text exporters use six significant decimal digits; STEP welds at 0.01 mm.
    // Closed-volume/area errors still fail well before visible geometry drift.
    const double abs=step?2e-5:2e-7,rel=step?2e-3:2e-5;
    if(!step)c.check(a.triangles==b.triangles,"triangle count "+std::to_string(a.triangles)+" -> "+std::to_string(b.triangles));
    compareBounds(c,a.polygon,b.polygon,"polygon bbox",rel,abs);
    compareBounds(c,a.curve,b.curve,"curve bbox (XYZ)",rel,abs);
    c.check(near(static_cast<double>(a.area),static_cast<double>(b.area),rel,abs*abs),"surface area "+number(static_cast<double>(a.area))+" -> "+number(static_cast<double>(b.area)));
    // A fixed common origin makes open-surface integrals comparable too; no claim of solid closure.
    if(std::abs(a.volume)>1e-12L && a.triangles>0)
        c.check(near(static_cast<double>(a.volume),static_cast<double>(b.volume),rel*2,abs*abs*abs),"signed tetrahedral volume/integral "+number(static_cast<double>(a.volume))+" -> "+number(static_cast<double>(b.volume)));
    if(svg)c.check(a.segments==b.segments,"SVG cubic segment count changed");
    if(a.segments)c.check(near(static_cast<double>(a.curveLength),static_cast<double>(b.curveLength),step?2e-3:2e-4,abs),"curve length "+number(static_cast<double>(a.curveLength))+" -> "+number(static_cast<double>(b.curveLength)));
    c.finish(label);
}
void compareScene(const Model& a,const Model& b) {
    Checks c;
    c.check(a.scene.count()==b.scene.count(),"entity count "+std::to_string(a.scene.count())+" -> "+std::to_string(b.scene.count()));
    for(u32 i=0;i<a.scene.count();++i) {
        const auto id=b.scene.findByGuid(a.scene.guids()[i]);
        c.check(id.isValid(),"lost GUID "+a.scene.guids()[i].toHex()); if(!id.isValid())continue;
        const u32 j=b.scene.toDense(id); const auto label=a.scene.names()[i];
        c.check(a.scene.names()[i]==b.scene.names()[j],label+": name");
        c.check(a.scene.kinds()[i]==b.scene.kinds()[j],label+": entity kind");
        c.check(parentGuid(a.scene,i)==parentGuid(b.scene,j),label+": parent GUID");
        c.check((a.scene.flags()[i]&(kEntityVisible|kEntityEnabled))==
                (b.scene.flags()[j]&(kEntityVisible|kEntityEnabled)),label+": visible/enabled flags");
        compareMat(c,a.scene.localTransforms()[i],b.scene.localTransforms()[j],label+": local matrix");
        compareMat(c,a.scene.localPivots()[i],b.scene.localPivots()[j],label+": pivot");
        compareMat(c,a.scene.worldTransforms()[i],b.scene.worldTransforms()[j],label+": evaluated world matrix");
        if(a.scene.materials().empty()) {
            c.check(a.scene.colors()[i]==b.scene.colors()[j],label+": synthesized fallback color");
            c.check(a.scene.roughness()[i]==b.scene.roughness()[j]&&a.scene.metallic()[i]==b.scene.metallic()[j],label+": fallback roughness/metallic");
        }
        const u32 x=a.scene.meshIndices()[i],y=b.scene.meshIndices()[j];
        c.check((x<a.meshes.size())==(y<b.meshes.size()),label+": geometry presence");
        if(x<a.meshes.size()&&y<b.meshes.size()) {
            const auto& am=a.meshes[x];const auto& bm=b.meshes[y];
            c.check(am.indices.size()==bm.indices.size(),label+": index count");
            c.check(am.creaseAngleDeg==bm.creaseAngleDeg,label+": creaseAngle");
            // Corner comparison respects shading aliases but retains exact triangle order/UV ownership.
            for(size_t k=0;k<std::min(am.indices.size(),bm.indices.size());++k) {
                if(am.indices[k]>=am.positions.size()||bm.indices[k]>=bm.positions.size()) continue;
                const auto p=am.positions[am.indices[k]],q=bm.positions[bm.indices[k]];
                c.check(p.x==q.x&&p.y==q.y&&p.z==q.z,label+": exact Float32 corner position");
                if(am.hasAuthoredUv) {
                    const bool uvok=am.indices[k]<am.uvs.size()&&bm.indices[k]<bm.uvs.size();
                    c.check(uvok,label+": missing authored UV");
                    if(uvok)c.check(am.uvs[am.indices[k]].x==bm.uvs[bm.indices[k]].x&&am.uvs[am.indices[k]].y==bm.uvs[bm.indices[k]].y,label+": corner UV");
                }
            }
        }
        const auto* as=a.scene.splineData(a.scene.entityIds()[i]);const auto* bs=b.scene.splineData(id);
        c.check(bool(as)==bool(bs),label+": cage presence");
        if(as&&bs) {
            SplineAuthoringBlob aa,bb;aa.data=as->cage;bb.data=bs->cage;
            std::vector<u8> av,bv;std::string error;
            c.check(encodeSplineBlob(aa,av,&error)&&encodeSplineBlob(bb,bv,&error)&&av==bv,label+": cage controls/segments/cells");
        }
    }
    auto authoredMaterials=[](const SceneStore& s){size_t n=0;for(u32 k=0;k<s.materials().size();++k)if(!s.isDefaultMaterial(k)&&!s.materials()[k].isRuntimeExternal)++n;return n;};
    // HASH admits the immutable Default material when a geometry-only importer left no material library.
    // An entirely absent library legitimately serializes each distinct fallback RGBA/roughness/metallic
    // as one material (hash_codec.cpp exportSceneToHash). Compare their original appearance above.
    if(!a.scene.materials().empty())c.check(authoredMaterials(a.scene)==authoredMaterials(b.scene),"authored material count");
    for(const auto& am:a.scene.materials()) {
        if(am.isRuntimeExternal || (am.name=="Default" && &am==a.scene.materials().data()))continue;
        const auto j=b.scene.findMaterialByGuid(am.uid);
        c.check(j<b.scene.materials().size(),"lost material GUID "+am.uid.toHex()); if(j>=b.scene.materials().size())continue;
        const auto& bm=b.scene.materials()[j];c.check(am.toParamsArray()==bm.toParamsArray(),"material parameters");
        // Imported GLB uses live mapAssets and leaves the optional mapGuids cache
        // empty. Compare the resolved authored binding, not that cache population.
        auto boundGuid=[](const SceneStore& s,const MaterialRecord& m,u32 slot) {
            return m.mapAssets[slot]<s.textureAssets().size()?s.textureAssets()[m.mapAssets[slot]].uid:m.mapGuids[slot];
        };
        for(u32 slot=0;slot<kMapSlotCount;++slot)
            c.check(boundGuid(a.scene,am,slot)==boundGuid(b.scene,bm,slot),"material texture binding GUID slot "+std::to_string(slot));
    }
    c.check(a.scene.textureAssets().size()==b.scene.textureAssets().size(),"texture asset count");
    for(const auto& aa:a.scene.textureAssets()) {
        const auto j=b.scene.findTextureAssetByGuid(aa.uid);
        c.check(j<b.scene.textureAssets().size(),"lost texture GUID");
        if(j<b.scene.textureAssets().size())c.check((aa.encodedBytes.empty()?aa.path==b.scene.textureAssets()[j].path:true)&&aa.encodedBytes==b.scene.textureAssets()[j].encodedBytes,"texture path/bytes");
    }
    c.finish("HASH scene contract");
}
void comparePersisted(const hash::HashDocument& a,const hash::HashDocument& b) {
    Checks c;
    std::unordered_map<Guid128,const hash::HashObject*,Guid128Hash> map;
    for(const auto& o:b.objects)map[o.id]=&o;
    c.check(a.objects.size()==b.objects.size(),"persisted owner count");
    for(const auto& o:a.objects) {
        auto it=map.find(o.id);c.check(it!=map.end(),"persisted GUID lost");if(it==map.end())continue;
        const auto& q=*it->second;
        c.check(o.materialTags.size()==q.materialTags.size(),"material tag count");
        for(size_t k=0;k<std::min(o.materialTags.size(),q.materialTags.size());++k)
            c.check(o.materialTags[k].tagUid==q.materialTags[k].tagUid&&o.materialTags[k].materialUid==q.materialTags[k].materialUid&&o.materialTags[k].faceMaskBits==q.materialTags[k].faceMaskBits,"tag GUID/material/face-mask bytes");
        c.check(o.parameters.has_value()==q.parameters.has_value(),"parameters presence");
        if(o.parameters&&q.parameters) {
            std::string difference;
            const bool equal=semanticFrameValueEqual(*o.parameters,*q.parameters,false,&difference);
            c.check(equal,"binary parameters (animation/camera/tags) changed: "+difference);
        }
        c.check(o.light==q.light,"light data");
        c.check(o.curvatureTagMasks==q.curvatureTagMasks,"curvature masks");
    }
    c.check(a.camera==b.camera,"global camera");
    c.check(a.globalParameters.has_value()==b.globalParameters.has_value(),"global parameters presence");
    if(a.globalParameters&&b.globalParameters){
        std::string difference;
        const bool equal=semanticFrameValueEqual(*a.globalParameters,*b.globalParameters,true,&difference);
        c.check(equal,"global binary authoring: "+difference);
    }
    std::unordered_map<Guid128,const UnknownHashRecord*,Guid128Hash> unknown;
    for(const auto& r:b.unknownRecords)unknown[r.id]=&r;
    c.check(a.unknownRecords.size()==b.unknownRecords.size(),"unknown record count");
    for(const auto& r:a.unknownRecords){auto it=unknown.find(r.id);c.check(it!=unknown.end(),"unknown address lost");if(it!=unknown.end())c.check(r.type==it->second->type&&r.encoding==it->second->encoding&&r.rawPayload==it->second->rawPayload,"unknown record not verbatim");}
    c.finish("HASH persisted metadata");
}
void hashRoundtrip(const Model& original,JobSystem& jobs) {
    // Scale=1 on both legs deliberately tests precision without metres/mm rounding.
    std::vector<u8> bytes;require(hash::exportSceneToHash(original.scene,original.meshes,bytes,1.0,true),"HASH export false");
    hash::HashDocument doc;std::string error;requireIo(hash::decodeHashBytes(bytes,doc,&error),"HASH decode",error);
    Model result;hash::HashImportResult r;require(hash::importHashToScene(doc,result.scene,result.meshes,jobs,r,1.0),"HASH reimport false");
    validate(result);
    std::vector<std::string> errors;
    try{compareScene(original,result);}catch(const std::exception& e){errors.push_back(e.what());}
    try{compareMetrics(metrics(original),metrics(result),"HASH evaluated geometry");}catch(const std::exception& e){errors.push_back(e.what());}
    bytes.clear();require(hash::exportSceneToHash(result.scene,result.meshes,bytes,1.0,true),"HASH second export false");
    hash::HashDocument doc2;requireIo(hash::decodeHashBytes(bytes,doc2,&error),"HASH second decode",error);
    try{comparePersisted(doc,doc2);}catch(const std::exception& e){errors.push_back(e.what());}
    if(!errors.empty()){std::string s;for(const auto& e:errors){if(!s.empty())s+=" | ";s+=e;}throw std::runtime_error(s);}
}
void sourceHashIdentity(const std::vector<u8>& bytes,const Model& model) {
    hash::HashDocument d;std::string error;requireIo(hash::decodeHashBytes(bytes,d,&error),"source HASH decode",error);
    Checks c;c.check(d.objects.size()==model.scene.count(),"source owner count "+std::to_string(d.objects.size())+" -> "+std::to_string(model.scene.count()));
    for(const auto& o:d.objects) {
        auto id=model.scene.findByGuid(o.id);c.check(id.isValid(),"source GUID lost: "+o.id.toHex());if(!id.isValid())continue;
        const u32 i=model.scene.toDense(id);
        c.check(o.parent==parentGuid(model.scene,i),"source parent GUID changed for "+o.name);
        const bool animatedPsr=std::any_of(model.scene.animation().tracks().begin(),model.scene.animation().tracks().end(),
            [&](const AnimationTrack& track){return track.targetGuid==o.id&&!track.keys.empty()&&track.channel<=AnimChannelKind::SclZ;});
        // A ready importer evaluates PSR at the saved playhead. Authored matrices
        // are compared directly only when no PSR track owns this object's frame;
        // evaluated local/world matrices are compared strictly on the round-trip leg.
        if(o.hasMatrix&&!animatedPsr)compareMat(c,o.matrix,model.scene.localTransforms()[i],"source local matrix "+o.name);
        if(o.hasPivot)compareMat(c,o.pivot,model.scene.localPivots()[i],"source pivot "+o.name);
    }
    c.finish("original HASH identity/affine");
}
void compareExchangeTextures(const Model& source,const Model& restored) {
    std::set<u32> usedMaterials;
    std::vector<EvaluatedOccurrence> occurrences;
    source.scene.collectEvaluatedOccurrences(occurrences,false);
    for(const auto& occurrence:occurrences) {
        usedMaterials.insert(occurrence.materialId);
        if(occurrence.meshIndex>=source.meshes.size())continue;
        const auto& mesh=source.meshes[occurrence.meshIndex];
        for(u16 slot:mesh.triMaterialIds)
            if(slot&&slot<=mesh.materialPalette.size())usedMaterials.insert(mesh.materialPalette[slot-1]);
    }
    Checks checks;
    for(u32 index:usedMaterials) {
        if(index>=source.scene.materials().size())continue;
        const auto& material=source.scene.materials()[index];
        for(u32 slot=0;slot<kMapSlotCount;++slot) {
            const u32 assetIndex=material.mapAssets[slot];
            if(assetIndex>=source.scene.textureAssets().size())continue;
            const auto& asset=source.scene.textureAssets()[assetIndex];
            bool preserved=false;
            for(const auto& targetMaterial:restored.scene.materials()) {
                const u32 targetIndex=targetMaterial.mapAssets[slot];
                if(targetIndex>=restored.scene.textureAssets().size())continue;
                const auto& candidate=restored.scene.textureAssets()[targetIndex];
                if(!asset.encodedBytes.empty())preserved|=asset.encodedBytes==candidate.encodedBytes;
                else preserved|=!asset.path.empty()&&asset.path==candidate.path;
            }
            checks.check(preserved,"referenced texture content/binding lost: "+material.name+" slot "+std::to_string(slot));
        }
    }
    checks.finish("own-format textures");
}
void ownFormatRoundtrip(const Model& original,const Fixture& f,const fs::path& temp,JobSystem& jobs) {
    const auto ext=lower(utf8(f.path.extension()));if(ext==".hash")return;
    std::vector<u8> bytes;bool ok=false;std::string error;
    const fs::path output=temp/("fixture-"+utf8(f.path.filename()));
    if(ext==".obj") {ok=io::saveObjFile(output,original.scene,original.meshes,1000,&error);if(ok)bytes=read(output,false);}
    else if(ext==".ply")ok=io::exportSceneToPlyBytes(original.scene,original.meshes,bytes,true,1000);
    else if(ext==".vtk")ok=io::exportSceneToVtkBytes(original.scene,original.meshes,bytes,1000);
    else if(ext==".3mf")ok=io::exportSceneTo3mfBytes(original.scene,original.meshes,bytes,1000);
    else if(ext==".step"||ext==".stp")ok=io::exportSceneToStepBytes(original.scene,original.meshes,bytes,1000);
    else if(ext==".dxf")ok=io::exportSceneToDxfBytes(original.scene,original.meshes,bytes,1000);
    else if(ext==".svg")ok=io::exportSceneToSvgBytes(original.scene,original.meshes,bytes,1000);
    else if(ext==".stl")ok=io::exportSceneToStlBytes(original.scene,original.meshes,bytes,1000);
    else if(ext==".glb")ok=io::exportSceneToGlbBytes(original.scene,original.meshes,bytes);
    else if(ext==".gltf") {ok=io::exportSceneToGltfJsonBytes(original.scene,original.meshes,bytes);if(ok){std::ofstream s(output,std::ios::binary);s.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));require(s.good(),"cannot write generated glTF");}}
    require(ok,"own-format export false: "+error);require(!bytes.empty(),"own-format export empty");
    Model result;requireIo(importBytes(bytes,ext,output,result,jobs,error),"own-format reimport",error);validate(result);
    compareMetrics(metrics(original),metrics(result),"own-format geometry",ext==".step"||ext==".stp",ext==".svg");
    if(ext==".glb"||ext==".gltf"||ext==".obj")compareExchangeTextures(original,result);
}
void runFixture(const Fixture& f,const fs::path& temp) {
    if(f.lfsPointer)throw matrix_runner::InfrastructureError("Git LFS fixture payload is missing: "+f.relative);
    const auto bytes=read(f.path);const auto ext=lower(utf8(f.path.extension()));
    JobSystem jobs(2);Model m;std::string error;
    if(f.expectedReject){
        EntityCreateDesc d;d.kind=EntityKind::Group;d.name="fixture-rejection-sentinel";d.guid=Guid128::fromSeed(0xc0a1);
        d.local=Mat4d::translation({1.25,2.5,-3.75});const auto id=m.scene.createEntity(d);m.scene.evaluateHierarchy(jobs);
        const bool accepted=importBytes(bytes,ext,f.path,m,jobs,error);
        require(!accepted,"documented unsupported/empty fixture accepted");
        require(!error.empty(),"documented fixture rejection returned no error");
        require(m.scene.count()==1&&m.scene.findByGuid(d.guid).isValid()&&m.scene.names()[m.scene.toDense(id)]==d.name,"rejection replaced sentinel scene");
        return;
    }
    requireIo(importBytes(bytes,ext,f.path,m,jobs,error),"initial import false",error);
    validate(m);
    std::vector<std::string> failures;
    if(ext==".hash")try{sourceHashIdentity(bytes,m);}catch(const std::exception& e){failures.push_back(e.what());}
    try{hashRoundtrip(m,jobs);}catch(const std::exception& e){failures.push_back(e.what());}
    // Continue the independent format leg even when HASH metadata preservation already failed.
    if(ext!=".hash")try{ownFormatRoundtrip(m,f,temp,jobs);}catch(const std::exception& e){failures.push_back(e.what());}
    if(!failures.empty()){std::string out;for(const auto& s:failures){if(!out.empty())out+=" | ";out+=s;}throw std::runtime_error(out);}
}
std::vector<std::pair<std::string,std::function<void()>>> buildFixtureCases(const fs::path& repo,const fs::path& temp) {
    std::vector<std::pair<std::string,std::function<void()>>> cases;
    for(const auto& f:inventory(repo))if(f.bytes<=fixtureByteLimit)
        cases.emplace_back("corpus/"+f.relative,[f,temp,repo]{fs::current_path(repo);runFixture(f,temp);});
    return cases;
}
} // namespace corpus


// A single deterministic Plant is sufficient to detect persistent material/asset
// accumulation. All three cycles run before the final assertion, preserving the
// complete growth series in the failure diagnostic.
namespace supplemental {
std::vector<std::pair<std::string,std::function<void()>>> buildPlantCases() {
    using namespace frame;
    return {{"roundtrip/hash/plant_material_asset_stability",[] {
        JobSystem jobs(1);
        SceneStore scene;
        std::vector<CanonicalMesh> meshes;
        EntityCreateDesc plant;
        plant.guid=Guid128::fromSeed(42);
        plant.kind=EntityKind::Plant;
        plant.name="One deterministic Oak";
        plant.plantParams=plants::defaultPlantParams(plants::PlantPreset::Oak,1.0);
        plant.plantParams.density=1;
        plant.plantParams.branching=1;
        plant.plantParams.growth=5;
        scene.createEntity(plant);
        scene.evaluateHierarchy(jobs);
        std::vector<u32> rebuilt;
        scene.evaluateCadGenerators(meshes,rebuilt,{},{},&jobs);
        scene.evaluateHierarchy(jobs);
        if(scene.count()!=1 || meshes.empty()) throw std::runtime_error("Plant fixture did not evaluate");
        const size_t initialMaterials=scene.materials().size();
        const size_t initialAssets=scene.textureAssets().size();
        auto textureBytes=[](const SceneStore& s){size_t n=0;for(const auto& a:s.textureAssets())n+=a.encodedBytes.size();return n;};
        const size_t initialTextureBytes=textureBytes(scene);
        std::ostringstream summary;
        summary<<"initial materials="<<initialMaterials<<" assets="<<initialAssets<<" textureBytes="<<initialTextureBytes;
        bool stable=true;
        for(int cycle=1;cycle<=3;++cycle) {
            std::vector<u8> bytes;
            if(!hash::exportSceneToHash(scene,meshes,bytes,1.0,true)) throw std::runtime_error("Plant HASH export failed at cycle "+std::to_string(cycle));
            hash::HashDocument document;std::string error;
            if(!hash::decodeHashBytes(bytes,document,&error)) throw std::runtime_error("Plant HASH decode failed: "+error);
            hash::HashImportResult result;
            if(!hash::importHashToScene(document,scene,meshes,jobs,result,1.0)) throw std::runtime_error("Plant HASH import failed at cycle "+std::to_string(cycle));
            summary<<"; cycle="<<cycle<<" exportedBytes="<<bytes.size()
                   <<" savedMaterials="<<document.materials.size()<<" savedAssets="<<document.assets.size()
                   <<" loadedMaterials="<<scene.materials().size()<<" loadedAssets="<<scene.textureAssets().size()
                   <<" textureBytes="<<textureBytes(scene);
            stable=stable && scene.count()==1 && scene.findByGuid(plant.guid).isValid()
                && scene.materials().size()==initialMaterials
                && scene.textureAssets().size()==initialAssets
                && textureBytes(scene)==initialTextureBytes;
        }
        if(!stable) throw std::runtime_error(summary.str()+
            "; HASH plant material/asset accumulation: native/src/io/hash_codec.cpp:1260-1289,1514-1568,2419-2423,2925-2988,3332-3355; generation native/src/scene/scene_store.cpp:3851-3910");
    }}};
}
} // namespace supplemental



namespace supplemental_images {
std::vector<std::pair<std::string,std::function<void()>>> buildCases(const std::filesystem::path& repo) {
    return {{"contract/gltf/external_image_companions",[repo] {
        using namespace frame;
        const auto dir=repo/"tests/scenes/DamagedHelmet";
        // Pinned repository fixture declares these five material image companions.
        // Compare supplied bytes and mapped slots; no image decoder or GPU is involved.
        const std::array<std::pair<const char*,u32>,5> files={{{"Default_albedo.jpg",kMapColor},
            {"Default_metalRoughness.jpg",kMapMetalRough},{"Default_emissive.jpg",kMapEmission},
            {"Default_AO.jpg",kMapAo},{"Default_normal.jpg",kMapNormal}}};
        rt::Bundle model;
        io::MeshImportResult result;
        std::string error;
        const bool ok=io::importGltfJsonFile(dir/"DamagedHelmet.gltf",model.scene,model.meshes,model.jobs,result,false,&error);
        rt::expect(ok,"external-buffer/image glTF import: "+error);
        corpus::Checks checks;
        for(const auto& [name,slot]:files) {
            if(!std::filesystem::is_regular_file(dir/name))
                throw matrix_runner::InfrastructureError(std::string("Missing pinned image companion: ")+name);
            const auto expected=corpus::read(dir/name);
            bool bound=false;
            for(const auto& material:model.scene.materials()) {
                const u32 index=material.mapAssets[slot];
                if(index<model.scene.textureAssets().size())bound|=model.scene.textureAssets()[index].encodedBytes==expected;
            }
            checks.check(bound,std::string("existing external image not imported/bound: ")+name);
        }
        checks.finish("glTF external companion import");
    }}};
}
} // namespace supplemental_images


// Minimal HASH readiness witness: per-owner animation is valid without a global parameters record.
namespace supplemental_animation {
std::vector<rt::Case> buildCases() {
    std::vector<rt::Case> cases;
    for (bool global : {false, true}) {
        cases.emplace_back(std::string("contract/hash/animation_") + (global ? "with" : "without") + "_global_parameters", [global] {
            using namespace frame;
            rt::Bundle source, loaded;
            Mat4d local = Mat4d::translation({0, .003, -.004});
            local.m[4] = .125; local.m[8] = -.0625; // Translation animation must keep the authored shear.
            const auto id = rt::add(source, "Per-owner animation witness", 5001, EntityKind::Group, EntityId::invalid(), local);
            const Mat4d pivot = Mat4d::translation({.002, -.001, .005});
            source.scene.setLocalPivot(id, pivot);
            source.scene.animation().setKey(rt::guid(5001), AnimChannelKind::PosX, 0, 25.0, InterpMode::Linear);
            source.scene.animation().setKey(rt::guid(5001), AnimChannelKind::PosX, 90, 75.0, InterpMode::Linear);
            // A keyed position channel owns the whole evaluated vector; author the other axes explicitly.
            source.scene.animation().setKey(rt::guid(5001), AnimChannelKind::PosY, 0, 3.0, InterpMode::Linear);
            source.scene.animation().setKey(rt::guid(5001), AnimChannelKind::PosZ, 0, -4.0, InterpMode::Linear);
            source.scene.evaluateHierarchy(source.jobs);
            std::vector<u8> bytes; std::string error; hash::HashDocument document;
            rt::expect(hash::exportSceneToHash(source.scene, source.meshes, bytes, 1000, true), "animation witness export");
            rt::expect(hash::decodeHashBytes(bytes, document, &error), "animation witness decode: " + error);
            rt::expect(document.objects.size() == 1 && document.objects[0].parameters &&
                       document.objects[0].parameters->findKey("animation"), "canonical per-owner animation exists");
            rt::expect(document.globalParameters.has_value(), "native exporter generated optional global metadata");
            if (!global) document.globalParameters.reset();
            hash::HashImportResult result;
            rt::expect(hash::importHashToScene(document, loaded.scene, loaded.meshes, loaded.jobs, result, .001), "animation witness import");
            const auto restored = loaded.scene.findByGuid(rt::guid(5001));
            rt::expect(restored.isValid(), "animated owner GUID preserved");
            rt::expect(loaded.scene.animation().findTrack(rt::guid(5001), AnimChannelKind::PosX) != nullptr,
                       "per-owner track survived import");
            const u32 dense = loaded.scene.toDense(restored);
            local.m[12] = .025;
            // No explicit evaluateIntoScene is called after import: successful import must be ready.
            rt::sameMatrix(local, loaded.scene.localTransforms()[dense], "initial keyframed local frame");
            rt::sameMatrix(local, loaded.scene.worldTransforms()[dense], "initial keyframed world frame");
            rt::sameMatrix(pivot, loaded.scene.localPivots()[dense], "animation-independent pivot");
        });
    }
    return cases;
}
} // namespace supplemental_animation



namespace matrix_runner {
std::string inventoryJson(const std::vector<corpus::Fixture>& inventory, const std::vector<std::string>& missing) {
    std::ostringstream s;
    s << "{\"file_limit_bytes\":" << fixtureLimitBytes << ",\"files\":[";
    for (size_t i = 0; i < inventory.size(); ++i) {
        const auto& f = inventory[i];
        if (i) s << ',';
        s << "{\"path\":" << jsonString(f.relative) << ",\"bytes\":" << f.bytes
          << ",\"checkout_bytes\":" << f.checkoutBytes << ",\"lfs_pointer\":" << (f.lfsPointer ? "true" : "false")
          << ",\"expected_reject\":" << (f.expectedReject ? "true" : "false")
          << ",\"over_limit\":" << (f.bytes > fixtureLimitBytes ? "true" : "false") << '}';
    }
    s << "],\"absent_requested_directories\":[";
    for (size_t i = 0; i < missing.size(); ++i) { if (i) s << ','; s << jsonString(missing[i]); }
    s << "]}";
    return s.str();
}

int run(int argc, char** argv) {
#if !defined(__linux__) && !defined(_WIN32)
    (void)argc; (void)argv;
    std::cerr << "This matrix requires Linux or Windows process isolation; no unsafe in-process fallback.\n";
    return 2;
#else
    const Options o = parseOptions(argc, argv);
#if defined(_WIN32)
    if (!o.winSelfTest.empty() || !o.winChildId.empty()) {
        ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        ::_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        Packet p{};
        auto fail = [&](unsigned code, const char* text) {
            p.code = code;
            p.length = static_cast<std::uint32_t>(std::min(std::strlen(text), sizeof(p.message) - 1));
            std::memcpy(p.message, text, p.length);
        };
        auto writePktAndExit = [&]() -> int {
            std::cout.flush(); std::cerr.flush();
            if (!o.winPkt.empty()) {
                std::ofstream pout(o.winPkt, std::ios::binary | std::ios::trunc);
                if (pout) pout.write(reinterpret_cast<const char*>(&p), sizeof(p));
            }
            std::_Exit(p.code == 0 ? 0 : (p.code == 3 ? 2 : 1));
        };
        try {
            if (!o.winSelfTest.empty()) {
                if (o.winSelfTest == "control-pass") {}
                else if (o.winSelfTest == "control-failure") throw std::runtime_error("intentional harness assertion");
                else if (o.winSelfTest == "control-signal") { ::raise(SIGABRT); std::_Exit(3); }
                else if (o.winSelfTest == "control-timeout") { for (;;) ::Sleep(1000); }
                else if (o.winSelfTest == "control-allocation") { std::vector<unsigned char> data(1024 * MiB); data.back() = 1; }
                else throw InfrastructureError("Unknown self-test control: " + o.winSelfTest);
            } else {
                std::vector<TestCase> all;
                auto add = [&](CaseList cases) {
                    for (auto& [id, body] : cases) {
                        const auto group = id.substr(0, id.find('/'));
                        all.push_back({std::move(id), group, std::move(body), {}});
                    }
                };
                add(rt::buildRoundtripCases(o.repo, o.winTemp / "roundtrip"));
                add(supplemental::buildPlantCases());
                add(supplemental_images::buildCases(o.repo));
                add(supplemental_animation::buildCases());
                add(neg::buildNegativeCases(o.repo, o.winTemp / "negative"));
                add(corpus::buildFixtureCases(o.repo, o.winTemp / "corpus"));
                bool found = false;
                for (const auto& tc : all) {
                    if (tc.id == o.winChildId) { found = true; tc.body(); break; }
                }
                if (!found) throw InfrastructureError("Unknown child case id: " + o.winChildId);
            }
        }
        catch (const InfrastructureError& e) { fail(3, e.what()); }
        catch (const std::bad_alloc&) { fail(2, "Importer escaped with std::bad_alloc under the address-space budget"); }
        catch (const std::exception& e) { fail(1, e.what()); }
        catch (...) { fail(1, "Unexpected non-standard exception"); }
        return writePktAndExit();
    }
    const auto pidVal = static_cast<unsigned long>(::GetCurrentProcessId());
#else
    const auto pidVal = static_cast<unsigned long>(::getpid());
#endif
    const auto suffix = std::to_string(pidVal) + "-" + std::to_string(Clock::now().time_since_epoch().count());
    TempDirectory temp{fs::temp_directory_path() / ("frame-io-w3a-" + suffix), o.keepTemp};
    if (!fs::create_directory(temp.path)) throw std::runtime_error("Cannot create isolated temporary directory");
    fs::create_directory(temp.path / "roundtrip"); fs::create_directory(temp.path / "corpus");
#if defined(_WIN32)
    gWinChildConfig = {o.repo, temp.path, o.fixtureTimeoutMs};
#endif

    // Control failures are checked separately and never added to product PASS totals.
    verifyIsolation(temp.path);
    if (o.selfTestOnly) {
        std::cout << "{\"event\":\"harness_self_test\",\"status\":\"PASS\",\"checks\":5}\n";
        return 0;
    }
    const auto inventory = corpus::inventory(o.repo);
    const auto missing = corpus::missingDirectories(o.repo);
    if (inventory.empty()) throw std::runtime_error("No real fixtures discovered; corpus coverage is missing");
    const auto inventoryText = inventoryJson(inventory, missing);
    std::vector<TestCase> all;
    auto add = [&](CaseList cases) {
        for (auto& [id, body] : cases) {
            const auto group = id.substr(0, id.find('/'));
            Limits limits;
            if (group == "negative" || group == "boundary") limits = {5000, 512 * MiB, 128 * 1024, 8 * MiB};
            else if (group == "corpus") limits.wallMs = o.fixtureTimeoutMs;
            all.push_back({std::move(id), group, std::move(body), limits});
        }
    };
    add(rt::buildRoundtripCases(o.repo, temp.path / "roundtrip"));
    add(supplemental::buildPlantCases());
    add(supplemental_images::buildCases(o.repo));
    add(supplemental_animation::buildCases());
    add(neg::buildNegativeCases(o.repo, temp.path / "negative"));
    add(corpus::buildFixtureCases(o.repo, temp.path / "corpus"));
    std::set<std::string> ids;
    size_t negatives = 0;
    for (const auto& test : all) {
        if (!ids.insert(test.id).second) throw std::runtime_error("Duplicate case ID: " + test.id);
        if (test.group == "negative") ++negatives;
    }
    if (negatives < 60) throw std::runtime_error("Negative-input coverage below required 60 cases");
    std::vector<TestCase> selected;
    for (auto& test : all) {
        if (!o.exact.empty() && test.id != o.exact) continue;
        if (!o.filter.empty() && test.id.find(o.filter) == std::string::npos) continue;
        selected.push_back(std::move(test));
    }
    if (selected.empty()) throw std::runtime_error("No cases matched; this is not a passing run");
    if (o.list) {
        for (const auto& test : selected) std::cout << test.id << '\n';
        return 0;
    }

    const auto started = Clock::now();
    std::cout << "{\"event\":\"suite_begin\",\"schema_version\":1,\"harness_self_test\":\"PASS\",\"selected\":"
        << selected.size() << ",\"available\":" << all.size() << ",\"negative_cases_available\":" << negatives
        << ",\"repo_root\":" << jsonString(o.repo.string()) << ",\"temp_directory\":" << jsonString(temp.path.string())
        << ",\"partial_run\":" << ((!o.filter.empty() || !o.exact.empty()) ? "true" : "false")
        << ",\"inventory\":" << inventoryText << "}\n" << std::flush;
    std::vector<Result> results;
    size_t pass = 0, fail = 0, skip = 0, errors = 0;
    std::map<std::string, std::map<std::string, size_t>> counts;
    for (const auto& f : inventory) if (f.bytes > fixtureLimitBytes) {
        ++skip;
        std::cout << "{\"event\":\"fixture_skip\",\"path\":" << jsonString(f.relative) << ",\"bytes\":" << f.bytes
            << ",\"reason\":\"exceeds explicit 30000000-byte fixture limit\"}\n";
    }
    for (size_t i = 0; i < selected.size(); ++i) {
        const auto& test = selected[i];
        std::cout << "{\"event\":\"case_start\",\"ordinal\":" << (i + 1) << ",\"id\":" << jsonString(test.id) << "}\n" << std::flush;
        Result r = isolated(test, temp.path / ("case-" + std::to_string(i) + ".log"));
        if (r.status == "PASS") ++pass; else ++fail;
        if (r.status == "ERROR") ++errors;
        ++counts[r.group][r.status];
        std::cout << "{\"event\":\"case_result\",\"result\":" << resultJson(r) << "}\n" << std::flush;
        results.push_back(std::move(r));
    }
    const double elapsed = std::chrono::duration<double>(Clock::now() - started).count();
    std::ostringstream summary;
    summary << "{\"status\":" << jsonString(errors ? "ERROR" : (fail ? "FAIL" : "PASS"))
        << ",\"passed\":" << pass << ",\"failed\":" << fail << ",\"skipped_over_limit\":" << skip
        << ",\"executed\":" << results.size() << ",\"available\":" << all.size()
        << ",\"elapsed_seconds\":" << std::fixed << std::setprecision(3) << elapsed << ",\"groups\":{";
    bool firstGroup = true;
    for (const auto& [group, statuses] : counts) {
        if (!firstGroup) summary << ',';
        firstGroup = false;
        summary << jsonString(group) << ":{";
        bool firstStatus = true;
        for (const auto& [status, count] : statuses) { if (!firstStatus) summary << ','; firstStatus = false; summary << jsonString(status) << ':' << count; }
        summary << '}';
    }
    summary << "}}";
    std::cout << "{\"event\":\"suite_end\",\"summary\":" << summary.str() << "}\n" << std::flush;
    if (!o.json.empty()) {
        if (!o.json.parent_path().empty()) fs::create_directories(o.json.parent_path());
        std::ofstream out(o.json, std::ios::binary);
        if (!out) throw std::runtime_error("Cannot create JSON report: " + o.json.string());
#if defined(__VERSION__)
        const char* compilerVer = __VERSION__;
#elif defined(_MSC_FULL_VER)
        const std::string compilerVerStr = "MSVC " + std::to_string(_MSC_FULL_VER);
        const char* compilerVer = compilerVerStr.c_str();
#else
        const char* compilerVer = "unknown";
#endif
        out << "{\"schema_version\":1,\"suite\":\"pro-w3a-io-roundtrip-matrix\",\"compiler\":" << jsonString(compilerVer)
            << ",\"cxx\":" << __cplusplus << ",\"harness_self_test\":\"PASS\",\"partial_run\":"
            << ((!o.filter.empty() || !o.exact.empty()) ? "true" : "false")
            << ",\"limits\":{\"negative_wall_ms\":5000,\"negative_address_mib\":512,\"negative_peak_rss_mib\":128,\"corpus_wall_ms\":"
            << o.fixtureTimeoutMs << ",\"positive_address_mib\":3072},\"summary\":" << summary.str()
            << ",\"inventory\":" << inventoryText << ",\"results\":[\n";
        for (size_t i = 0; i < results.size(); ++i) { if (i) out << ",\n"; out << resultJson(results[i]); }
        out << "\n]}\n";
        out.close();
        if (!out) throw std::runtime_error("Writing JSON report failed");
    }
    if (o.keepTemp) std::cerr << "Retained reproduction files: " << temp.path << '\n';
    return errors ? 2 : (fail ? 1 : 0);
#endif
}
} // namespace matrix_runner

int main(int argc, char** argv) {
    try { return matrix_runner::run(argc, argv); }
    catch (const std::exception& e) {
        std::cerr << "{\"event\":\"infrastructure_error\",\"message\":" << matrix_runner::jsonString(e.what()) << "}\n";
        return 2;
    }
}
