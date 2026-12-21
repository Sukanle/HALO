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

export module skl.halo:level;

import std.compat;

export namespace skl::halo {

// Canonical HALO levels. The explicit values mirror the ABIX v0.7.2
// diagnostic level ABI and are part of the host-facing contract.
enum class Level : std::uint8_t {
    trace = 0X00,
    debug = 0X01,
    info = 0X02,
    warn = 0X03,
    error = 0X04,
    critical = 0X05,
    off = 0X06,
};

[[nodiscard]] constexpr bool is_event_level(Level level) noexcept {
    return static_cast<std::uint8_t>(level) <= static_cast<std::uint8_t>(Level::critical);
}

[[nodiscard]] constexpr std::uint8_t level_rank(Level level) noexcept {
    return static_cast<std::uint8_t>(level);
}

}  // namespace skl::halo
