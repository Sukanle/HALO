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

export module skl.halo.plugin:bridge;

import std.compat;
import skl.halo;
import skl.abix.utils;

export namespace skl::halo::plugin {

// Explicit bridge from an ABIX LogState/LogRecord sink into a HALO logger.
// Multiple explicit LogStates (one per ABIX-bearing DSO) can be attached to
// the same HALO runtime/logger. ABIX's default_log_state() is per-DSO; the
// caller must attach the bridge in each DSO that should be observed.
[[nodiscard]] skl::epcd::Status attach_abix_log_state(
    skl::abix::utils::LogState &state, halo_runtime *runtime, halo_logger_id logger,
    std::string_view tags = {}, skl::abix::utils::LogLevel level = skl::abix::utils::LogLevel::WARN);

[[nodiscard]] skl::epcd::Status detach_abix_log_state(skl::abix::utils::LogState &state) noexcept;

// Convenience for the convenience state of the calling module/Dso. Plugin
// code should prefer an explicit LogState passed by its own initialization.
[[nodiscard]] skl::epcd::Status attach_default_abix_log_state(
    halo_runtime *runtime, halo_logger_id logger, std::string_view tags = {},
    skl::abix::utils::LogLevel level = skl::abix::utils::LogLevel::WARN);

[[nodiscard]] skl::epcd::Status detach_default_abix_log_state() noexcept;

}  // namespace skl::halo::plugin
