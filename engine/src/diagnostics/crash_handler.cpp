// engine/src/diagnostics/crash_handler.cpp
// M8-02: in-process crash capture (see diagnostics/crash_handler.h).
//
// Everything reachable from the POSIX signal handler is async-signal-safe in
// practice: write(2)/open(2) on preformatted static buffers, _Unwind_Backtrace
// (libgcc finds FDEs through _dl_find_object on glibc 2.35+) and
// dl_iterate_phdr. No allocation, locale, stdio or C++ streams.
#include "diagnostics/crash_handler.h"
#include "core/job_system.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <system_error>
#include <thread>

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(memory_sanitizer)
#define GE_CRASH_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define GE_CRASH_SANITIZED 1
#endif

#if defined(_MSC_VER)
#define GE_CRASH_NOINLINE __declspec(noinline)
#else
#define GE_CRASH_NOINLINE __attribute__((noinline))
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h must precede dbghelp.h.
#include <dbghelp.h>
#elif defined(__linux__)
#include <csignal>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <signal.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>
#define GE_CRASH_POSIX 1
#endif

namespace ge::diagnostics
{
namespace
{

std::atomic<bool> g_installed{false};
char g_directory[3840] = {};
char g_application[64] = {};
char g_version[64] = {};
// Set by the terminate handler, reported by the SIGABRT that follows.
char g_reason[512] = {};
std::terminate_handler g_previousTerminate = nullptr;

bool validName(const std::string& s, std::size_t max)
{
    if (s.empty() || s.size() >= max) {
        return false;
    }
    for (const char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return true;
}

void copyInto(char* destination, std::size_t size, const char* source)
{
    std::size_t i = 0;
    for (; source != nullptr && source[i] != '\0' && i + 1 < size; ++i) {
        destination[i] = source[i];
    }
    destination[i] = '\0';
}

// copyInto for a report field: the report is one field per line, so a line
// break in an exception message would start a bogus field and the whole
// report would fail to parse. Backslash, newline and carriage return are
// escaped (scripts/gecrash.py undoes it), other control characters become
// '?', and an escape is never cut in half at the end of the buffer.
void copyEscaped(char* destination, std::size_t size, const char* source)
{
    std::size_t used = 0;
    for (; source != nullptr && *source != '\0'; ++source) {
        const char c = *source;
        const char escaped = c == '\\' ? '\\' : c == '\n' ? 'n' : c == '\r' ? 'r' : '\0';
        const std::size_t width = escaped != '\0' ? 2 : 1;
        if (used + width + 1 > size) {
            break;
        }
        if (escaped != '\0') {
            destination[used++] = '\\';
            destination[used++] = escaped;
        } else {
            const auto byte = static_cast<unsigned char>(c);
            destination[used++] = byte < 0x20 || byte == 0x7f ? '?' : c;
        }
    }
    destination[used] = '\0';
}

#if defined(GE_CRASH_POSIX)

// --- Async-signal-safe report writer ------------------------------------------

class Writer
{
public:
    explicit Writer(int fd) : m_fd(fd) {}
    ~Writer()
    {
        flush();
    }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    Writer(Writer&&) = delete;
    Writer& operator=(Writer&&) = delete;

    void put(const char* s)
    {
        for (; s != nullptr && *s != '\0'; ++s) {
            putChar(*s);
        }
    }
    void putChar(char c)
    {
        if (m_used == sizeof m_buffer) {
            flush();
        }
        m_buffer[m_used++] = c;
    }
    void decimal(std::uint64_t v)
    {
        char digits[24];
        int n = 0;
        do {
            digits[n++] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v != 0);
        while (n > 0) {
            putChar(digits[--n]);
        }
    }
    void hex(std::uint64_t v)
    {
        put("0x");
        bool started = false;
        for (int shift = 60; shift >= 0; shift -= 4) {
            const unsigned nibble =
                static_cast<unsigned>((v >> static_cast<unsigned>(shift)) & 0xFu);
            if (nibble != 0 || started || shift == 0) {
                putChar("0123456789abcdef"[nibble]);
                started = true;
            }
        }
    }
    void bytes(const unsigned char* p, std::size_t n)
    {
        for (std::size_t i = 0; i < n; ++i) {
            putChar("0123456789abcdef"[p[i] >> 4u]);
            putChar("0123456789abcdef"[p[i] & 0xFu]);
        }
    }
    void flush()
    {
        std::size_t done = 0;
        while (done < m_used) {
            const ssize_t n = ::write(m_fd, m_buffer + done, m_used - done);
            if (n <= 0) {
                break;
            }
            done += static_cast<std::size_t>(n);
        }
        m_used = 0;
    }

private:
    int m_fd;
    char m_buffer[2048] = {};
    std::size_t m_used = 0;
};

const char* signalName(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGBUS:
        return "SIGBUS";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    case SIGABRT:
        return "SIGABRT";
    default:
        return "signal";
    }
}

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
struct sigaction g_previous[sizeof kSignals / sizeof kSignals[0]] = {};
std::atomic_flag g_handling = ATOMIC_FLAG_INIT;
constexpr std::size_t kSignalStackBytes = 128 * 1024;
alignas(16) unsigned char g_altStack[kSignalStackBytes];
stack_t g_previousStack = {};

// A signal stack for one thread other than the one that installed the
// handler (see prepareThreadForCrashReports). Freed when the thread exits.
class ThreadSignalStack
{
public:
    ThreadSignalStack() = default;
    ThreadSignalStack(const ThreadSignalStack&) = delete;
    ThreadSignalStack& operator=(const ThreadSignalStack&) = delete;
    ThreadSignalStack(ThreadSignalStack&&) = delete;
    ThreadSignalStack& operator=(ThreadSignalStack&&) = delete;
    ~ThreadSignalStack()
    {
        if (m_memory != nullptr) {
            stack_t disable = {};
            disable.ss_flags = SS_DISABLE;
            sigaltstack(&disable, nullptr);
            std::free(m_memory); // NOLINT(cppcoreguidelines-owning-memory)
        }
    }

