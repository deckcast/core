// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The error type and the Result type that every core library returns.

#include <cassert>
#include <string>
#include <utility>
#include <variant>

namespace dc {

/// Kinds of failure that a core function can report.
enum class ErrorCode {
    invalid_argument,  ///< The caller gave a value that is not permitted.
    not_found,         ///< A file, key or item does not exist.
    io,                ///< A read or a write to a file or device failed.
    parse,             ///< Data is not in the expected format.
    unsupported,       ///< The operation is not available on this platform or build.
    conflict,          ///< A constraint or a lock stopped the operation. A retry can succeed.
    internal,          ///< A defect in core. Report it.
};

/// Gives the English name of an error code, for logs.
[[nodiscard]] const char* to_string(ErrorCode code) noexcept;

/// A failure: a code and a message for people.
struct Error {
    ErrorCode code{ErrorCode::internal};  ///< The kind of failure.
    std::string message;                  ///< What failed, in one sentence.
};

/// Holds a value of type T, or an Error.
/// Core functions return Result instead of throwing exceptions.
template <class T>
class [[nodiscard]] Result {
public:
    /// Makes a Result that holds a value.
    Result(T value) : data_(std::move(value)) {}

    /// Makes a Result that holds an error.
    Result(Error error) : data_(std::move(error)) {}

    /// Tells if the Result holds a value.
    [[nodiscard]] bool ok() const noexcept { return std::holds_alternative<T>(data_); }

    /// Tells if the Result holds a value.
    explicit operator bool() const noexcept { return ok(); }

    /// Gives the value. Call this only when ok() is true.
    [[nodiscard]] const T& value() const& {
        assert(ok());
        return std::get<T>(data_);
    }

    /// Gives the value. Call this only when ok() is true.
    [[nodiscard]] T& value() & {
        assert(ok());
        return std::get<T>(data_);
    }

    /// Moves the value out. Call this only when ok() is true.
    [[nodiscard]] T&& value() && {
        assert(ok());
        return std::get<T>(std::move(data_));
    }

    /// Gives the value, or the fallback when the Result holds an error.
    [[nodiscard]] T value_or(T fallback) const& { return ok() ? std::get<T>(data_) : std::move(fallback); }

    /// Gives the error. Call this only when ok() is false.
    [[nodiscard]] const Error& error() const& {
        assert(!ok());
        return std::get<Error>(data_);
    }

private:
    std::variant<T, Error> data_;
};

/// A Result for an operation that gives no value.
template <>
class [[nodiscard]] Result<void> {
public:
    /// Makes a successful Result.
    Result() = default;

    /// Makes a Result that holds an error.
    Result(Error error) : error_(std::move(error)), ok_(false) {}

    /// Tells if the operation succeeded.
    [[nodiscard]] bool ok() const noexcept { return ok_; }

    /// Tells if the operation succeeded.
    explicit operator bool() const noexcept { return ok_; }

    /// Gives the error. Call this only when ok() is false.
    [[nodiscard]] const Error& error() const& {
        assert(!ok_);
        return error_;
    }

private:
    Error error_{};
    bool ok_{true};
};

/// Makes an Error from a code and a message.
[[nodiscard]] inline Error fail(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

}  // namespace dc
