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

export module skl.halo:runtime;

import std.compat;
import skl.epcd;
import :config;
import :error;
import :filter;
import :level;
import :logger;
import :sink;

export namespace skl::halo {

class Runtime {
public:
    [[nodiscard]] static skl::epcd::Result<std::unique_ptr<Runtime>> create(Config config);

    Runtime();
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;
    Runtime(Runtime &&) noexcept;
    Runtime &operator=(Runtime &&) noexcept;

    [[nodiscard]] bool is_running() const noexcept;

    skl::epcd::Status start();
    skl::epcd::Status shutdown(std::chrono::milliseconds timeout);

    [[nodiscard]] skl::epcd::Result<Logger> create_logger(LoggerDesc desc);
    [[nodiscard]] skl::epcd::Result<SinkId> create_sink(SinkDesc desc);
    [[nodiscard]] skl::epcd::Result<FilterId> create_filter(FilterDesc desc);

    skl::epcd::Status destroy_logger(LoggerId id);
    skl::epcd::Status destroy_sink(SinkId id);
    skl::epcd::Status destroy_filter(FilterId id);

    // Rebuild the underlying Quill logger while keeping the logical LoggerId
    // stable. Existing Logger handles observe the new binding automatically.
    skl::epcd::Status reconfigure_logger(LoggerId id, LoggerDesc desc);
    // Rebuild an existing sink with new descriptor fields (for example a new
    // file path) and rebuild every logger that routes to it.
    skl::epcd::Status reconfigure_sink(SinkId id, SinkDesc desc);

    [[nodiscard]] std::optional<Logger> find_logger(std::string_view name) const;
    [[nodiscard]] skl::epcd::Result<Logger> get_logger(LoggerId id) const;
    skl::epcd::Status set_level(LoggerId id, Level level);
    [[nodiscard]] skl::epcd::Result<Level> effective_level(LoggerId id) const;
    skl::epcd::Status set_owner_quota(std::uint64_t owner, std::uint64_t max_events_per_second,
                                      std::uint64_t burst = 0);
    // Plugin generation unload seam: disable and remove every registration
    // owned by `owner` before the plugin image may be released.
    skl::epcd::Status invalidate_owner(std::uint64_t owner);

    skl::epcd::Status flush(FlushScope scope, std::chrono::milliseconds timeout);
    [[nodiscard]] StatsSnapshot stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace skl::halo
