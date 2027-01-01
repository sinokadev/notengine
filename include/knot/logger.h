#pragma once

#include <chrono>
#include <expected>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <knot/error.h>

namespace knot {

/** @brief Severity levels for Not Engine logger messages. */
enum class LogLevel {
    Trace,
    Debug,
    Info,
    Warn,
    Error,
    Fatal,
    Off,
};

/** @brief A single recorded log entry. */
struct Log {
    LogLevel level = LogLevel::Info;
    std::chrono::system_clock::time_point timestamp = std::chrono::system_clock::now();
    std::string message;
    std::optional<Error> error;
};

/** @brief Converts a @ref LogLevel value to its uppercase text label. */
[[nodiscard]] std::string_view logLevelToString(LogLevel level) noexcept;

/** @brief Converts an @ref ErrorCode value to its text name. */
[[nodiscard]] std::string_view errorCodeToString(ErrorCode code) noexcept;

/** @brief Formats a @ref Log entry as a single-line human-readable string.
 *  @details Produces `[{level}] {message}`, `[{level}] {error.code}: {error.message}`,
 *           or `[{level}] {message}: {error.code}: {error.message}` depending on populated fields. */
[[nodiscard]] std::string formatLog(const Log& log);

/** @brief Lightweight singleton logger for recording, filtering, printing, and saving logs. */
class Logger {
public:
    /** @brief Returns the global Logger instance. */
    static Logger& get();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    Logger(Logger&&) = delete;
    Logger& operator=(Logger&&) = delete;

    /** @brief Sets the minimum severity level to record and print.
     *  @param level Minimum level; use @ref LogLevel::Off to disable all logging. */
    void set(LogLevel level);

    /** @brief Returns the current minimum severity level. */
    [[nodiscard]] LogLevel getLevel() const;

    /** @brief Writes all recorded logs to a file.
     *  @param path Destination file path.
     *  @return Success, @ref ErrorCode::InvalidArgument when @p path is empty,
     *          or @ref ErrorCode::IoFailed when the file cannot be opened or written. */
    [[nodiscard]] VoidResult save(const std::filesystem::path& path) const;

    /** @brief Returns a copy of all recorded log entries in chronological order. */
    [[nodiscard]] std::vector<Log> getLogs() const;

    /** @brief Removes all recorded log entries from memory. */
    void clear();

    /** @brief Records and prints a message at @p level. */
    void log(LogLevel level, std::string_view message);
    /** @brief Records and prints an error at @p level. */
    void log(LogLevel level, const Error& err);
    /** @brief Records and prints a message with an associated error at @p level. */
    void log(LogLevel level, std::string_view message, const Error& err);

    /** @brief Records and prints the error of a failed `std::expected<T, Error>` at @p level. */
    template <typename T> void log(LogLevel level, const std::expected<T, Error>& result) {
        if (!result) {
            log(level, result.error());
        }
    }

    /** @brief Records and prints a message and error when @p result holds an error. */
    template <typename T> void log(LogLevel level, std::string_view message, const std::expected<T, Error>& result) {
        if (!result) {
            log(level, message, result.error());
        }
    }

    /** @brief Logs a message at @ref LogLevel::Trace. */
    void trace(std::string_view message) {
        log(LogLevel::Trace, message);
    }
    /** @brief Logs an error at @ref LogLevel::Trace. */
    void trace(const Error& err) {
        log(LogLevel::Trace, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Trace. */
    void trace(std::string_view message, const Error& err) {
        log(LogLevel::Trace, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Trace. */
    template <typename T> void trace(const std::expected<T, Error>& result) {
        log(LogLevel::Trace, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Trace. */
    template <typename T> void trace(std::string_view message, const std::expected<T, Error>& result) {
        log(LogLevel::Trace, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Debug. */
    void debug(std::string_view message) {
        log(LogLevel::Debug, message);
    }
    /** @brief Logs an error at @ref LogLevel::Debug. */
    void debug(const Error& err) {
        log(LogLevel::Debug, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Debug. */
    void debug(std::string_view message, const Error& err) {
        log(LogLevel::Debug, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Debug. */
    template <typename T> void debug(const std::expected<T, Error>& result) {
        log(LogLevel::Debug, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Debug. */
    template <typename T> void debug(std::string_view message, const std::expected<T, Error>& result) {
        log(LogLevel::Debug, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Info. */
    void info(std::string_view message) {
        log(LogLevel::Info, message);
    }
    /** @brief Logs an error at @ref LogLevel::Info. */
    void info(const Error& err) {
        log(LogLevel::Info, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Info. */
    void info(std::string_view message, const Error& err) {
        log(LogLevel::Info, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Info. */
    template <typename T> void info(const std::expected<T, Error>& result) {
        log(LogLevel::Info, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Info. */
    template <typename T> void info(std::string_view message, const std::expected<T, Error>& result) {
        log(LogLevel::Info, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Warn. */
    void warn(std::string_view message) {
        log(LogLevel::Warn, message);
    }
    /** @brief Logs an error at @ref LogLevel::Warn. */
    void warn(const Error& err) {
        log(LogLevel::Warn, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Warn. */
    void warn(std::string_view message, const Error& err) {
        log(LogLevel::Warn, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Warn. */
    template <typename T> void warn(const std::expected<T, Error>& result) {
        log(LogLevel::Warn, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Warn. */
    template <typename T> void warn(std::string_view message, const std::expected<T, Error>& result) {
        log(LogLevel::Warn, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Error. */
    void error(std::string_view message) {
        log(LogLevel::Error, message);
    }
    /** @brief Logs an error at @ref LogLevel::Error. */
    void error(const Error& err) {
        log(LogLevel::Error, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Error. */
    void error(std::string_view message, const Error& err) {
        log(LogLevel::Error, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Error. */
    template <typename T> void error(const std::expected<T, Error>& result) {
        log(LogLevel::Error, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Error. */
    template <typename T> void error(std::string_view message, const std::expected<T, Error>& result) {
        log(LogLevel::Error, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Fatal. */
    void fatal(std::string_view message) {
        log(LogLevel::Fatal, message);
    }
    /** @brief Logs an error at @ref LogLevel::Fatal. */
    void fatal(const Error& err) {
        log(LogLevel::Fatal, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Fatal. */
    void fatal(std::string_view message, const Error& err) {
        log(LogLevel::Fatal, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Fatal. */
    template <typename T> void fatal(const std::expected<T, Error>& result) {
        log(LogLevel::Fatal, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Fatal. */
    template <typename T> void fatal(std::string_view message, const std::expected<T, Error>& result) {
        log(LogLevel::Fatal, message, result);
    }

private:
    Logger() = default;

    void record(LogLevel level, std::string_view message, std::optional<Error> err);

    mutable std::mutex mutex_;
    LogLevel minLevel_ = LogLevel::Info;
    std::vector<Log> logs_;
};

} // namespace knot
