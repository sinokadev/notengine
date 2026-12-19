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

using VoidResult = std::expected<void, Error>;

} // namespace knot
