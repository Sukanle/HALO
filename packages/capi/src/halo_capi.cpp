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

#include "SKL/HALO/CABI/Halo.h"

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

import skl.halo;

struct halo_runtime {
    std::unique_ptr<skl::halo::Runtime> value;
};

namespace {

struct capi_error {
    skl::halo::HaloError code;
};

[[noreturn]] void fail(skl::halo::HaloError code) { throw capi_error{code}; }
void require(bool condition, skl::halo::HaloError code) {
    if (!condition) fail(code);
}

halo_status success_status() noexcept { return halo_status{0, 0, 0}; }

halo_status error_status(skl::halo::HaloError code) noexcept {
    auto const error = skl::halo::make_error(code);
    return halo_status{error.domain, error.value, 0};
}

template<typename StatusLike>
halo_status to_status(StatusLike const &status) noexcept {
    if (status.ok()) return success_status();
    auto const error = status.error();
    return halo_status{error.domain, error.value, 0};
}

template<typename Fn>
halo_status guard(Fn &&fn) noexcept {
    try {
        return fn();
    } catch (capi_error const &error) {
        return error_status(error.code);
    } catch (...) {
        return error_status(skl::halo::HaloError::internal_error);
    }
}

void check_header(uint32_t abi_version, uint32_t struct_size, std::size_t expected_size) {
    require(abi_version == HALO_CAPI_ABI_VERSION && struct_size >= expected_size,
            skl::halo::HaloError::abi_mismatch);
}

std::string_view to_view(halo_string_view value, bool required, std::size_t max_bytes) {
    require(value.size <= max_bytes, skl::halo::HaloError::invalid_argument);
    if (value.size != 0) {
        require(value.data != nullptr, skl::halo::HaloError::invalid_argument);
    }
    if (required) require(value.data != nullptr && value.size != 0, skl::halo::HaloError::invalid_argument);
    if (value.size == 0 || value.data == nullptr) return {};
    return std::string_view{value.data, value.size};
}

std::string to_string(halo_string_view value, bool required, std::size_t max_bytes = HALO_MAX_STRING_BYTES) {
    auto view = to_view(value, required, max_bytes);
    return std::string{view};
}

skl::halo::Level to_level(uint8_t raw) {
    require(raw <= static_cast<uint8_t>(skl::halo::Level::off), skl::halo::HaloError::invalid_argument);
    return static_cast<skl::halo::Level>(raw);
}

std::vector<std::string> to_names(const halo_string_view *items, uint32_t count) {
    require(count <= 256, skl::halo::HaloError::invalid_argument);
    require(count == 0 || items != nullptr, skl::halo::HaloError::invalid_argument);
    std::vector<std::string> result;
    result.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        result.push_back(to_string(items[i], true));
    }
    return result;
}

skl::halo::SinkDesc to_sink_desc(const halo_sink_desc &raw) {
    check_header(raw.abi_version, raw.struct_size, sizeof(halo_sink_desc));

    constexpr uint32_t known_flags =
        HALO_SINK_FLAG_STDERR | HALO_SINK_FLAG_COLORS | HALO_SINK_FLAG_TRUNCATE;
    require((raw.flags & ~known_flags) == 0, skl::halo::HaloError::invalid_argument);

    skl::halo::SinkDesc desc;
    desc.name = to_string(raw.name, true);
    desc.owner = raw.owner;
    desc.min_level = to_level(raw.min_level);

    switch (raw.kind) {
        case HALO_SINK_CONSOLE:
            desc.kind = skl::halo::SinkDesc::Kind::console;
            desc.to_stderr = (raw.flags & HALO_SINK_FLAG_STDERR) != 0;
            desc.colors = (raw.flags & HALO_SINK_FLAG_COLORS) != 0;
            break;
        case HALO_SINK_FILE:
            desc.kind = skl::halo::SinkDesc::Kind::file;
            desc.path = to_string(raw.path, true, HALO_MAX_STRING_BYTES);
            desc.append = (raw.flags & HALO_SINK_FLAG_TRUNCATE) == 0;
            break;
        case HALO_SINK_ROTATING_FILE:
            desc.kind = skl::halo::SinkDesc::Kind::rotating_file;
            desc.path = to_string(raw.path, true, HALO_MAX_STRING_BYTES);
            desc.append = (raw.flags & HALO_SINK_FLAG_TRUNCATE) == 0;
            require(raw.max_backup_files <= std::numeric_limits<uint32_t>::max(),
                    skl::halo::HaloError::invalid_argument);
            desc.max_file_size = static_cast<std::size_t>(raw.max_file_size);
            desc.max_backup_files = static_cast<uint32_t>(raw.max_backup_files);
            break;
        case HALO_SINK_NULL:
            desc.kind = skl::halo::SinkDesc::Kind::null_sink;
            break;
        case HALO_SINK_CALLBACK: {
            require(raw.callback_write != nullptr, skl::halo::HaloError::invalid_argument);
            desc.kind = skl::halo::SinkDesc::Kind::callback;
            auto write = raw.callback_write;
            auto context = raw.callback_context;
            desc.callback = [write, context](std::string_view line) {
                write(context, line.data(), line.size());
            };
            break;
        }
        default:
            fail(skl::halo::HaloError::invalid_argument);
    }
    return desc;
}

