#include <knot/logger.h>

#include <fstream>
#include <iostream>
#include <system_error>

namespace knot {

std::string_view logLevelToString(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    case LogLevel::Fatal:
        return "FATAL";
    case LogLevel::Off:
        return "OFF";
    }
    return "UNKNOWN";
}

std::string_view logSourceTypeToString(LogSourceType type) noexcept {
    switch (type) {
    case LogSourceType::Game:
        return "Game";
    case LogSourceType::Engine:
        return "Engine";
    case LogSourceType::Renderer:
        return "Renderer";
    case LogSourceType::Window:
        return "Window";
    case LogSourceType::Audio:
        return "Audio";
    case LogSourceType::Scene:
        return "Scene";
    case LogSourceType::Input:
        return "Input";
    case LogSourceType::Shader:
        return "Shader";
    case LogSourceType::Asset:
        return "Asset";
    case LogSourceType::Physics:
        return "Physics";
    case LogSourceType::UI:
        return "UI";
    case LogSourceType::Other:
        return "Other";
    }
    return "Other";
}

std::string_view errorCodeToString(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::InvalidArgument:
        return "InvalidArgument";
    case ErrorCode::NotInitialized:
        return "NotInitialized";
    case ErrorCode::NotFound:
        return "NotFound";
    case ErrorCode::AlreadyExists:
        return "AlreadyExists";
    case ErrorCode::ResourceLoadFailed:
        return "ResourceLoadFailed";
    case ErrorCode::ParseFailed:
        return "ParseFailed";
    case ErrorCode::ShaderCompileFailed:
        return "ShaderCompileFailed";
    case ErrorCode::OpenGLError:
        return "OpenGLError";
    case ErrorCode::OpenALError:
        return "OpenALError";
    case ErrorCode::IoFailed:
        return "IoFailed";
    case ErrorCode::InternalError:
        return "InternalError";
    }
    return "UnknownError";
}

std::string formatLog(const Log& log) {
    std::string result;
    result.reserve(80 + log.source.detail.size() + log.message.size() + (log.error ? log.error->message.size() + 32 : 0));

    result.push_back('[');
    result.append(logLevelToString(log.level));
    result.append("] [");
    result.append(logSourceTypeToString(log.source.type));
    if (!log.source.detail.empty()) {
        result.push_back('/');
        result.append(log.source.detail);
    }
    result.append("] ");

    if (!log.message.empty()) {
        result.append(log.message);
    }

    if (log.error) {
        if (!log.message.empty()) {
            result.append(": ");
        }
        result.append(errorCodeToString(log.error->code));
        result.append(": ");
        result.append(log.error->message);
    }

    return result;
}

Logger& Logger::get() {
    static Logger instance;
    return instance;
}

void Logger::set(LogLevel level) {
    std::lock_guard<std::mutex> lock(mutex_);
    minLevel_ = level;
}

LogLevel Logger::getLevel() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return minLevel_;
}

VoidResult Logger::save(const std::filesystem::path& path) const {
    if (path.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Log output path must not be empty"));
    }

    if (path.has_parent_path() && !path.parent_path().empty()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return std::unexpected(
                make_error(ErrorCode::IoFailed, "Failed to create log directory '" + path.parent_path().string() + "': " + ec.message()));
        }
    }

    std::ofstream file(path, std::ios::out | std::ios::trunc);
    if (!file.is_open()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to open log file '" + path.string() + "'"));
    }

    std::vector<Log> snapshot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot = logs_;
    }

    for (const Log& entry : snapshot) {
        file << formatLog(entry) << '\n';
    }

    if (!file.good()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to write log file '" + path.string() + "'"));
    }

    return {};
}

std::vector<Log> Logger::getLogs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return logs_;
}

void Logger::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    logs_.clear();
}

void Logger::log(LogLevel level, std::string_view message) {
    record(level, LogSource{}, message, std::nullopt);
}

void Logger::log(LogLevel level, const Error& err) {
    record(level, LogSource{}, {}, err);
}

void Logger::log(LogLevel level, std::string_view message, const Error& err) {
    record(level, LogSource{}, message, err);
}

void Logger::log(LogLevel level, const LogSource& source, std::string_view message) {
    record(level, source, message, std::nullopt);
}

void Logger::log(LogLevel level, const LogSource& source, const Error& err) {
    record(level, source, {}, err);
}

void Logger::log(LogLevel level, const LogSource& source, std::string_view message, const Error& err) {
    record(level, source, message, err);
}

void Logger::record(LogLevel level, const LogSource& source, std::string_view message, std::optional<Error> err) {
    if (level == LogLevel::Off) {
        return;
    }

    std::string formatted;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (minLevel_ == LogLevel::Off || static_cast<int>(level) < static_cast<int>(minLevel_)) {
            return;
        }

        Log entry;
        entry.level = level;
        entry.timestamp = std::chrono::system_clock::now();
        entry.message = std::string(message);
        entry.error = std::move(err);
        entry.source = source;

        formatted = formatLog(entry);
        logs_.push_back(std::move(entry));

        if (static_cast<int>(level) >= static_cast<int>(LogLevel::Warn)) {
            std::cerr << formatted << '\n';
        } else {
            std::cout << formatted << '\n';
        }
    }
}

} // namespace knot
