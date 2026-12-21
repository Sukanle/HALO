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
#include "SKL/HALO/CABI/Halo.h"
#include "SKL/HALO/Plugin/Plugin.h"

export module skl.halo.plugin:host;

import std.compat;
import skl.halo;
import skl.abix.plugin;

#define HALO_PLUGIN_ERROR_LIST(X)                                                                          \
    X(capability_missing, 1, "Plugin does not declare the HALO logging capability",                        \
      ::skl::epcd::GenericCondition::not_supported)                                                        \
    X(capability_version_mismatch, 2, "Plugin HALO capability version is not supported",                   \
      ::skl::epcd::GenericCondition::invalid_argument)                                                     \
    X(extension_invalid, 3, "Plugin HALO extension declaration is invalid",                               \
      ::skl::epcd::GenericCondition::invalid_argument)                                                     \
    X(init_symbol_missing, 4, "Plugin does not export halo_plugin_init",                                  \
      ::skl::epcd::GenericCondition::no_such_file_or_directory)                                            \
    X(init_failed, 5, "Plugin HALO initialization failed",                                                \
      ::skl::epcd::GenericCondition::io_error)                                                             \
    X(retire_failed, 6, "Plugin HALO retire failed",                                                      \
      ::skl::epcd::GenericCondition::io_error)                                                             \
    X(not_attached, 7, "Plugin is not attached to this HALO host",                                        \
      ::skl::epcd::GenericCondition::no_such_file_or_directory)                                            \
    X(conflict, 8, "Plugin name is already attached",                                                     \
      ::skl::epcd::GenericCondition::file_exists)                                                          \
    X(invalid_argument, 9, "Invalid HALO plugin adapter argument",                                        \
      ::skl::epcd::GenericCondition::invalid_argument)                                                     \
    X(timeout, 10, "Plugin flush timed out during retire",                                                \
      ::skl::epcd::GenericCondition::timed_out)                                                            \
    X(abi_mismatch, 11, "Plugin ABI or extension version mismatch",                                       \
      ::skl::epcd::GenericCondition::invalid_argument)                                                     \
    X(bridge_conflict, 12, "ABIX log bridge is already attached to a different HALO logger",               \
      ::skl::epcd::GenericCondition::file_exists)                                                          \
    X(bridge_not_attached, 13, "ABIX log state does not have a HALO bridge attached",                      \
      ::skl::epcd::GenericCondition::no_such_file_or_directory)                                            \
    X(internal_error, 14, "Internal HALO plugin adapter failure",                                         \
      ::skl::epcd::GenericCondition::unknown)

export namespace skl::halo::plugin {

EPCD_DEFINE_STATIC_DOMAIN(
    HaloPluginError,
    ::skl::epcd::make_skl_domain(0x004, 0x0002),
    "HALO.PLUGIN",
    HALO_PLUGIN_ERROR_LIST);

struct AttachedPlugin {
    std::string name;
    std::uint64_t generation = 0;
    std::uint64_t owner = 0;
    std::uint32_t mode_flags = 0;
};

class Host {
public:
    explicit Host(halo_runtime *runtime, std::chrono::milliseconds flush_timeout = std::chrono::milliseconds{1000});
    ~Host();

    Host(const Host &) = delete;
    Host &operator=(const Host &) = delete;
    Host(Host &&) noexcept;
    Host &operator=(Host &&) noexcept;

    [[nodiscard]] static bool declares_halo(const skl::abix::plugin::GraphNodeState &node) noexcept;

    [[nodiscard]] skl::epcd::Status attach(const std::shared_ptr<skl::abix::plugin::GraphNodeState> &node,
                                           AttachedPlugin *out = nullptr);
    [[nodiscard]] skl::epcd::Status retire(std::string_view name);
    [[nodiscard]] skl::epcd::Status reconcile(
        std::shared_ptr<const skl::abix::plugin::GraphSnapshot> const &previous,
        std::shared_ptr<const skl::abix::plugin::GraphSnapshot> const &next);
    [[nodiscard]] skl::epcd::Status attach_snapshot(
        std::shared_ptr<const skl::abix::plugin::GraphSnapshot> const &snapshot);

    [[nodiscard]] std::optional<std::uint64_t> owner_of(std::string_view name) const noexcept;
    [[nodiscard]] std::vector<AttachedPlugin> attached() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace skl::halo::plugin

#undef HALO_PLUGIN_ERROR_LIST
