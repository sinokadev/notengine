#pragma once

#include <chrono>
#include <expected>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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

/** @brief High-level origin category for a log entry. */
enum class LogSourceType {
    Game,
    Engine,
    Renderer,
    Window,
    Audio,
    Scene,
    Input,
    Shader,
    Asset,
    Physics,
    UI,
    Other,
};

/** @brief Structured origin metadata for a log entry.
 *  @details Combines a fixed @ref LogSourceType category with an optional free-form @ref detail
 *           string (for example, `Audio` + `"OpenAL"` or `Window` + `"GLFW"`). */
struct LogSource {
    LogSourceType type = LogSourceType::Game;
    std::string detail;
};

/** @brief A single recorded log entry. */
struct Log {
    LogLevel level = LogLevel::Info;
    std::chrono::system_clock::time_point timestamp = std::chrono::system_clock::now();
    std::string message;
    std::optional<Error> error;
    LogSource source;
};

/** @brief Converts a @ref LogLevel value to its uppercase text label. */
[[nodiscard]] std::string_view logLevelToString(LogLevel level) noexcept;

/** @brief Converts a @ref LogSourceType value to its display label. */
[[nodiscard]] std::string_view logSourceTypeToString(LogSourceType type) noexcept;

/** @brief Converts an @ref ErrorCode value to its text name. */
[[nodiscard]] std::string_view errorCodeToString(ErrorCode code) noexcept;

