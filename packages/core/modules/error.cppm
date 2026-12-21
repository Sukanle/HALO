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

#include <SKL/EPCD/Macros.h>

export module skl.halo:error;

import std.compat;
export import skl.epcd;

#define HALO_ERROR_LIST(X)                                                                                 \
    X(not_initialized, 1, "HALO runtime is not initialized", ::skl::epcd::GenericCondition::not_supported) \
    X(already_initialized, 2, "HALO runtime is already active in this process",                            \
      ::skl::epcd::GenericCondition::file_exists)                                                          \
    X(already_started, 3, "HALO runtime is already started", ::skl::epcd::GenericCondition::file_exists)   \
    X(invalid_argument, 4, "Invalid HALO argument", ::skl::epcd::GenericCondition::invalid_argument)       \
    X(not_found, 5, "HALO object was not found", ::skl::epcd::GenericCondition::no_such_file_or_directory) \
    X(conflict, 6, "HALO object conflicts with an existing object", ::skl::epcd::GenericCondition::file_exists) \
    X(invalid_handle, 7, "Invalid HALO handle", ::skl::epcd::GenericCondition::bad_address)                \
    X(stale_generation, 8, "HALO handle belongs to an expired generation",                                 \
      ::skl::epcd::GenericCondition::identifier_removed)                                                   \
    X(wrong_handle_kind, 9, "HALO handle has the wrong kind", ::skl::epcd::GenericCondition::bad_message)  \
    X(backend_thread_forbidden, 10, "Operation is forbidden on the logging backend thread",                \
      ::skl::epcd::GenericCondition::resource_unavailable_try_again)                                       \
    X(timeout, 11, "HALO operation timed out", ::skl::epcd::GenericCondition::timed_out)                   \
    X(queue_overflow, 12, "HALO log queue is full", ::skl::epcd::GenericCondition::no_buffer_space)        \
    X(io_error, 13, "HALO sink I/O failed", ::skl::epcd::GenericCondition::io_error)                       \
    X(permission_denied, 14, "HALO operation is not permitted",                                            \
      ::skl::epcd::GenericCondition::permission_denied)                                                    \
    X(disabled, 15, "HALO logging is disabled", ::skl::epcd::GenericCondition::operation_not_supported)    \
    X(internal_error, 16, "Internal HALO failure", ::skl::epcd::GenericCondition::unknown)                \
    X(message_too_large, 17, "HALO formatted message exceeds the maximum size",                           \
      ::skl::epcd::GenericCondition::message_size)                                                        \
    X(abi_mismatch, 18, "HALO ABI version or structure size mismatch",                                    \
      ::skl::epcd::GenericCondition::invalid_argument)

export namespace skl::halo {

inline constexpr std::uint16_t HALO_MODULE_ID = 0X004;

EPCD_DEFINE_STATIC_DOMAIN(
    HaloError,
    ::skl::epcd::make_skl_domain(HALO_MODULE_ID, 0X0001),
    "HALO",
    HALO_ERROR_LIST);

static_assert(::skl::epcd::domain_module(HaloError_domain.descriptor.domain) == HALO_MODULE_ID);

}  // namespace skl::halo

#undef HALO_ERROR_LIST
