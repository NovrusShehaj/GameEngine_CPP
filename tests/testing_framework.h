// tests/testing_framework.h
// Minimal header-only test framework (PR-16). The plan allows "Catch2 or
// doctest"; this project uses a tiny local equivalent so the suite has zero
// external dependencies and builds with a bare compiler (validated with g++
// without cmake/network in the development environment). Swapping in Catch2
// later only requires replacing this header and the TEST_CASE/CHECK macros.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

namespace testfw
{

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

inline int runAll()
{
    std::printf("[testing] running %zu test cases\n", records().size());
    int failingCases = 0;
    for (const auto& record : records()) {
        currentFailed() = false;
        record.fn();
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
        if (!(condition)) {                                                                        \
            ::testfw::currentFailed() = true;                                                      \
            std::printf("  CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__);           \
        }                                                                                          \
    } while (false)

#define REQUIRE(condition) CHECK(condition)
