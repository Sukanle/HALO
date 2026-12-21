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

// Host-only async logging entry points. This module imports Quill and is not
// part of the plugin-facing ABI.

export module skl.halo.host;

import std.compat;
import skl.halo.detail;
import skl.halo;

namespace detail {
using skl::halo::Level;
using skl::halo::Logger;

template<Level L>
[[nodiscard]] constexpr quill::LogLevel quill_level() noexcept {
    if constexpr (L == Level::trace) {
        return quill::LogLevel::TraceL3;
    } else if constexpr (L == Level::debug) {
        return quill::LogLevel::Debug;
    } else if constexpr (L == Level::info) {
        return quill::LogLevel::Info;
    } else if constexpr (L == Level::warn) {
        return quill::LogLevel::Warning;
    } else if constexpr (L == Level::error) {
        return quill::LogLevel::Error;
    } else {
        return quill::LogLevel::Critical;
    }
}

template<Level L, typename... Args>
inline bool log_path(const Logger &logger, const char *tags, const char *fmt, bool check_quota, Args &&...args) {
    if (!logger.should_log(L)) {
        logger.record_filtered();
        return false;
    }
    if (check_quota && !logger.consume_quota()) {
        logger.record_quota_drop();
        return false;
    }

    auto pin = logger.pin();
    if (!pin) {
        logger.record_drop();
        return false;
    }

    auto *native = static_cast<skl::halo::detail::QuillLogger *>(pin.native_logger());
    if (native == nullptr) {
        logger.record_drop();
        return false;
    }

    constexpr quill::LogLevel qlevel = quill_level<L>();
    static constexpr quill::MacroMetadata metadata{
        "",
        "",
        "",
        nullptr,
        qlevel,
        quill::MacroMetadata::Event::LogWithRuntimeMetadataDeepCopy,
    };

    bool queued = false;
    try {
        queued = native->template log_statement_runtime_metadata<false>(&metadata, fmt != nullptr ? fmt : "", "", "",
            tags != nullptr ? tags : "", 0, qlevel, std::forward<Args>(args)...);
    } catch (...) {
        queued = false;
    }

    logger.record_result(queued);
    return queued;
}

template<typename... Args>
std::string format_message(const char *fmt, Args &&...args) {
    if constexpr (sizeof...(Args) == 0) {
        return fmt != nullptr ? std::string{fmt} : std::string{};
    } else {
        try {
            auto values = std::make_tuple(std::decay_t<Args>(std::forward<Args>(args))...);
            return std::apply(
                [&](auto &&...stored) {
                    return std::vformat(
                        fmt != nullptr ? std::string_view{fmt} : std::string_view{}, std::make_format_args(stored...));
                },
                values);
        } catch (...) {
            return fmt != nullptr ? std::string{fmt} : std::string{};
        }
    }
}

template<Level L>
inline bool log_impl(const Logger &logger, const char *tags, const char *fmt, auto &&...args) {
    if constexpr (L == Level::critical) {
        std::string message = format_message(fmt, std::forward<decltype(args)>(args)...);
        const bool emergency = logger.emit_critical(tags != nullptr ? tags : "", message);

        bool normal = false;
        if (logger.should_log(Level::critical)) {
            normal = log_path<Level::critical>(logger, tags, "{}", false, static_cast<const std::string &>(message));
        }
        return emergency || normal;
    } else {
        return log_path<L>(logger, tags, fmt, true, std::forward<decltype(args)>(args)...);
    }
}

}   // namespace detail

export namespace skl::halo::host {

template<typename... Args>
inline bool log_trace(const Logger &logger, const char *tags, const char *fmt, Args &&...args) {
    return ::detail::log_impl<Level::trace>(logger, tags, fmt, std::forward<Args>(args)...);
}

template<typename... Args>
inline bool log_debug(const Logger &logger, const char *tags, const char *fmt, Args &&...args) {
    return ::detail::log_impl<Level::debug>(logger, tags, fmt, std::forward<Args>(args)...);
}

template<typename... Args>
inline bool log_info(const Logger &logger, const char *tags, const char *fmt, Args &&...args) {
    return ::detail::log_impl<Level::info>(logger, tags, fmt, std::forward<Args>(args)...);
}

template<typename... Args>
inline bool log_warn(const Logger &logger, const char *tags, const char *fmt, Args &&...args) {
    return ::detail::log_impl<Level::warn>(logger, tags, fmt, std::forward<Args>(args)...);
}

template<typename... Args>
inline bool log_error(const Logger &logger, const char *tags, const char *fmt, Args &&...args) {
    return ::detail::log_impl<Level::error>(logger, tags, fmt, std::forward<Args>(args)...);
}

template<typename... Args>
inline bool log_critical(const Logger &logger, const char *tags, const char *fmt, Args &&...args) {
    return ::detail::log_impl<Level::critical>(logger, tags, fmt, std::forward<Args>(args)...);
}

}   // namespace skl::halo::host