skl::halo::FilterDesc to_filter_desc(const halo_filter_desc &raw) {
    constexpr std::size_t base_size = offsetof(halo_filter_desc, kind);
    require(raw.abi_version == HALO_CAPI_ABI_VERSION && raw.struct_size >= base_size,
            skl::halo::HaloError::abi_mismatch);
    skl::halo::FilterDesc desc;
    desc.name = to_string(raw.name, true);
    desc.logger_prefix = to_string(raw.logger_prefix, false);
    desc.required_tag = to_string(raw.required_tag, false);
    desc.min_level = to_level(raw.min_level);
    desc.sink_names = to_names(raw.sink_names, raw.sink_count);
    desc.owner = raw.owner;

    constexpr std::size_t callback_ext_end = offsetof(halo_filter_desc, timeout_ms);
    if (raw.struct_size >= callback_ext_end) {
        require(raw.reserved2 == 0, skl::halo::HaloError::invalid_argument);
        if (raw.kind == HALO_FILTER_KIND_CALLBACK) {
            require(raw.callback != nullptr, skl::halo::HaloError::invalid_argument);
            auto callback = raw.callback;
            auto context = raw.callback_context;
            desc.callback = [callback, context](std::string_view logger_name, skl::halo::Level level,
                                                std::string_view tags, std::string_view message,
                                                std::uint64_t timestamp) -> bool {
                halo_filter_event event{};
                event.level = static_cast<uint8_t>(level);
                event.logger_name = halo_string_view{logger_name.data(), logger_name.size()};
                event.tags = halo_string_view{tags.data(), tags.size()};
                event.message = halo_string_view{message.data(), message.size()};
                event.timestamp = timestamp;
                try {
                    return callback(context, &event) != 0;
                } catch (...) {
                    return false;
                }
            };
        } else {
            require(raw.kind == HALO_FILTER_KIND_RULE, skl::halo::HaloError::invalid_argument);
        }
        if (raw.struct_size >= offsetof(halo_filter_desc, timeout_ms) + sizeof(raw.timeout_ms)) {
            require(raw.reserved3 == 0, skl::halo::HaloError::invalid_argument);
            desc.timeout_ms = raw.timeout_ms == 0 ? 100u : raw.timeout_ms;
        }
    }
    return desc;
}

skl::halo::LoggerDesc to_logger_desc(const halo_logger_desc &raw) {
    check_header(raw.abi_version, raw.struct_size, sizeof(halo_logger_desc));
    require((raw.flags & ~HALO_LOGGER_FLAG_INHERIT_DEFAULT_SINKS) == 0,
            skl::halo::HaloError::invalid_argument);

    skl::halo::LoggerDesc desc;
    desc.name = to_string(raw.name, true);
    desc.parent = to_string(raw.parent, false);
    desc.pattern = to_string(raw.pattern, false, HALO_MAX_FORMAT_BYTES);
    desc.level = to_level(raw.level);
    desc.sink_names = to_names(raw.sink_names, raw.sink_count);
    desc.inherit_default_sinks = (raw.flags & HALO_LOGGER_FLAG_INHERIT_DEFAULT_SINKS) != 0;
    desc.owner = raw.owner;
    return desc;
}

