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
#include "SKL/HALO/Plugin/Plugin.h"

module skl.halo.plugin;
import std.compat;
import skl.halo;
import skl.abix.plugin;
import :host;

namespace skl::halo::plugin {
namespace {

using skl::epcd::Error;
using skl::epcd::Status;

Status plugin_error(HaloPluginError code) noexcept { return Status{make_error(code)}; }

Status from_halo_status(halo_status status) noexcept {
    if (halo_status_ok(status)) return Status::success();
    if (status.domain == 0 || status.value == 0) return plugin_error(HaloPluginError::init_failed);
    return Status{
        Error{status.domain, status.value}
    };
}

bool has_halo_capability(const skl::abix::plugin::GraphNodeState &node) noexcept {
    const auto *manifest = node.manifest;
    if (manifest == nullptr) return false;
    for (uint32_t i = 0; i < manifest->capability_count; ++i) {
        const auto &cap = manifest->capabilities[i];
        if (cap.interface_id.lo == HALO_PLUGIN_CAPABILITY_ID_LO
            && cap.interface_id.hi == HALO_PLUGIN_CAPABILITY_ID_HI) {
            return true;
        }
    }
    return false;
}

struct ExtensionInfo {
    uint32_t mode_flags = HALO_PLUGIN_MODE_HOST_LOGGER;
};

Status inspect_manifest(const skl::abix::plugin::GraphNodeState &node, ExtensionInfo &out) noexcept {
    const auto *manifest = node.manifest;
    if (manifest == nullptr) return plugin_error(HaloPluginError::capability_missing);
    bool capability_found = false;
    bool version_ok = false;
    for (uint32_t i = 0; i < manifest->capability_count; ++i) {
        const auto &cap = manifest->capabilities[i];
        if (cap.interface_id.lo != HALO_PLUGIN_CAPABILITY_ID_LO
            || cap.interface_id.hi != HALO_PLUGIN_CAPABILITY_ID_HI) {
            continue;
        }
        capability_found = true;
        if (cap.interface_version == HALO_PLUGIN_API_VERSION) version_ok = true;
    }
    if (!capability_found) return plugin_error(HaloPluginError::capability_missing);
    if (!version_ok) return plugin_error(HaloPluginError::capability_version_mismatch);

    out = {};
    if (manifest->extension_count == 0) return Status::success();
    if (manifest->extensions == nullptr) return plugin_error(HaloPluginError::extension_invalid);
    const auto *extensions = static_cast<const halo_plugin_extension *>(manifest->extensions);
    bool found = false;
    constexpr uint32_t known_modes = HALO_PLUGIN_MODE_SELF_LOG
                                   | HALO_PLUGIN_MODE_HOST_LOGGER
                                   | HALO_PLUGIN_MODE_BRIDGE
                                   | HALO_PLUGIN_MODE_SINK
                                   | HALO_PLUGIN_MODE_FILTER;
    for (uint32_t i = 0; i < manifest->extension_count; ++i) {
        const auto &extension = extensions[i];
        if (extension.kind != HALO_PLUGIN_EXTENSION_KIND) continue;
        if (extension.abi_version != HALO_PLUGIN_API_VERSION
            || extension.struct_size < sizeof(halo_plugin_extension)
            || extension.reserved != 0
            || (extension.mode_flags & ~known_modes) != 0
            || (extension.self_log_root.size != 0 && extension.self_log_root.data == nullptr)
            || extension.self_log_root.size > HALO_MAX_STRING_BYTES) {
            return plugin_error(HaloPluginError::extension_invalid);
        }
        out.mode_flags = extension.mode_flags;
        found = true;
        break;
    }
    if (!found) return plugin_error(HaloPluginError::extension_invalid);
    return Status::success();
}

Status make_host_api(halo_runtime *runtime, halo_host_api &api) noexcept {
    if (runtime == nullptr) return plugin_error(HaloPluginError::invalid_argument);
    const auto status = halo_host_api_init(runtime, &api);
    if (!halo_status_ok(status)) return from_halo_status(status);
    if (api.abi_version != HALO_CAPI_ABI_VERSION || api.struct_size < sizeof(halo_host_api)) {
        return plugin_error(HaloPluginError::abi_mismatch);
    }
    return Status::success();
}

}   // namespace

struct Host::Impl {
    struct Record {
        AttachedPlugin info;
        std::shared_ptr<skl::abix::plugin::GraphNodeState> state;
        halo_plugin_retire_fn retire = nullptr;
    };