    void install() noexcept
    {
        stack_t current = {};
        if (m_memory != nullptr ||
            (sigaltstack(nullptr, &current) == 0 && (current.ss_flags & SS_DISABLE) == 0)) {
            return; // this thread already has one (ours, or a sanitizer's)
        }
        void* memory = std::malloc(kSignalStackBytes); // NOLINT(cppcoreguidelines-owning-memory)
        if (memory == nullptr) {
            return;
        }
        stack_t stack = {};
        stack.ss_sp = memory;
        stack.ss_size = kSignalStackBytes;
        if (sigaltstack(&stack, nullptr) != 0) {
            std::free(memory); // NOLINT(cppcoreguidelines-owning-memory)
            return;
        }
        m_memory = memory;
    }

private:
    void* m_memory = nullptr;
};
thread_local ThreadSignalStack t_signalStack;

struct BacktraceState {
    Writer* out;
    int count;
};

_Unwind_Reason_Code backtraceFrame(_Unwind_Context* context, void* argument)
{
    auto* state = static_cast<BacktraceState*>(argument);
    if (state->count >= 64) {
        return _URC_END_OF_STACK;
    }
    int beforeInstruction = 0;
    const _Unwind_Ptr ip = _Unwind_GetIPInfo(context, &beforeInstruction);
    if (ip == 0) {
        return _URC_END_OF_STACK;
    }
    state->out->put("frame ");
    state->out->hex(static_cast<std::uint64_t>(ip));
    // 1: an exact instruction (a signal frame); 0: a return address.
    state->out->put(beforeInstruction != 0 ? " exact\n" : " return\n");
    ++state->count;
    return _URC_NO_REASON;
}

int moduleCallback(dl_phdr_info* info, std::size_t /*size*/, void* argument)
{
    auto* out = static_cast<Writer*>(argument);
    std::uint64_t low = ~std::uint64_t{0};
    std::uint64_t high = 0;
    const unsigned char* buildId = nullptr;
    std::size_t buildIdSize = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr)& ph = info->dlpi_phdr[i];
        if (ph.p_type == PT_LOAD) {
            const std::uint64_t start = info->dlpi_addr + ph.p_vaddr;
            low = start < low ? start : low;
            high = start + ph.p_memsz > high ? start + ph.p_memsz : high;
        } else if (ph.p_type == PT_NOTE && buildId == nullptr) {
            // The note is mapped at load bias + its virtual address.
            const auto* p =
                reinterpret_cast<const unsigned char*>( // NOLINT(performance-no-int-to-ptr)
                    info->dlpi_addr + ph.p_vaddr);
            const unsigned char* end = p + ph.p_memsz;
            while (p + sizeof(ElfW(Nhdr)) <= end) {
                const auto* note = reinterpret_cast<const ElfW(Nhdr)*>(p);
                const unsigned char* name = p + sizeof(ElfW(Nhdr));
                const std::size_t nameSize = (note->n_namesz + 3u) & ~3u;
                const unsigned char* desc = name + nameSize;
                if (desc + note->n_descsz > end) {
                    break;
                }
                if (note->n_type == NT_GNU_BUILD_ID && note->n_namesz == 4 &&
                    std::memcmp(name, "GNU", 4) == 0) {
                    buildId = desc;
                    buildIdSize = note->n_descsz;
                    break;
                }
                p = desc + ((note->n_descsz + 3u) & ~3u);
            }
        }
    }
    if (high == 0) {
        return 0;
    }
    out->put("module ");
    out->hex(low);
    out->putChar(' ');
    out->hex(high);
    out->putChar(' ');
    out->hex(static_cast<std::uint64_t>(info->dlpi_addr));
    out->putChar(' ');
    if (buildId != nullptr && buildIdSize > 0) {
        out->bytes(buildId, buildIdSize);
    } else {
        out->putChar('-');
    }
    out->putChar(' ');
    const char* name = info->dlpi_name;
    if (name == nullptr || name[0] == '\0') {
        // The main executable has no name here.
        char exe[1024];
        const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof exe - 1);
        exe[n > 0 ? n : 0] = '\0';
        out->put(n > 0 ? exe : "[main]");
    } else {
        out->put(name);
    }
    out->putChar('\n');
    return 0;
}

