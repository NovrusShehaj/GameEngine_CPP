// engine/src/core/log.cpp (PR-18)
#include "core/log.h"

#include <cstdlib>
#include <iostream>

namespace ge {

namespace {
LogLevel s_level = LogLevel::Off;
}

const char* logLevelName(LogLevel level) {
    switch (level) {
    case LogLevel::Trace: return "TRACE";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info:  return "INFO";
    case LogLevel::Warn:  return "WARN";
    case LogLevel::Error: return "ERROR";
    default:              return "OFF";
    }
}

void Logger::init(LogLevel level) {
    s_level = level;
    log(LogLevel::Info, "Logger initialized");
}

void Logger::setLevel(LogLevel level) { s_level = level; }

LogLevel Logger::level() { return s_level; }

void Logger::log(LogLevel level, const std::string& message) {
    if (level < s_level || level == LogLevel::Off) {
        return;
    }
    std::cout << '[' << logLevelName(level) << "] " << message << '\n';
}

} // namespace ge
