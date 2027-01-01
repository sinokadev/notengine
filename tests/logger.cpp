#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

#include <knot/error.h>
#include <knot/logger.h>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string readAll(const std::filesystem::path& path) {
    std::ifstream file(path);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}
} // namespace

int main() {
    using namespace knot;

    try {
        auto& logger = Logger::get();
        logger.clear();
        logger.set(LogLevel::Trace);

        require(logger.getLevel() == LogLevel::Trace, "getLevel should return Trace after set(Trace)");
        require(logger.getLogs().empty(), "getLogs should be empty after clear()");

        // Verify string formatting helper
        Log msgOnly{LogLevel::Info, {}, "hello world", std::nullopt, {LogSourceType::Game, ""}};
        require(formatLog(msgOnly) == "[INFO] [Game] hello world", "formatLog message-only mismatch");

        Log errOnly{LogLevel::Error, {}, "", make_error(ErrorCode::NotFound, "missing file"), {LogSourceType::Window, "GLFW"}};
        require(formatLog(errOnly) == "[ERROR] [Window/GLFW] NotFound: missing file", "formatLog error-only with detail mismatch");

        Log msgAndErr{LogLevel::Warn, {}, "load failed", make_error(ErrorCode::IoFailed, "permission denied"), {LogSourceType::Audio, "OpenAL"}};
        require(formatLog(msgAndErr) == "[WARN] [Audio/OpenAL] load failed: IoFailed: permission denied", "formatLog message+error+detail mismatch");

        // Verify source type string helper
        require(logSourceTypeToString(LogSourceType::Game) == "Game", "LogSourceType::Game string mismatch");
        require(logSourceTypeToString(LogSourceType::Engine) == "Engine", "LogSourceType::Engine string mismatch");
        require(logSourceTypeToString(LogSourceType::Renderer) == "Renderer", "LogSourceType::Renderer string mismatch");
        require(logSourceTypeToString(LogSourceType::Window) == "Window", "LogSourceType::Window string mismatch");
        require(logSourceTypeToString(LogSourceType::Audio) == "Audio", "LogSourceType::Audio string mismatch");
        require(logSourceTypeToString(LogSourceType::Other) == "Other", "LogSourceType::Other string mismatch");

        // Verify all severity helpers
        logger.trace("trace msg");
        logger.debug("debug msg");
        logger.info("info msg");
        logger.warn("warn msg");
        logger.error("error msg");
        logger.fatal("fatal msg");

        auto logs = logger.getLogs();
        require(logs.size() == 6, "expected 6 logs at Trace level");
        require(logs[0].level == LogLevel::Trace && logs[0].message == "trace msg", "trace log mismatch");
        require(logs[0].source.type == LogSourceType::Game && logs[0].source.detail.empty(), "default source should be Game");
        require(logs[5].level == LogLevel::Fatal && logs[5].message == "fatal msg", "fatal log mismatch");

        // Verify Error and Result / VoidResult overloads
        logger.clear();
        logger.error(make_error(ErrorCode::InvalidArgument, "bad arg"));
        logger.error("with context", make_error(ErrorCode::ParseFailed, "bad syntax"));

        Result<int> okResult = 42;
        Result<int> errResult = std::unexpected(make_error(ErrorCode::NotInitialized, "not ready"));
        VoidResult okVoid{};
        VoidResult errVoid = std::unexpected(make_error(ErrorCode::OpenGLError, "gl fail"));

        logger.error(okResult);
        logger.error("ignored", okResult);
        logger.error(okVoid);
        logger.error("ignored void", okVoid);
        logger.error(errResult);
        logger.error("init check", errResult);
        logger.error(errVoid);
        logger.error("draw check", errVoid);

        logs = logger.getLogs();
        require(logs.size() == 6, "successful results should not emit logs; expected 6 error logs");
        require(formatLog(logs[0]) == "[ERROR] [Game] InvalidArgument: bad arg", "error overload mismatch");
        require(formatLog(logs[1]) == "[ERROR] [Game] with context: ParseFailed: bad syntax", "message+error overload mismatch");
        require(formatLog(logs[2]) == "[ERROR] [Game] NotInitialized: not ready", "Result<T> error overload mismatch");
        require(formatLog(logs[3]) == "[ERROR] [Game] init check: NotInitialized: not ready", "message+Result<T> error overload mismatch");
        require(formatLog(logs[4]) == "[ERROR] [Game] OpenGLError: gl fail", "VoidResult error overload mismatch");
        require(formatLog(logs[5]) == "[ERROR] [Game] draw check: OpenGLError: gl fail", "message+VoidResult error overload mismatch");

        // Verify knot::log namespace shortcuts and LogChannel
        logger.clear();
        log::info("shortcut msg");
        log::engine.info("boot");
        log::renderer.warn("low fps");
        log::window("GLFW").error("window fail");
        auto openal = log::audio("OpenAL");
        openal.info("device ready");
        openal.error("stream check", errVoid);
        log::source(LogSourceType::Audio, "miniaudio").debug("fallback ready");
        log::source("CustomMod").trace("tick");

        logs = logger.getLogs();
        require(logs.size() == 8, "expected 8 logs from knot::log shortcuts");
        require(formatLog(logs[0]) == "[INFO] [Game] shortcut msg", "log::info mismatch");
        require(formatLog(logs[1]) == "[INFO] [Engine] boot", "log::engine mismatch");
        require(formatLog(logs[2]) == "[WARN] [Renderer] low fps", "log::renderer mismatch");
        require(formatLog(logs[3]) == "[ERROR] [Window/GLFW] window fail", "log::window(\"GLFW\") mismatch");
        require(formatLog(logs[4]) == "[INFO] [Audio/OpenAL] device ready", "openal.info mismatch");
        require(formatLog(logs[5]) == "[ERROR] [Audio/OpenAL] stream check: OpenGLError: gl fail", "openal.error mismatch");
        require(formatLog(logs[6]) == "[DEBUG] [Audio/miniaudio] fallback ready", "log::source(type, detail) mismatch");
        require(formatLog(logs[7]) == "[TRACE] [Other/CustomMod] tick", "log::source(detail) mismatch");

        // Verify level filtering
        logger.clear();
        logger.set(LogLevel::Warn);
        logger.trace("skip");
        logger.debug("skip");
        logger.info("skip");
        logger.warn("keep warn");
        logger.error("keep error");
        logger.fatal("keep fatal");
        require(logger.getLogs().size() == 3, "Warn filter should only record Warn/Error/Fatal");

        logger.set(LogLevel::Off);
        logger.fatal("skip off");
        require(logger.getLogs().size() == 3, "Off filter should record nothing");

        // Verify save() error handling and output file content
        const auto emptySave = logger.save("");
        require(!emptySave, "save(\"\") should fail");
        require(emptySave.error().code == ErrorCode::InvalidArgument, "save(\"\") should return InvalidArgument");

        const auto tempDir = std::filesystem::temp_directory_path() / "notengine_logger_test";
        std::filesystem::remove_all(tempDir);
        const auto outFile = tempDir / "nested" / "test.log";
        const auto saveRes = logger.save(outFile);
        require(saveRes.has_value(), "save() to valid nested path should succeed");
        require(std::filesystem::exists(outFile), "saved log file should exist");

        const std::string savedContent = readAll(outFile);
        require(savedContent == "[WARN] [Game] keep warn\n[ERROR] [Game] keep error\n[FATAL] [Game] keep fatal\n", "saved log file content mismatch");
        std::filesystem::remove_all(tempDir);

        // Restore default level
        logger.clear();
        logger.set(LogLevel::Info);
    } catch (const std::exception& err) {
        std::cerr << "[FAIL] " << err.what() << '\n';
        return 1;
    }

    return 0;
}
