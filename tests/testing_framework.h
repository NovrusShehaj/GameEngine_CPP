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

// Failure paths of CHECK and REQUIRE. REQUIRE's never returns, so analysers
// that follow control flow (clang-tidy's optional and null checks) know its
// condition holds on the next line.
inline void checkFailed(const char* expression, const char* file, int line)
{
    currentFailed() = true;
    std::printf("  CHECK failed: %s (%s:%d)\n", expression, file, line);
}

[[noreturn]] inline void requireFailed(const char* expression, const char* file, int line)
{
    currentFailed() = true;
    std::printf("  REQUIRE failed: %s (%s:%d)\n", expression, file, line);
    throw RequirementFailed{expression, file, line};
}

} // namespace testfw

#define TESTFW_CONCAT_INNER(a, b) a##b
#define TESTFW_CONCAT(a, b) TESTFW_CONCAT_INNER(a, b)

#define TEST_CASE(name)                                                                            \
    static void TESTFW_CONCAT(test_case_, __LINE__)();                                             \
    static const ::testfw::Registrar TESTFW_CONCAT(test_case_reg_, __LINE__){                      \
        name, &TESTFW_CONCAT(test_case_, __LINE__)};                                               \
    static void TESTFW_CONCAT(test_case_, __LINE__)()

// The condition is the first operand of ?: rather than of an if: MSVC flags an
// if whose condition is a constant expression (C4127, an error under /W4
// /WX), and a check is still a check when it is decidable at compile time.
#define CHECK(condition)                                                                           \
    ((condition) ? static_cast<void>(0) : ::testfw::checkFailed(#condition, __FILE__, __LINE__))

// REQUIRE stops the test case on failure. It must not be an alias for CHECK: a
// failed precondition means the rest of the body is operating on invalid state,
// and continuing turns a clean assertion failure into a null dereference or use
// of a moved-from value deep inside the test.
#define REQUIRE(condition)                                                                         \
    ((condition) ? static_cast<void>(0) : ::testfw::requireFailed(#condition, __FILE__, __LINE__))