skl::halo::Config to_config(const halo_config *raw) {
    skl::halo::Config config;
    if (raw == nullptr) return config;
    check_header(raw->abi_version, raw->struct_size, sizeof(halo_config));

    config.backend_thread_name = to_string(raw->backend_thread_name, false);
    if (config.backend_thread_name.empty()) config.backend_thread_name = "HALO";
    config.log_pattern = to_string(raw->log_pattern, false, HALO_MAX_FORMAT_BYTES);
    config.emergency_path = to_string(raw->emergency_path, false, HALO_MAX_STRING_BYTES);
    config.default_level = to_level(raw->default_level);
    config.emergency_enabled = raw->emergency_enabled != 0;
    config.emergency_queue_capacity = raw->emergency_queue_capacity;

    require(raw->default_sink_count <= 256, skl::halo::HaloError::invalid_argument);
    require(raw->default_sink_count == 0 || raw->default_sinks != nullptr,
            skl::halo::HaloError::invalid_argument);
    for (uint32_t i = 0; i < raw->default_sink_count; ++i) {
        config.default_sinks.push_back(to_sink_desc(raw->default_sinks[i]));
    }

    require(raw->owner_quota_count <= 256, skl::halo::HaloError::invalid_argument);
    require(raw->owner_quota_count == 0 || raw->owner_quotas != nullptr,
            skl::halo::HaloError::invalid_argument);
    for (uint32_t i = 0; i < raw->owner_quota_count; ++i) {
        auto const &quota = raw->owner_quotas[i];
        config.owner_quotas.push_back(skl::halo::OwnerQuotaDesc{
            quota.owner, quota.max_events_per_second, quota.burst});
    }
    return config;
}

skl::halo::Runtime &require_runtime(halo_runtime *runtime) {
    require(runtime != nullptr && runtime->value != nullptr, skl::halo::HaloError::invalid_handle);
    return *runtime->value;
}

}  // namespace

static_assert(sizeof(halo_status) == 16, "halo_status must stay 16 bytes");
static_assert(sizeof(halo_arg) == 24, "halo_arg must stay 24 bytes");
static_assert(offsetof(halo_filter_desc, kind) == 88, "legacy halo_filter_desc prefix size changed");
static_assert(static_cast<int32_t>(skl::halo::HaloError::not_initialized) == HALO_ERROR_NOT_INITIALIZED);
static_assert(static_cast<int32_t>(skl::halo::HaloError::invalid_argument) == HALO_ERROR_INVALID_ARGUMENT);
static_assert(static_cast<int32_t>(skl::halo::HaloError::message_too_large) == HALO_ERROR_MESSAGE_TOO_LARGE);
static_assert(static_cast<int32_t>(skl::halo::HaloError::abi_mismatch) == HALO_ERROR_ABI_MISMATCH);
static_assert(skl::halo::HaloError_domain.descriptor.domain == HALO_ERROR_DOMAIN_ID);

extern "C" {

HALO_CAPI_API uint32_t halo_abi_version(void) { return HALO_CAPI_ABI_VERSION; }

HALO_CAPI_API uint64_t halo_error_domain(void) { return HALO_ERROR_DOMAIN_ID; }

HALO_CAPI_API halo_status halo_runtime_create(const halo_config *config, halo_runtime **out_runtime) {
    return guard([&]() -> halo_status {
        require(out_runtime != nullptr, skl::halo::HaloError::invalid_argument);
        *out_runtime = nullptr;
        auto created = skl::halo::Runtime::create(to_config(config));
        if (!created) {
            return halo_status{created.error().domain, created.error().value, 0};
        }
        auto *runtime = new halo_runtime{std::move(created).value()};
        *out_runtime = runtime;
        return success_status();
    });
}

HALO_CAPI_API void halo_runtime_destroy(halo_runtime *runtime) {
    try {
        delete runtime;
    } catch (...) {
    }
}

HALO_CAPI_API halo_status halo_runtime_start(halo_runtime *runtime) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.start());
    });
}

HALO_CAPI_API halo_status halo_runtime_shutdown(halo_runtime *runtime, uint32_t timeout_ms) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.shutdown(std::chrono::milliseconds{timeout_ms}));
    });
}

HALO_CAPI_API halo_status halo_runtime_flush_all(halo_runtime *runtime, uint32_t timeout_ms) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.flush(skl::halo::FlushScope::all(), std::chrono::milliseconds{timeout_ms}));
    });
}

HALO_CAPI_API halo_status halo_runtime_flush_logger(halo_runtime *runtime, halo_logger_id id, uint32_t timeout_ms) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.flush(skl::halo::FlushScope::one(id), std::chrono::milliseconds{timeout_ms}));
    });
}

