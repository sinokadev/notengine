#pragma once

#include <expected>
#include <string>
#include <utility>

namespace knot {

enum class ErrorCode {
    InvalidArgument,
    NotInitialized,
    NotFound,
    AlreadyExists,
    ResourceLoadFailed,
    ParseFailed,
    ShaderCompileFailed,
    OpenGLError,
    OpenALError,
    IoFailed,
    InternalError,
};

struct Error {
    ErrorCode code;
    std::string message;
};

inline Error make_error(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

template <typename T> using Result = std::expected<T, Error>;

struct VoidResult : std::expected<void, Error> {
    using Base = std::expected<void, Error>;
    using Base::Base;
    using Base::operator=;

    constexpr VoidResult(const Base& other) : Base(other) {
    }
    constexpr VoidResult(Base&& other) noexcept : Base(std::move(other)) {
    }

    [[nodiscard]] constexpr int exitCode() const noexcept {
        return has_value() ? 0 : 1;
    }
};

} // namespace knot