void writeReport(int sig, const siginfo_t* info, const void* context)
{
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    char path[sizeof g_directory + 160];
    {
        // <directory>/<application>-<unix seconds>-<pid>.gecrash
        std::size_t n = 0;
        auto append = [&](const char* s) {
            for (; *s != '\0' && n + 1 < sizeof path; ++s) {
                path[n++] = *s;
            }
        };
        auto appendDecimal = [&](std::uint64_t v) {
            char d[24];
            int k = 0;
            do {
                d[k++] = static_cast<char>('0' + v % 10);
                v /= 10;
            } while (v != 0);
            while (k > 0 && n + 1 < sizeof path) {
                path[n++] = d[--k];
            }
        };
        append(g_directory);
        append("/");
        append(g_application);
        append("-");
        appendDecimal(static_cast<std::uint64_t>(now.tv_sec));
        append("-");
        appendDecimal(static_cast<std::uint64_t>(::getpid()));
        append(".gecrash");
        path[n] = '\0';
    }
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        return;
    }
    {
        Writer out(fd);
        out.put("gecrash 1\napplication ");
        out.put(g_application);
        out.put("\nversion ");
        out.put(g_version);
        out.put("\npid ");
        out.decimal(static_cast<std::uint64_t>(::getpid()));
        out.put("\ntime ");
        out.decimal(static_cast<std::uint64_t>(now.tv_sec));
        out.put("\nsignal ");
        out.decimal(static_cast<std::uint64_t>(sig));
        out.putChar(' ');
        out.put(signalName(sig));
        if (info != nullptr) {
            out.put("\ncode ");
            out.decimal(static_cast<std::uint64_t>(static_cast<std::uint32_t>(info->si_code)));
            out.put("\naddress ");
            out.hex(reinterpret_cast<std::uintptr_t>(info->si_addr));
        }
        if (g_reason[0] != '\0') {
            out.put("\nreason ");
            out.put(g_reason);
        }
        out.putChar('\n');
        if (context != nullptr) {
            const auto* uc = static_cast<const ucontext_t*>(context);
#if defined(__x86_64__)
            out.put("pc ");
            out.hex(static_cast<std::uint64_t>(uc->uc_mcontext.gregs[REG_RIP]));
            out.put("\nsp ");
            out.hex(static_cast<std::uint64_t>(uc->uc_mcontext.gregs[REG_RSP]));
            out.putChar('\n');
#elif defined(__aarch64__)
            out.put("pc ");
            out.hex(static_cast<std::uint64_t>(uc->uc_mcontext.pc));
            out.put("\nsp ");
            out.hex(static_cast<std::uint64_t>(uc->uc_mcontext.sp));
            out.putChar('\n');
#else
            (void)uc;
#endif
        }
        BacktraceState state{&out, 0};
        _Unwind_Backtrace(backtraceFrame, &state);
        dl_iterate_phdr(moduleCallback, &out);
        out.put("end\n");
    }
    ::fsync(fd);
    ::close(fd);
}

void onSignal(int sig, siginfo_t* info, void* context)
{
    if (!g_handling.test_and_set()) {
        writeReport(sig, info, context);
    }
    // Die with the original signal, so the OS still records the crash (core
    // dump, systemd-coredump, the parent's exit status).
    struct sigaction fallback = {};
    fallback.sa_handler = SIG_DFL;
    sigemptyset(&fallback.sa_mask);
    sigaction(sig, &fallback, nullptr);
    sigset_t unblock;
    sigemptyset(&unblock);
    sigaddset(&unblock, sig);
    sigprocmask(SIG_UNBLOCK, &unblock, nullptr);
    raise(sig);
    _exit(128 + sig);
}