HALO_CAPI_API halo_status halo_register_sink(halo_runtime *runtime, const halo_sink_desc *desc,
                                             halo_sink_id *out_id) {
    return guard([&]() -> halo_status {
        require(desc != nullptr && out_id != nullptr, skl::halo::HaloError::invalid_argument);
        auto &rt = require_runtime(runtime);
        auto result = rt.create_sink(to_sink_desc(*desc));
        if (!result) return halo_status{result.error().domain, result.error().value, 0};
        *out_id = result.value();
        return success_status();
    });
}

HALO_CAPI_API halo_status halo_unregister_sink(halo_runtime *runtime, halo_sink_id id) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.destroy_sink(id));
    });
}

HALO_CAPI_API halo_status halo_register_logger(halo_runtime *runtime, const halo_logger_desc *desc,
                                               halo_logger_id *out_id) {
    return guard([&]() -> halo_status {
        require(desc != nullptr && out_id != nullptr, skl::halo::HaloError::invalid_argument);
        auto &rt = require_runtime(runtime);
        auto result = rt.create_logger(to_logger_desc(*desc));
        if (!result) return halo_status{result.error().domain, result.error().value, 0};
        *out_id = result.value().id();
        return success_status();
    });
}

HALO_CAPI_API halo_status halo_unregister_logger(halo_runtime *runtime, halo_logger_id id) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.destroy_logger(id));
    });
}

HALO_CAPI_API halo_status halo_register_filter(halo_runtime *runtime, const halo_filter_desc *desc,
                                               halo_filter_id *out_id) {
    return guard([&]() -> halo_status {
        require(desc != nullptr && out_id != nullptr, skl::halo::HaloError::invalid_argument);
        auto &rt = require_runtime(runtime);
        auto result = rt.create_filter(to_filter_desc(*desc));
        if (!result) return halo_status{result.error().domain, result.error().value, 0};
        *out_id = result.value();
        return success_status();
    });
}

HALO_CAPI_API halo_status halo_unregister_filter(halo_runtime *runtime, halo_filter_id id) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.destroy_filter(id));
    });
}

HALO_CAPI_API halo_status halo_reconfigure_logger(halo_runtime *runtime, halo_logger_id id,
                                                  const halo_logger_desc *desc) {
    return guard([&]() -> halo_status {
        require(desc != nullptr, skl::halo::HaloError::invalid_argument);
        auto &rt = require_runtime(runtime);
        return to_status(rt.reconfigure_logger(id, to_logger_desc(*desc)));
    });
}

HALO_CAPI_API halo_status halo_reconfigure_sink(halo_runtime *runtime, halo_sink_id id,
                                                const halo_sink_desc *desc) {
    return guard([&]() -> halo_status {
        require(desc != nullptr, skl::halo::HaloError::invalid_argument);
        auto &rt = require_runtime(runtime);
        return to_status(rt.reconfigure_sink(id, to_sink_desc(*desc)));
    });
}

HALO_CAPI_API halo_status halo_log(halo_runtime *runtime, halo_logger_id id, uint8_t level,
                                   halo_string_view tags, halo_string_view fmt, const halo_arg *args,
                                   uint32_t arg_count) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        auto const parsed_level = to_level(level);
        auto const tags_view = to_view(tags, false, HALO_MAX_STRING_BYTES);
        auto const fmt_view = to_view(fmt, false, HALO_MAX_FORMAT_BYTES);
        require(arg_count <= HALO_MAX_LOG_ARGS, skl::halo::HaloError::invalid_argument);
        require(arg_count == 0 || args != nullptr, skl::halo::HaloError::invalid_argument);

        std::vector<skl::halo::LogArg> converted;
        converted.reserve(arg_count);
        for (uint32_t i = 0; i < arg_count; ++i) {
            auto const &raw = args[i];
            skl::halo::LogArg arg;
            switch (raw.kind) {
                case HALO_ARG_INT64:
                    arg.kind = skl::halo::LogArg::Kind::int64;
                    arg.int64_value = raw.value.int64_value;
                    break;
                case HALO_ARG_UINT64:
                    arg.kind = skl::halo::LogArg::Kind::uint64;
                    arg.uint64_value = raw.value.uint64_value;
                    break;
                case HALO_ARG_FLOAT64:
                    arg.kind = skl::halo::LogArg::Kind::float64;
                    arg.float64_value = raw.value.float64_value;
                    break;
                case HALO_ARG_BOOL:
                    arg.kind = skl::halo::LogArg::Kind::boolean;
                    arg.bool_value = raw.value.bool_value != 0;
                    break;
                case HALO_ARG_STRING:
                    arg.kind = skl::halo::LogArg::Kind::string;
                    arg.string_value = to_view(raw.value.string_value, false, HALO_MAX_STRING_BYTES);
                    break;
                default:
                    fail(skl::halo::HaloError::invalid_argument);
            }
            converted.push_back(arg);
        }

        auto logger = rt.get_logger(id);
        if (!logger) return halo_status{logger.error().domain, logger.error().value, 0};
        return to_status(logger.value().log_runtime(
            parsed_level, tags_view, fmt_view,
            std::span<const skl::halo::LogArg>{converted.data(), converted.size()}));
    });
}

