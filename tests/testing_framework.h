// tests/testing_framework.h
// Minimal header-only test framework (PR-16). The plan allows "Catch2 or
// doctest"; this project uses a tiny local equivalent so the suite has zero
// external dependencies and builds with a bare compiler (validated with g++
// without cmake/network in the development environment). Swapping in Catch2
// later only requires replacing this header and the TEST_CASE/CHECK macros.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

namespace testfw
{

// Thrown by REQUIRE. Aborts the current test case wherever it is used, including
// inside helpers that return a value, and is caught per case by runAll().
struct RequirementFailed {
    const char* expression;
    const char* file;
    int line;
};

struct TestCaseRecord {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCaseRecord>& records()
{
    static std::vector<TestCaseRecord> s_records;
    return s_records;
}

inline int& failureCount()
{
    static int s_failures = 0;
    return s_failures;
}

inline bool& currentFailed()
{
    static bool s_failed = false;
    return s_failed;
}

struct Registrar {
    Registrar(const char* name, void (*fn)())
    {
        records().push_back({name, fn});
    }
};

// GE_TEST_FILTER=<substring> runs only the cases whose name contains it (local
// iteration; CI never sets it, so every case always runs there).
inline int runAll()
{
    // _dupenv_s on MSVC, which deprecates getenv (C4996, an error under /WX).
    std::string filterValue;
#if defined(_MSC_VER)
    char* rawFilter = nullptr;
    std::size_t rawLength = 0;
    if (_dupenv_s(&rawFilter, &rawLength, "GE_TEST_FILTER") == 0 && rawFilter != nullptr) {
        filterValue = rawFilter;
        std::free(rawFilter);
    }
#else
    if (const char* rawFilter = std::getenv("GE_TEST_FILTER"); rawFilter != nullptr) {
        filterValue = rawFilter;
    }
#endif
    const char* filter = filterValue.empty() ? nullptr : filterValue.c_str();
    std::printf("[testing] running %zu test cases%s%s\n", records().size(),
                filter != nullptr ? " filtered by " : "", filter != nullptr ? filter : "");
    int failingCases = 0;
    for (const auto& record : records()) {
        if (filter != nullptr && std::strstr(record.name, filter) == nullptr) {
            continue;
        }
        currentFailed() = false;
        try {
            record.fn();
        } catch (const RequirementFailed& failure) {
            // A failed REQUIRE aborts the case; it is already reported as failed.
            (void)failure;
        } catch (const std::exception& unexpected) {
            currentFailed() = true;
            std::printf("  uncaught exception: %s (%s)\n", unexpected.what(), record.name);
        } catch (...) {
            currentFailed() = true;
            std::printf("  uncaught non-standard exception (%s)\n", record.name);
        }
        if (currentFailed()) {
            ++failingCases;
            std::printf("[FAIL] %s\n", record.name);
        } else {
            std::printf("[ ok ] %s\n", record.name);
        }
    }
    std::printf("[testing] %d failing test case(s)\n", failingCases);
    return failingCases == 0 ? 0 : 1;
}

// A check's condition passes through this call, so the `if` in CHECK and
// REQUIRE never tests a constant expression. Otherwise MSVC flags any check
// that is decidable at compile time (C4127, an error under /W4 /WX).
inline bool holds(bool condition) noexcept
{
    return condition;
}

} // namespace testfw

#define TESTFW_CONCAT_INNER(a, b) a##b
#define TESTFW_CONCAT(a, b) TESTFW_CONCAT_INNER(a, b)

#define TEST_CASE(name)                                                                            \
    static void TESTFW_CONCAT(test_case_, __LINE__)();                                             \
    static const ::testfw::Registrar TESTFW_CONCAT(test_case_reg_, __LINE__){                      \
        name, &TESTFW_CONCAT(test_case_, __LINE__)};                                               \
    static void TESTFW_CONCAT(test_case_, __LINE__)()

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!::testfw::holds(static_cast<bool>(condition))) {                                      \
            ::testfw::currentFailed() = true;                                                      \
            std::printf("  CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__);           \
        }                                                                                          \
    } while (false)

// REQUIRE stops the test case on failure. It must not be an alias for CHECK: a
// failed precondition means the rest of the body is operating on invalid state,
// and continuing turns a clean assertion failure into a null dereference or use
// of a moved-from value deep inside the test.
#define REQUIRE(condition)                                                                         \
    do {                                                                                           \
        if (!::testfw::holds(static_cast<bool>(condition))) {                                      \
            ::testfw::currentFailed() = true;                                                      \
            std::printf("  REQUIRE failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__);         \
            throw ::testfw::RequirementFailed{#condition, __FILE__, __LINE__};                     \
        }                                                                                          \
    } while (false)