#elif defined(_WIN32)

wchar_t g_wideDirectory[MAX_PATH] = {};
LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;
std::atomic_flag g_handling = ATOMIC_FLAG_INIT;

LONG WINAPI onUnhandledException(EXCEPTION_POINTERS* exception)
{
    if (g_handling.test_and_set()) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    SYSTEMTIME st;
    GetSystemTime(&st);
    wchar_t base[MAX_PATH + 64];
    wsprintfW(base, L"%s\\%S-%04u%02u%02u%02u%02u%02u-%lu", g_wideDirectory, g_application,
              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
              GetCurrentProcessId());
    wchar_t dumpPath[MAX_PATH + 80];
    wsprintfW(dumpPath, L"%s.dmp", base);
    const HANDLE dump = CreateFileW(dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = exception;
        mei.ClientPointers = FALSE;
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump,
                          static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo |
                                                     MiniDumpWithIndirectlyReferencedMemory),
                          &mei, nullptr, nullptr);
        CloseHandle(dump);
    }
    wchar_t reportPath[MAX_PATH + 80];
    wsprintfW(reportPath, L"%s.gecrash", base);
    const HANDLE report = CreateFileW(reportPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (report != INVALID_HANDLE_VALUE) {
        char text[1024];
        const int n = wsprintfA(text,
                                "gecrash 1\napplication %s\nversion %s\npid %lu\n"
                                "exception 0x%08lx\naddress 0x%p\nreason %s\nminidump %S\nend\n",
                                g_application, g_version, GetCurrentProcessId(),
                                exception->ExceptionRecord->ExceptionCode,
                                exception->ExceptionRecord->ExceptionAddress,
                                g_reason[0] != '\0' ? g_reason : "-", dumpPath);
        DWORD written = 0;
        WriteFile(report, text, static_cast<DWORD>(n), &written, nullptr);
        CloseHandle(report);
    }
    // Let Windows Error Reporting continue as it would have.
    return EXCEPTION_CONTINUE_SEARCH;
}

#endif

void onTerminate()
{
    const char* what = "std::terminate called without an active exception";
    static char message[sizeof g_reason];
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            copyInto(message, sizeof message, "uncaught exception: ");
            const std::size_t used = std::strlen(message);
            copyInto(message + used, sizeof message - used, x.what());
            what = message;
        } catch (...) {
            what = "uncaught exception of a non-std::exception type";
        }
    }
    copyEscaped(g_reason, sizeof g_reason, what);
    std::abort(); // reported by the SIGABRT handler (or the SEH filter)
}

} // namespace

bool installCrashHandler(const CrashHandlerConfig& config, std::string* error)
{
    auto fail = [&](const char* why) {
        if (error != nullptr) {
            *error = why;
        }
        return false;
    };
#if !defined(GE_CRASH_POSIX) && !defined(_WIN32)
    (void)config;
    return fail("crash handler unsupported on this platform");
#else
#if defined(GE_CRASH_SANITIZED)
    constexpr bool kSanitized = true;
#else
    constexpr bool kSanitized = false;
#endif
    if (kSanitized) {
        // The sanitizer's own fault report is more useful, and it must keep
        // its signal handlers.
        return fail("crash handler disabled in sanitizer builds (the sanitizer reports instead)");
    }
    if (!validName(config.application, sizeof g_application) ||
        !validName(config.version.empty() ? std::string("unknown") : config.version,
                   sizeof g_version)) {
        return fail("application and version must be 1-63 characters of [A-Za-z0-9._-]");
    }
    const std::string directory = config.directory.string();
    if (directory.empty() || directory.size() >= sizeof g_directory) {
        return fail("crash directory path is empty or too long");
    }
    if (g_installed.exchange(true)) {
        return fail("a crash handler is already installed");
    }
    std::error_code ec;
    std::filesystem::create_directories(config.directory, ec);
    if (ec || !std::filesystem::is_directory(config.directory)) {
        g_installed = false;
        return fail("cannot create the crash directory");
    }
    copyInto(g_directory, sizeof g_directory, directory.c_str());
    copyInto(g_application, sizeof g_application, config.application.c_str());
    copyInto(g_version, sizeof g_version,
             config.version.empty() ? "unknown" : config.version.c_str());
    g_reason[0] = '\0';
#if defined(GE_CRASH_POSIX)
    // Warm up the unwinder and the loader walk outside the handler.
    BacktraceState warm{nullptr, 64};
    _Unwind_Backtrace(backtraceFrame, &warm);
    stack_t stack = {};
    stack.ss_sp = g_altStack;
    stack.ss_size = sizeof g_altStack;
    sigaltstack(&stack, &g_previousStack);
    for (std::size_t i = 0; i < sizeof kSignals / sizeof kSignals[0]; ++i) {
        struct sigaction action = {};
        action.sa_sigaction = onSignal;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&action.sa_mask);
        sigaction(kSignals[i], &action, &g_previous[i]);
    }