HALO_CAPI_API halo_status halo_log_preformatted(halo_runtime *runtime, halo_logger_id id, uint8_t level,
                                                halo_string_view tags, halo_string_view message) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        auto const parsed_level = to_level(level);
        auto const tags_view = to_view(tags, false, HALO_MAX_STRING_BYTES);
        auto const message_view = to_view(message, false, HALO_MAX_MESSAGE_BYTES);

        skl::halo::LogArg arg;
        arg.kind = skl::halo::LogArg::Kind::string;
        arg.string_value = message_view;

        auto logger = rt.get_logger(id);
        if (!logger) return halo_status{logger.error().domain, logger.error().value, 0};
        return to_status(logger.value().log_runtime(
            parsed_level, tags_view, "{}",
            std::span<const skl::halo::LogArg>{&arg, 1}));
    });
}

HALO_CAPI_API halo_status halo_set_logger_level(halo_runtime *runtime, halo_logger_id id, uint8_t level) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.set_level(id, to_level(level)));
    });
}

HALO_CAPI_API halo_status halo_get_logger_level(halo_runtime *runtime, halo_logger_id id, uint8_t *out_level) {
    return guard([&]() -> halo_status {
        require(out_level != nullptr, skl::halo::HaloError::invalid_argument);
        auto &rt = require_runtime(runtime);
        auto result = rt.effective_level(id);
        if (!result) return halo_status{result.error().domain, result.error().value, 0};
        *out_level = static_cast<uint8_t>(result.value());
        return success_status();
    });
}

HALO_CAPI_API halo_status halo_set_owner_quota(halo_runtime *runtime, uint64_t owner,
                                               uint64_t max_events_per_second, uint64_t burst) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.set_owner_quota(owner, max_events_per_second, burst));
    });
}

HALO_CAPI_API halo_status halo_invalidate_owner(halo_runtime *runtime, uint64_t owner) {
    return guard([&]() -> halo_status {
        auto &rt = require_runtime(runtime);
        return to_status(rt.invalidate_owner(owner));
    });
}

HALO_CAPI_API halo_status halo_host_api_init(halo_runtime *runtime, halo_host_api *out_api) {
    return guard([&]() -> halo_status {
        require(runtime != nullptr && out_api != nullptr, skl::halo::HaloError::invalid_argument);
        *out_api = halo_host_api{};
        out_api->abi_version = HALO_CAPI_ABI_VERSION;
        out_api->struct_size = sizeof(halo_host_api);
        out_api->runtime = runtime;
        out_api->runtime_flush = &halo_runtime_flush_all;
        out_api->flush_logger = &halo_runtime_flush_logger;
        out_api->register_logger = &halo_register_logger;
        out_api->unregister_logger = &halo_unregister_logger;
        out_api->register_sink = &halo_register_sink;
        out_api->unregister_sink = &halo_unregister_sink;
        out_api->register_filter = &halo_register_filter;
        out_api->unregister_filter = &halo_unregister_filter;
        out_api->log = &halo_log;
        out_api->log_preformatted = &halo_log_preformatted;
        out_api->set_logger_level = &halo_set_logger_level;
        out_api->set_owner_quota = &halo_set_owner_quota;
        out_api->invalidate_owner = &halo_invalidate_owner;
        out_api->reconfigure_logger = &halo_reconfigure_logger;
        out_api->reconfigure_sink = &halo_reconfigure_sink;
        return success_status();
    });
}

}  // extern "C"
