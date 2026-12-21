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

module;

#include "SKL/HALO/CABI/Halo.h"
#include "SKL/ABIX/Macros.h"

module skl.halo.plugin;
import std.compat;
import skl.halo;
import skl.abix.utils;
import :host;
import :bridge;

namespace skl::halo::plugin {
namespace {

using skl::epcd::Error;
using skl::epcd::Status;

struct BridgeConfig {
    halo_runtime *runtime = nullptr;
    halo_logger_id logger = 0;
    std::string tags;
};

struct AttachedState {
    skl::abix::utils::LogState *state = nullptr;
    skl::abix::utils::log_record_sink_t previous_sink = nullptr;
    skl::abix::utils::LogLevel previous_level = skl::abix::utils::LogLevel::WARN;
};

std::mutex g_bridge_mutex;
std::shared_ptr<const BridgeConfig> g_bridge_config;
std::vector<AttachedState> g_attached_states;

Status bridge_error(HaloPluginError code) noexcept { return Status{make_error(code)}; }

constexpr std::uint8_t map_abix_level(skl::abix::utils::LogLevel level) noexcept {
#if SKL_ABIX_PROJECT_VERSION >= SKL_ABIX_VERSION_NUMBER(0, 7, 2)
    switch (static_cast<std::uint8_t>(level)) {
        case 0: return HALO_LEVEL_TRACE;
        case 1: return HALO_LEVEL_DEBUG;
        case 2: return HALO_LEVEL_INFO;
        case 3: return HALO_LEVEL_WARN;
        case 4: return HALO_LEVEL_ERROR;
        case 5: return HALO_LEVEL_CRITICAL;
        default: return HALO_LEVEL_OFF;
    }
#else
    switch (static_cast<std::uint8_t>(level)) {
        case 0: return HALO_LEVEL_DEBUG;
        case 1: return HALO_LEVEL_INFO;
        case 2: return HALO_LEVEL_WARN;
        case 3: return HALO_LEVEL_ERROR;
        default: return HALO_LEVEL_OFF;
    }
#endif
}

void abix_log_sink(skl::abix::utils::LogRecord const *record) noexcept {
    if (record == nullptr) return;
    std::shared_ptr<const BridgeConfig> config;
    {
        std::lock_guard<std::mutex> lock{g_bridge_mutex};
        config = g_bridge_config;
    }
    if (!config || config->runtime == nullptr || config->logger == 0) return;
    auto const level = map_abix_level(record->level);
    if (level > HALO_LEVEL_CRITICAL) return;

    char const *data = record->message != nullptr ? record->message : "";
    halo_string_view message{data, record->length};
    std::string owned_message;
    if (record->truncated) {
        try {
            owned_message.assign(data, record->length);
            owned_message += " [truncated]";
            message = halo_string_view{owned_message.data(), owned_message.size()};
        } catch (...) {
            return;
        }
    }
    halo_string_view tags{config->tags.data(), config->tags.size()};
    (void)halo_log_preformatted(config->runtime, config->logger, level, tags, message);
}

}  // namespace

Status attach_abix_log_state(skl::abix::utils::LogState &state, halo_runtime *runtime,
                             halo_logger_id logger, std::string_view tags,
                             skl::abix::utils::LogLevel level) {
    if (runtime == nullptr || logger == 0) return bridge_error(HaloPluginError::invalid_argument);
    std::lock_guard<std::mutex> lock{g_bridge_mutex};
    for (auto const &attached : g_attached_states) {
        if (attached.state == &state) {
            if (!g_bridge_config || g_bridge_config->runtime != runtime ||
                g_bridge_config->logger != logger) {
                return bridge_error(HaloPluginError::bridge_conflict);
            }
            skl::abix::utils::set_log_level(state, level);
            return Status::success();
        }
    }
    if (g_bridge_config != nullptr &&
        (g_bridge_config->runtime != runtime || g_bridge_config->logger != logger)) {
        return bridge_error(HaloPluginError::bridge_conflict);
    }
    try {
        if (!g_bridge_config) {
            auto config = std::make_shared<BridgeConfig>();
            config->runtime = runtime;
            config->logger = logger;
            config->tags.assign(tags.data(), tags.size());
            g_bridge_config = std::move(config);
        }
        AttachedState attached;
        attached.state = &state;
        attached.previous_sink = skl::abix::utils::get_log_record_sink(state);
        attached.previous_level = skl::abix::utils::get_log_level(state);
        g_attached_states.push_back(attached);
        skl::abix::utils::set_log_level(state, level);
        skl::abix::utils::set_log_record_sink(state, &abix_log_sink);
        return Status::success();
    } catch (...) {
        return bridge_error(HaloPluginError::internal_error);
    }
}

Status detach_abix_log_state(skl::abix::utils::LogState &state) noexcept {
    try {
        std::lock_guard<std::mutex> lock{g_bridge_mutex};
        for (auto it = g_attached_states.begin(); it != g_attached_states.end(); ++it) {
            if (it->state != &state) continue;
            skl::abix::utils::set_log_record_sink(state, it->previous_sink);
            skl::abix::utils::set_log_level(state, it->previous_level);
            g_attached_states.erase(it);
            if (g_attached_states.empty()) g_bridge_config.reset();
            return Status::success();
        }
        return bridge_error(HaloPluginError::bridge_not_attached);
    } catch (...) {
        return bridge_error(HaloPluginError::internal_error);
    }
}

Status attach_default_abix_log_state(halo_runtime *runtime, halo_logger_id logger, std::string_view tags,
                                     skl::abix::utils::LogLevel level) {
    return attach_abix_log_state(skl::abix::utils::default_log_state(), runtime, logger, tags, level);
}

Status detach_default_abix_log_state() noexcept {
    return detach_abix_log_state(skl::abix::utils::default_log_state());
}

}  // namespace skl::halo::plugin
