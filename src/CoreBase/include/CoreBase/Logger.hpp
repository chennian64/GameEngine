#pragma once

#include <atomic>
#include <cstdint>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

enum class LogLevel : uint8_t {
    Debug = 0,
    Info,
    Warn,
    Error
};

struct LogEntry {
    LogLevel level = LogLevel::Info;
    std::string category;
    std::string message;
};

class Logger {
public:
    static Logger& Instance();

    void log(LogLevel level, std::string_view category, std::string message);

    template <typename... Args>
    void info(std::string_view cat, std::format_string<Args...> fmt, Args&&... args) {
        log(LogLevel::Info, cat, std::format(fmt, std::forward<Args>(args)...));
    }
    template <typename... Args>
    void warn(std::string_view cat, std::format_string<Args...> fmt, Args&&... args) {
        log(LogLevel::Warn, cat, std::format(fmt, std::forward<Args>(args)...));
    }
    template <typename... Args>
    void error(std::string_view cat, std::format_string<Args...> fmt, Args&&... args) {
        log(LogLevel::Error, cat, std::format(fmt, std::forward<Args>(args)...));
    }

    std::vector<LogEntry> snapshot() const;
    uint64_t revision() const noexcept { return revision_.load(std::memory_order_acquire); }
    void clear();
    void setEchoToStdout(bool enabled);

private:
    mutable std::mutex mtx_;
    std::vector<LogEntry> entries_;
    std::atomic<bool> echoToStdout_{false};
    std::atomic<uint64_t> revision_{0};
};

} // namespace wce