#else
    const std::wstring wide = config.directory.wstring();
    if (wide.size() >= MAX_PATH) {
        g_installed = false;
        return fail("crash directory path is too long");
    }
    wcsncpy_s(g_wideDirectory, wide.c_str(), _TRUNCATE);
    g_previousFilter = SetUnhandledExceptionFilter(onUnhandledException);
#endif
    g_previousTerminate = std::set_terminate(onTerminate);
    return true;
#endif
}

void uninstallCrashHandler() noexcept
{
    if (!g_installed.exchange(false)) {
        return;
    }
#if defined(GE_CRASH_POSIX)
    for (std::size_t i = 0; i < sizeof kSignals / sizeof kSignals[0]; ++i) {
        sigaction(kSignals[i], &g_previous[i], nullptr);
    }
    sigaltstack(&g_previousStack, nullptr);
#elif defined(_WIN32)
    SetUnhandledExceptionFilter(g_previousFilter);
#endif
    std::set_terminate(g_previousTerminate);
}

bool crashHandlerInstalled() noexcept
{
    return g_installed;
}

void prepareThreadForCrashReports() noexcept
{
#if defined(GE_CRASH_POSIX)
    t_signalStack.install();
#endif
}

std::filesystem::path defaultCrashDirectory()
{
#if defined(_WIN32)
    if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr && local[0] != '\0') {
        return std::filesystem::path(local) / "GameEngine" / "crashes";
    }
#else
    if (const char* state = std::getenv("XDG_STATE_HOME"); state != nullptr && state[0] == '/') {
        return std::filesystem::path(state) / "GameEngine" / "crashes";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] == '/') {
        return std::filesystem::path(home) / ".local" / "state" / "GameEngine" / "crashes";
    }
#endif
    return std::filesystem::temp_directory_path() / "GameEngine-crashes";
}

namespace
{
// Opaque to the optimizer, so the fault is a real memory access.
volatile std::uintptr_t g_faultAddress = 0;

GE_CRASH_NOINLINE void geCrashTestSegfault()
{
    *reinterpret_cast<volatile int*>(g_faultAddress) = 0x6765; // NOLINT(performance-no-int-to-ptr)
}

// Its own frame with a single abort() call site: with the abort in
// crashForTesting itself, Clang merges it with the fall-through abort() and
// the merged call carries DWARF line 0.
GE_CRASH_NOINLINE void geCrashTestAbort()
{
    std::abort();
}

GE_CRASH_NOINLINE void geCrashTestUncaught()
{
    // An exception escaping a thread function always reaches std::terminate,
    // whatever the caller catches. Two lines, so the test covers the
    // report's escaping of line breaks.
    std::thread([] {
        throw std::runtime_error("crash test: uncaught exception\nthat spans two lines");
    }).join();
}

volatile bool g_keepRecursing = true;

// Recurses until the stack runs out. The volatile store after the call keeps
// each frame alive, so the compiler cannot turn the recursion into a loop.
GE_CRASH_NOINLINE int geCrashTestRecurse(int depth)
{
    volatile char frame[512];
    frame[0] = static_cast<char>(depth);
    if (!g_keepRecursing) {
        return frame[0];
    }
    frame[1] = static_cast<char>(geCrashTestRecurse(depth + 1));
    return frame[1];
}

GE_CRASH_NOINLINE void geCrashTestWorkerStackOverflow()
{
    // On a job-system worker, which has no signal stack unless it prepared
    // one: the main thread's is installCrashHandler()'s own.
    JobSystem jobs(1);
    jobs.enqueue([] { (void)geCrashTestRecurse(0); });
    jobs.waitIdle();
}
} // namespace

void crashForTesting(CrashKind kind)
{
    switch (kind) {
    case CrashKind::Segfault:
        geCrashTestSegfault();
        break;
    case CrashKind::Abort:
        geCrashTestAbort();
        break;
    case CrashKind::UncaughtException:
        geCrashTestUncaught();
        break;
    case CrashKind::WorkerStackOverflow:
        geCrashTestWorkerStackOverflow();
        break;
    }
    std::abort();
}

} // namespace ge::diagnostics
