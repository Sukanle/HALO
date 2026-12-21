/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

export module skl.halo:logger;

import std.compat;
import skl.epcd;
import :config;
import :level;

export namespace skl::halo {

struct LogArg {
    enum class Kind : std::uint8_t {
        int64,
        uint64,
        float64,
        boolean,
        string,
    };

    Kind kind = Kind::int64;
    std::int64_t int64_value = 0;
    std::uint64_t uint64_value = 0;
    double float64_value = 0.0;
    bool bool_value = false;
    std::string_view string_value;
};

// A guarded handle to a Quill logger binding. The native pointer is exposed
// only to the host-only `skl.halo.host` module; the binding keeps the Quill
// logger alive until the pin is destroyed.
class NativeLoggerPin {
public:
    NativeLoggerPin() noexcept = default;

    [[nodiscard]] explicit operator bool() const noexcept { return logger_ != nullptr; }
    [[nodiscard]] void *native_logger() const noexcept { return logger_; }

private:
    void *logger_ = nullptr;
    std::shared_ptr<void> keepalive_;

    friend class Logger;
};

class Logger {
public:
    Logger() noexcept = default;
    Logger(const Logger &) noexcept = default;
    Logger(Logger &&) noexcept = default;
    Logger &operator=(const Logger &) noexcept = default;
    Logger &operator=(Logger &&) noexcept = default;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] LoggerId id() const noexcept;
    [[nodiscard]] bool should_log(Level level) const noexcept;
    [[nodiscard]] bool consume_quota() const noexcept;
    [[nodiscard]] NativeLoggerPin pin() const noexcept;

    void record_result(bool queued) const noexcept;
    void record_filtered() const noexcept;
    void record_drop() const noexcept;
    void record_quota_drop() const noexcept;

    // Runtime-format entry used by the stable C ABI. Arguments are borrowed
    // only for this call; the formatted message is copied into the async queue
    // before returning.
    [[nodiscard]] skl::epcd::Status log_runtime(
        Level level, std::string_view tags, std::string_view format, std::span<const LogArg> args) const noexcept;

    // Guaranteed host-owned CRITICAL lane. It bypasses the shared dropping
    // queue, normal filters and per-owner quota; message must already be
    // formatted by the caller.
    [[nodiscard]] bool emit_critical(std::string_view tags, std::string_view message) const noexcept;

private:
    explicit Logger(std::shared_ptr<void> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<void> state_;

    friend class Runtime;
    friend struct RuntimeImplAccess;
};

}   // namespace skl::halo
