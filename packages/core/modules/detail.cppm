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

// Host-only internal Quill types. This module is not re-exported by
// `skl.halo` and must never be imported by plugins or the C ABI boundary.

export module skl.halo.detail;

import std.compat;
export import quill;

export namespace skl::halo::detail {

struct HaloFrontendOptions : quill::FrontendOptions {
    static constexpr quill::QueueType queue_type = quill::QueueType::BoundedDropping;
    static constexpr size_t initial_queue_capacity = 512U * 1'024U;
};

using QuillLogger = quill::LoggerImpl<HaloFrontendOptions>;
using QuillFrontend = quill::FrontendImpl<HaloFrontendOptions>;

}   // namespace skl::halo::detail
