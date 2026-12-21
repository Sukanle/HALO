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

export module skl.halo:config;

import std.compat;
import :filter;
import :level;
import :sink;

export namespace skl::halo {

using LoggerId = std::uint64_t;

struct LoggerDesc {
    std::string name;
    std::string parent;
    Level level = Level::info;
    std::vector<std::string> sink_names;
    bool inherit_default_sinks = true;
    std::string pattern;
    std::uint64_t owner = 0;
};

struct OwnerQuotaDesc {
    std::uint64_t owner = 0;
    std::uint64_t max_events_per_second = 0;   // 0 = unlimited
    std::uint64_t burst = 0;                   // 0 = one second's worth
};

struct Config {
    std::string backend_thread_name = "HALO";
    Level default_level = Level::info;
    std::string log_pattern;
    std::vector<SinkDesc> default_sinks;
    std::vector<OwnerQuotaDesc> owner_quotas;
    bool emergency_enabled = true;
    std::string emergency_path;   // empty = stderr
    std::size_t emergency_queue_capacity = 256;
};

enum class FlushKind : std::uint8_t {
    all,
    logger,
};

struct FlushScope {
    FlushKind kind = FlushKind::all;
    LoggerId logger = 0;

    [[nodiscard]] static FlushScope all() noexcept { return FlushScope{}; }
    [[nodiscard]] static FlushScope one(LoggerId id) noexcept { return FlushScope{FlushKind::logger, id}; }
};

struct LoggerStats {
    std::string name;
    std::uint64_t accepted = 0;
    std::uint64_t dropped = 0;
    std::uint64_t filtered = 0;
    std::uint64_t quota_dropped = 0;
};

struct StatsSnapshot {
    std::uint64_t backend_errors = 0;
    std::uint64_t flush_timeouts = 0;
    std::uint64_t filter_timeouts = 0;
    std::uint64_t emergency_written = 0;
    std::uint64_t emergency_errors = 0;
    std::vector<LoggerStats> loggers;
    std::vector<SinkStats> sinks;
};

}   // namespace skl::halo