    halo_runtime *runtime = nullptr;
    std::chrono::milliseconds flush_timeout{1'000};
    mutable std::mutex mutex;
    std::uint64_t next_owner = 1;
    std::unordered_map<std::string, Record> records;

    Status attach_node_locked(
        const std::shared_ptr<skl::abix::plugin::GraphNodeState> &node_ptr, AttachedPlugin *out_info) noexcept {
        if (runtime == nullptr) return plugin_error(HaloPluginError::invalid_argument);
        if (!node_ptr) return plugin_error(HaloPluginError::invalid_argument);
        const auto &node = *node_ptr;
        const auto *manifest = node.manifest;
        if (manifest == nullptr || manifest->name == nullptr) {
            return plugin_error(HaloPluginError::capability_missing);
        }
        std::string name{manifest->name};
        auto existing = records.find(name);
        if (existing != records.end()) {
            if (existing->second.state.get() == node_ptr.get()) {
                if (out_info != nullptr) *out_info = existing->second.info;
                return Status::success();
            }
            auto retired = retire_locked(name);
            if (!retired.ok()) return retired;
        }

        ExtensionInfo extension;
        const auto inspected = inspect_manifest(node, extension);
        if (!inspected.ok()) return inspected;

        void *symbol = node.symbol(HALO_PLUGIN_INIT_SYMBOL);
        if (symbol == nullptr) return plugin_error(HaloPluginError::init_symbol_missing);
        const auto init = reinterpret_cast<halo_plugin_init_fn>(symbol);
        void *retire_symbol = node.symbol(HALO_PLUGIN_RETIRE_SYMBOL);
        const auto retire = reinterpret_cast<halo_plugin_retire_fn>(retire_symbol);

        halo_host_api api{};
        const auto api_status = make_host_api(runtime, api);
        if (!api_status.ok()) return api_status;

        const auto owner = next_owner++;
        halo_status init_status{};
        try {
            init_status = init(&api, owner, HALO_PLUGIN_API_VERSION);
        } catch (...) {
            init_status = halo_status{HALO_ERROR_DOMAIN_ID, HALO_ERROR_INTERNAL, 0};
        }
        if (!halo_status_ok(init_status)) {
            (void)halo_invalidate_owner(runtime, owner);
            return from_halo_status(init_status);
        }

        Record record;
        record.info.name = name;
        record.info.generation = node.generation;
        record.info.owner = owner;
        record.info.mode_flags = extension.mode_flags;
        record.state = node_ptr;
        record.retire = retire;
        if (out_info != nullptr) *out_info = record.info;
        records.emplace(name, std::move(record));
        return Status::success();
    }

    Status retire_locked(std::string_view name) noexcept {
        auto found = records.find(std::string{name});
        if (found == records.end()) return plugin_error(HaloPluginError::not_attached);
        auto record = found->second;

        Status first_error = Status::success();
        halo_host_api api{};
        if (record.retire != nullptr) {
            const auto api_status = make_host_api(runtime, api);
            if (!api_status.ok()) {
                first_error = api_status;
            } else {
                halo_status retire_status{};
                try {
                    retire_status = record.retire(&api, record.info.owner, HALO_PLUGIN_API_VERSION);
                } catch (...) {
                    retire_status = halo_status{HALO_ERROR_DOMAIN_ID, HALO_ERROR_INTERNAL, 0};
                }
                if (!halo_status_ok(retire_status)) {
                    first_error = Status{
                        Error{retire_status.domain, retire_status.value}
                    };
                }
            }
        }

        const auto flush_status = halo_runtime_flush_all(runtime, static_cast<uint32_t>(flush_timeout.count()));
        if (!halo_status_ok(flush_status) && first_error.ok()) {
            first_error = from_halo_status(flush_status);
        }
        const auto invalidate_status = halo_invalidate_owner(runtime, record.info.owner);
        if (!halo_status_ok(invalidate_status)) {
            return from_halo_status(invalidate_status);
        }
        records.erase(found);
        return first_error;
    }

    Status reconcile_locked(const std::shared_ptr<const skl::abix::plugin::GraphSnapshot> &next) noexcept {
        if (runtime == nullptr) return plugin_error(HaloPluginError::invalid_argument);
        std::unordered_map<std::string, const skl::abix::plugin::GraphNode *> next_nodes;
        if (next != nullptr) {
            for (const auto &node : next->nodes) {
                if (node.state == nullptr || node.state->manifest == nullptr || node.state->manifest->name == nullptr) {
                    continue;
                }
                next_nodes.try_emplace(node.state->manifest->name, &node);
            }
        }

        std::vector<Record> retired_backups;
        std::vector<std::string> to_retire;
        for (const auto &[name, record] : records) {
            auto next_it = next_nodes.find(name);
            const bool kept = next_it != next_nodes.end() && next_it->second->state.get() == record.state.get();
            if (!kept) to_retire.push_back(name);
        }
        for (const auto &name : to_retire) {
            auto it = records.find(name);
            if (it == records.end()) continue;
            auto backup = it->second;
            const auto status = retire_locked(name);
            if (!status.ok()) {
                // Restore records already retired on this reconcile.
                for (const auto &restored : retired_backups) {
                    try {
                        (void)attach_node_locked(restored.state, nullptr);
                    } catch (...) {}
                }
                return status;
            }
            retired_backups.push_back(std::move(backup));
        }

        std::vector<std::string> newly_attached;
        for (const auto &[name, node_ptr] : next_nodes) {
            const auto &node = *node_ptr;
            if (node.state == nullptr || !has_halo_capability(*node.state)) continue;
            auto existing = records.find(name);
            if (existing != records.end() && existing->second.state.get() == node.state.get()) continue;
            const auto status = attach_node_locked(node.state, nullptr);
            if (!status.ok()) {
                for (const auto &attached_name : newly_attached) {
                    (void)retire_locked(attached_name);
                }
                for (const auto &backup : retired_backups) {
                    try {
                        (void)attach_node_locked(backup.state, nullptr);
                    } catch (...) {}
                }
                return status;
            }
            newly_attached.push_back(name);
        }
        return Status::success();
    }
};

Host::Host(halo_runtime *runtime, std::chrono::milliseconds flush_timeout)
    : impl_(std::make_unique<Impl>()) {
    impl_->runtime = runtime;
    impl_->flush_timeout = flush_timeout;
}

Host::~Host() {
    if (!impl_) return;
    try {
        std::lock_guard<std::mutex> lock{impl_->mutex};
        std::vector<std::string> names;
        names.reserve(impl_->records.size());
        for (const auto &[name, record] : impl_->records) {
            (void)record;
            names.push_back(name);
        }
        for (const auto &name : names)
            (void)impl_->retire_locked(name);
    } catch (...) {}
}

Host::Host(Host &&) noexcept = default;
Host &Host::operator=(Host &&) noexcept = default;

bool Host::declares_halo(const skl::abix::plugin::GraphNodeState &node) noexcept { return has_halo_capability(node); }

Status Host::attach(const std::shared_ptr<skl::abix::plugin::GraphNodeState> &node, AttachedPlugin *out) {
    if (!impl_) return plugin_error(HaloPluginError::invalid_argument);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    return impl_->attach_node_locked(node, out);
}

Status Host::retire(std::string_view name) {
    if (!impl_) return plugin_error(HaloPluginError::invalid_argument);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    return impl_->retire_locked(name);
}

Status Host::reconcile(const std::shared_ptr<const skl::abix::plugin::GraphSnapshot> &previous,
    const std::shared_ptr<const skl::abix::plugin::GraphSnapshot> &next) {
    (void)previous;
    if (!impl_) return plugin_error(HaloPluginError::invalid_argument);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    return impl_->reconcile_locked(next);
}

Status Host::attach_snapshot(const std::shared_ptr<const skl::abix::plugin::GraphSnapshot> &snapshot) {
    return reconcile(nullptr, snapshot);
}

std::optional<std::uint64_t> Host::owner_of(std::string_view name) const noexcept {
    if (!impl_) return std::nullopt;
    std::lock_guard<std::mutex> lock{impl_->mutex};
    auto found = impl_->records.find(std::string{name});
    if (found == impl_->records.end()) return std::nullopt;
    return found->second.info.owner;
}

std::vector<AttachedPlugin> Host::attached() const {
    std::vector<AttachedPlugin> result;
    if (!impl_) return result;
    std::lock_guard<std::mutex> lock{impl_->mutex};
    result.reserve(impl_->records.size());
    for (const auto &[name, record] : impl_->records) {
        (void)name;
        result.push_back(record.info);
    }
    return result;
}

}   // namespace skl::halo::plugin
