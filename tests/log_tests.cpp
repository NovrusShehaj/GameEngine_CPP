// tests/log_tests.cpp (PR-18)
#include "core/log.h"
#include "testing_framework.h"

#include <thread>
#include <vector>

using namespace ge;

TEST_CASE("logger levels filter output deterministically")
{
    Logger::init(LogLevel::Warn);
    CHECK(Logger::level() == LogLevel::Warn);
    Logger::setLevel(LogLevel::Error);
    CHECK(Logger::level() == LogLevel::Error);
    // These must not crash; filtering is by minimum level.
    GE_LOG_TRACE("filtered out");
    GE_LOG_ERROR("reported");
    Logger::setLevel(LogLevel::Off);
    CHECK(Logger::level() == LogLevel::Off);
    Logger::init(LogLevel::Info);
}

TEST_CASE("log level names are stable")
{
    Logger::init(LogLevel::Info);
    CHECK(std::string(logLevelName(LogLevel::Error)) == "ERROR");
    CHECK(std::string(logLevelName(LogLevel::Warn)) == "WARN");
    CHECK(std::string(logLevelName(LogLevel::Info)) == "INFO");
}

TEST_CASE("logger counters and level updates are safe from concurrent workers")
{
    Logger::resetCounters();
    std::vector<std::thread> threads;
    threads.reserve(4);
    for (int worker = 0; worker < 4; ++worker) {
        threads.emplace_back([] {
            for (int i = 0; i < 100; ++i) {
                Logger::setLevel(LogLevel::Info);
                Logger::init(LogLevel::Info);
                Logger::log(LogLevel::Warn, "concurrent warning");
                Logger::log(LogLevel::Error, "concurrent error");
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    CHECK(Logger::warningCount() == 400);
    CHECK(Logger::errorCount() == 400);
}