/** @brief Formats a @ref Log entry as a single-line human-readable string.
 *  @details Produces `[{level}] [{source}] {message}`, `[{level}] [{source}] {error.code}: {error.message}`,
 *           or `[{level}] [{source}] {message}: {error.code}: {error.message}` depending on populated fields.
 *           When `log.source.detail` is non-empty, `{source}` is formatted as `{type}/{detail}`. */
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

    /** @brief Records and prints a message at @p level with an explicit @p source. */
    void log(LogLevel level, const LogSource& source, std::string_view message);
    /** @brief Records and prints an error at @p level with an explicit @p source. */
    void log(LogLevel level, const LogSource& source, const Error& err);
    /** @brief Records and prints a message with an associated error at @p level and @p source. */
    void log(LogLevel level, const LogSource& source, std::string_view message, const Error& err);

    /** @brief Records and prints the error of a failed `std::expected<T, Error>` at @p level with an explicit @p source. */
    template <typename T> void log(LogLevel level, const LogSource& source, const std::expected<T, Error>& result) {
        if (!result) {
            log(level, source, result.error());
        }
    }

    /** @brief Records and prints a message and error when @p result holds an error, tagged with @p source. */
    template <typename T> void log(LogLevel level, const LogSource& source, std::string_view message, const std::expected<T, Error>& result) {
        if (!result) {
            log(level, source, message, result.error());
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

    void record(LogLevel level, const LogSource& source, std::string_view message, std::optional<Error> err);

    mutable std::mutex mutex_;
    LogLevel minLevel_ = LogLevel::Info;
    std::vector<Log> logs_;
};

/** @brief Lightweight handle bound to a @ref LogSource for concise logging calls.
 *  @details Supports both direct logging (`log::renderer.warn("...")`) and deriving a refined
 *           detail tag (`log::audio("OpenAL").info("...")`). */
class LogChannel {
public:
    /** @brief Creates a channel for the given @p source. */
    explicit LogChannel(LogSource source) : source_(std::move(source)) {
    }

    /** @brief Creates a channel for @p type with an optional @p detail label. */
    explicit LogChannel(LogSourceType type, std::string_view detail = {}) : source_{type, std::string(detail)} {
    }

    /** @brief Returns the @ref LogSource bound to this channel. */
    [[nodiscard]] const LogSource& source() const noexcept {
        return source_;
    }

    /** @brief Returns a new channel with the same @ref LogSourceType and the given @p detail label. */
    [[nodiscard]] LogChannel operator()(std::string_view detail) const {
        return LogChannel{source_.type, detail};
    }

    /** @brief Logs a message at @ref LogLevel::Trace. */
    void trace(std::string_view message) const {
        Logger::get().log(LogLevel::Trace, source_, message);
    }
    /** @brief Logs an error at @ref LogLevel::Trace. */
    void trace(const Error& err) const {
        Logger::get().log(LogLevel::Trace, source_, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Trace. */
    void trace(std::string_view message, const Error& err) const {
        Logger::get().log(LogLevel::Trace, source_, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Trace. */
    template <typename T> void trace(const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Trace, source_, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Trace. */
    template <typename T> void trace(std::string_view message, const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Trace, source_, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Debug. */
    void debug(std::string_view message) const {
        Logger::get().log(LogLevel::Debug, source_, message);
    }
    /** @brief Logs an error at @ref LogLevel::Debug. */
    void debug(const Error& err) const {
        Logger::get().log(LogLevel::Debug, source_, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Debug. */
    void debug(std::string_view message, const Error& err) const {
        Logger::get().log(LogLevel::Debug, source_, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Debug. */
    template <typename T> void debug(const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Debug, source_, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Debug. */
    template <typename T> void debug(std::string_view message, const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Debug, source_, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Info. */
    void info(std::string_view message) const {
        Logger::get().log(LogLevel::Info, source_, message);
    }
    /** @brief Logs an error at @ref LogLevel::Info. */
    void info(const Error& err) const {
        Logger::get().log(LogLevel::Info, source_, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Info. */
    void info(std::string_view message, const Error& err) const {
        Logger::get().log(LogLevel::Info, source_, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Info. */
    template <typename T> void info(const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Info, source_, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Info. */
    template <typename T> void info(std::string_view message, const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Info, source_, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Warn. */
    void warn(std::string_view message) const {
        Logger::get().log(LogLevel::Warn, source_, message);
    }
    /** @brief Logs an error at @ref LogLevel::Warn. */
    void warn(const Error& err) const {
        Logger::get().log(LogLevel::Warn, source_, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Warn. */
    void warn(std::string_view message, const Error& err) const {
        Logger::get().log(LogLevel::Warn, source_, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Warn. */
    template <typename T> void warn(const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Warn, source_, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Warn. */
    template <typename T> void warn(std::string_view message, const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Warn, source_, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Error. */
    void error(std::string_view message) const {
        Logger::get().log(LogLevel::Error, source_, message);
    }
    /** @brief Logs an error at @ref LogLevel::Error. */
    void error(const Error& err) const {
        Logger::get().log(LogLevel::Error, source_, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Error. */
    void error(std::string_view message, const Error& err) const {
        Logger::get().log(LogLevel::Error, source_, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Error. */
    template <typename T> void error(const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Error, source_, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Error. */
    template <typename T> void error(std::string_view message, const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Error, source_, message, result);
    }

    /** @brief Logs a message at @ref LogLevel::Fatal. */
    void fatal(std::string_view message) const {
        Logger::get().log(LogLevel::Fatal, source_, message);
    }
    /** @brief Logs an error at @ref LogLevel::Fatal. */
    void fatal(const Error& err) const {
        Logger::get().log(LogLevel::Fatal, source_, err);
    }
    /** @brief Logs a message and error at @ref LogLevel::Fatal. */
    void fatal(std::string_view message, const Error& err) const {
        Logger::get().log(LogLevel::Fatal, source_, message, err);
    }
    /** @brief Logs a failed result at @ref LogLevel::Fatal. */
    template <typename T> void fatal(const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Fatal, source_, result);
    }
    /** @brief Logs a message and failed result at @ref LogLevel::Fatal. */
    template <typename T> void fatal(std::string_view message, const std::expected<T, Error>& result) const {
        Logger::get().log(LogLevel::Fatal, source_, message, result);
    }

private:
    LogSource source_;
};

/** @brief Concise logging shortcuts and predefined @ref LogChannel instances. */
namespace log {

/** @brief Predefined channel for game/application logs. */
inline const LogChannel game{LogSourceType::Game};
/** @brief Predefined channel for core engine logs. */
inline const LogChannel engine{LogSourceType::Engine};
/** @brief Predefined channel for renderer logs. */
inline const LogChannel renderer{LogSourceType::Renderer};
/** @brief Predefined channel for windowing logs (e.g. `log::window("GLFW")`). */
inline const LogChannel window{LogSourceType::Window};
/** @brief Predefined channel for audio logs (e.g. `log::audio("OpenAL")`). */
inline const LogChannel audio{LogSourceType::Audio};
/** @brief Predefined channel for scene logs. */
inline const LogChannel scene{LogSourceType::Scene};
/** @brief Predefined channel for input logs. */
inline const LogChannel input{LogSourceType::Input};
/** @brief Predefined channel for shader logs. */
inline const LogChannel shader{LogSourceType::Shader};
/** @brief Predefined channel for asset loading logs. */
inline const LogChannel asset{LogSourceType::Asset};
/** @brief Predefined channel for physics logs. */
inline const LogChannel physics{LogSourceType::Physics};
/** @brief Predefined channel for UI logs. */
inline const LogChannel ui{LogSourceType::UI};
/** @brief Predefined channel for miscellaneous logs. */
inline const LogChannel other{LogSourceType::Other};

/** @brief Returns a @ref LogChannel for an explicit @ref LogSource. */
[[nodiscard]] inline LogChannel source(LogSource src) {
    return LogChannel(std::move(src));
}

/** @brief Returns a @ref LogChannel for @p type with an optional @p detail label. */
[[nodiscard]] inline LogChannel source(LogSourceType type, std::string_view detail = {}) {
    return LogChannel(type, detail);
}

/** @brief Returns a @ref LogChannel for @ref LogSourceType::Other with the given @p detail label. */
[[nodiscard]] inline LogChannel source(std::string_view detail) {
    return LogChannel(LogSourceType::Other, detail);
}

/** @brief Logs a message at @ref LogLevel::Trace with the default `Game` source. */
inline void trace(std::string_view message) {
    Logger::get().trace(message);
}
/** @brief Logs an error at @ref LogLevel::Trace with the default `Game` source. */
inline void trace(const Error& err) {
    Logger::get().trace(err);
}
/** @brief Logs a message and error at @ref LogLevel::Trace with the default `Game` source. */
inline void trace(std::string_view message, const Error& err) {
    Logger::get().trace(message, err);
}
/** @brief Logs a failed result at @ref LogLevel::Trace with the default `Game` source. */
template <typename T> void trace(const std::expected<T, Error>& result) {
    Logger::get().trace(result);
}
/** @brief Logs a message and failed result at @ref LogLevel::Trace with the default `Game` source. */
template <typename T> void trace(std::string_view message, const std::expected<T, Error>& result) {
    Logger::get().trace(message, result);
}

/** @brief Logs a message at @ref LogLevel::Debug with the default `Game` source. */
inline void debug(std::string_view message) {
    Logger::get().debug(message);
}
/** @brief Logs an error at @ref LogLevel::Debug with the default `Game` source. */
inline void debug(const Error& err) {
    Logger::get().debug(err);
}
/** @brief Logs a message and error at @ref LogLevel::Debug with the default `Game` source. */
inline void debug(std::string_view message, const Error& err) {
    Logger::get().debug(message, err);
}
/** @brief Logs a failed result at @ref LogLevel::Debug with the default `Game` source. */
template <typename T> void debug(const std::expected<T, Error>& result) {
    Logger::get().debug(result);
}
/** @brief Logs a message and failed result at @ref LogLevel::Debug with the default `Game` source. */
template <typename T> void debug(std::string_view message, const std::expected<T, Error>& result) {
    Logger::get().debug(message, result);
}

/** @brief Logs a message at @ref LogLevel::Info with the default `Game` source. */
inline void info(std::string_view message) {
    Logger::get().info(message);
}
/** @brief Logs an error at @ref LogLevel::Info with the default `Game` source. */
inline void info(const Error& err) {
    Logger::get().info(err);
}
/** @brief Logs a message and error at @ref LogLevel::Info with the default `Game` source. */
inline void info(std::string_view message, const Error& err) {
    Logger::get().info(message, err);
}
/** @brief Logs a failed result at @ref LogLevel::Info with the default `Game` source. */
template <typename T> void info(const std::expected<T, Error>& result) {
    Logger::get().info(result);
}
/** @brief Logs a message and failed result at @ref LogLevel::Info with the default `Game` source. */
template <typename T> void info(std::string_view message, const std::expected<T, Error>& result) {
    Logger::get().info(message, result);
}

/** @brief Logs a message at @ref LogLevel::Warn with the default `Game` source. */
inline void warn(std::string_view message) {
    Logger::get().warn(message);
}
/** @brief Logs an error at @ref LogLevel::Warn with the default `Game` source. */
inline void warn(const Error& err) {
    Logger::get().warn(err);
}
/** @brief Logs a message and error at @ref LogLevel::Warn with the default `Game` source. */
inline void warn(std::string_view message, const Error& err) {
    Logger::get().warn(message, err);
}
/** @brief Logs a failed result at @ref LogLevel::Warn with the default `Game` source. */
template <typename T> void warn(const std::expected<T, Error>& result) {
    Logger::get().warn(result);
}
/** @brief Logs a message and failed result at @ref LogLevel::Warn with the default `Game` source. */
template <typename T> void warn(std::string_view message, const std::expected<T, Error>& result) {
    Logger::get().warn(message, result);
}

/** @brief Logs a message at @ref LogLevel::Error with the default `Game` source. */
inline void error(std::string_view message) {
    Logger::get().error(message);
}
/** @brief Logs an error at @ref LogLevel::Error with the default `Game` source. */
inline void error(const Error& err) {
    Logger::get().error(err);
}
/** @brief Logs a message and error at @ref LogLevel::Error with the default `Game` source. */
inline void error(std::string_view message, const Error& err) {
    Logger::get().error(message, err);
}
/** @brief Logs a failed result at @ref LogLevel::Error with the default `Game` source. */
template <typename T> void error(const std::expected<T, Error>& result) {
    Logger::get().error(result);
}
/** @brief Logs a message and failed result at @ref LogLevel::Error with the default `Game` source. */
template <typename T> void error(std::string_view message, const std::expected<T, Error>& result) {
    Logger::get().error(message, result);
}

/** @brief Logs a message at @ref LogLevel::Fatal with the default `Game` source. */
inline void fatal(std::string_view message) {
    Logger::get().fatal(message);
}
/** @brief Logs an error at @ref LogLevel::Fatal with the default `Game` source. */
inline void fatal(const Error& err) {
    Logger::get().fatal(err);
}
/** @brief Logs a message and error at @ref LogLevel::Fatal with the default `Game` source. */
inline void fatal(std::string_view message, const Error& err) {
    Logger::get().fatal(message, err);
}
/** @brief Logs a failed result at @ref LogLevel::Fatal with the default `Game` source. */
template <typename T> void fatal(const std::expected<T, Error>& result) {
    Logger::get().fatal(result);
}
/** @brief Logs a message and failed result at @ref LogLevel::Fatal with the default `Game` source. */
template <typename T> void fatal(std::string_view message, const std::expected<T, Error>& result) {
    Logger::get().fatal(message, result);
}

} // namespace log

} // namespace knot
