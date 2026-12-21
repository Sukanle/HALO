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

export module skl.halo:filter;

import std.compat;
import :level;
import :sink;

export namespace skl::halo {

using FilterId = std::uint64_t;

using FilterCallback = std::function<bool(std::string_view logger_name, Level level, std::string_view tags,
                                          std::string_view message, std::uint64_t timestamp)>;

// A filter is a drop rule applied when its logger prefix matches. Empty fields
// are wildcards; all configured conditions must pass. A callback filter
// replaces the rule check; returning false drops the event.
struct FilterDesc {
    std::string name;
    std::string logger_prefix;
    std::string required_tag;
    Level min_level = Level::trace;
    std::vector<std::string> sink_names;
    std::uint64_t owner = 0;
    FilterCallback callback;
    std::uint32_t timeout_ms = 100;
    std::shared_ptr<void> callback_gate;
};

}  // namespace skl::halo
