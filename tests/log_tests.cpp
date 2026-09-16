// tests/log_tests.cpp (PR-18)
#include "testing_framework.h"
#include "core/log.h"

using namespace ge;

TEST_CASE("logger levels filter output deterministically") {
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

TEST_CASE("log level names are stable") {
    Logger::init(LogLevel::Info);
    CHECK(std::string(logLevelName(LogLevel::Error)) == "ERROR");
    CHECK(std::string(logLevelName(LogLevel::Warn)) == "WARN");
    CHECK(std::string(logLevelName(LogLevel::Info)) == "INFO");
}
