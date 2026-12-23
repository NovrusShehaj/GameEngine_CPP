// engine/src/diagnostics/thread_signal_stack.cpp
// prepareThreadForCrashReports() (see diagnostics/crash_handler.h).
//
// Its own file, with nothing but libc behind it: JobSystem calls it from
// every worker, and the core-only test build (tests/core) compiles the job
// system without the rest of the crash handler.
#include "diagnostics/crash_handler.h"

#include <cstddef>
#include <cstdlib>

#if defined(__linux__)
#include <signal.h>
#endif

namespace ge::diagnostics
{
#if defined(__linux__)
namespace
{

// The same size as the handler's own stack for the installing thread.
constexpr std::size_t kThreadSignalStackBytes = std::size_t{128} * 1024;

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
        // sigaltstack takes raw memory; the destructor frees it.
        // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
        void* memory = std::malloc(kThreadSignalStackBytes);
        if (memory == nullptr) {
            return;
        }
        stack_t stack = {};
        stack.ss_sp = memory;
        stack.ss_size = kThreadSignalStackBytes;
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

} // namespace
#endif

void prepareThreadForCrashReports() noexcept
{
#if defined(__linux__)
    t_signalStack.install();
#endif
}

} // namespace ge::diagnostics
