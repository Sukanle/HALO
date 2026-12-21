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

export module skl.halo:sink;

import std.compat;
import :level;

export namespace skl::halo {

using SinkId = std::uint64_t;

using HostSinkCallback = std::function<void(std::string_view)>;

struct SinkDesc {
    enum class Kind : std::uint8_t {
        console,
        file,
        rotating_file,
        null_sink,
        callback,
    };

    std::string name;
    Kind kind = Kind::console;
    std::string path;
    bool to_stderr = true;
    bool colors = false;
    bool append = true;
    std::size_t max_file_size = 0;
    std::uint32_t max_backup_files = 0;
    Level min_level = Level::trace;
    HostSinkCallback callback;
    std::uint64_t owner = 0;
};

struct SinkStats {
    std::string name;
    std::uint64_t written = 0;
    std::uint64_t dropped = 0;
    std::uint64_t errors = 0;
};

}   // namespace skl::halo
