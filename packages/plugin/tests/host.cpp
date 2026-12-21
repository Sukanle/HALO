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
#include "SKL/HALO/CABI/Halo.h"
#include "SKL/HALO/Plugin/Plugin.h"
#include "SKL/ABIX/Plugin/Manifest.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#  include <mach-o/dyld.h>
#elif defined(_WIN32)
#  define NOMINMAX
#  include <windows.h>
#  undef ERROR
#endif

import std.compat;
import skl.abix.plugin;
import skl.abix.utils;
import skl.halo.plugin;
import mcpplibs.mtest;

using mcpplibs::mtest::expect;
using mcpplibs::mtest::fatal;
using mcpplibs::mtest::tag;
using mcpplibs::mtest::UTest;

namespace {

namespace fs = std::filesystem;

halo_string_view view(const std::string &text) { return halo_string_view{text.data(), text.size()}; }

std::string read_file(const std::string &path) {
    std::ifstream input{path, std::ios::binary};
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

bool contains(const std::string &text, std::string_view needle) { return text.find(needle) != std::string::npos; }

fs::path executable_path() {
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return fs::current_path();
    std::error_code error;
    auto path = fs::weakly_canonical(fs::path{buffer}, error);
    return error ? fs::path{buffer} : path;
#elif defined(_WIN32)
    std::vector<char> buffer(MAX_PATH);
    DWORD length = 0;
    for (;;) {
        length = GetModuleFileNameA(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return fs::current_path();
        if (length < buffer.size()) break;
        buffer.resize(buffer.size() * 2);
    }
    return fs::path{
        std::string{buffer.data(), length}
    };
#else
    std::error_code error;
    auto path = fs::read_symlink("/proc/self/exe", error);
    return error ? fs::current_path() : path;
#endif
}

std::string find_library(std::string_view name) {
    std::error_code error;
    fs::path directory = executable_path().parent_path();
#if defined(_WIN32)
    const std::string suffix = ".dll";
#elif defined(__APPLE__)
    const std::string suffix = ".dylib";
#else
    const std::string suffix = ".so";
#endif
    const std::string file = "lib" + std::string{name} + suffix;
    const std::string plain = std::string{name} + suffix;
    for (int depth = 0; depth < 12 && !directory.empty(); ++depth) {
        const fs::path candidates[] = {
            directory / file,
            directory / plain,
            directory / "lib" / file,
            directory / "lib" / plain,
            directory / "bin" / file,
            directory / "bin" / plain,
        };
        for (const auto &candidate : candidates) {
            if (fs::exists(candidate, error)) return candidate.string();
        }
        auto parent = directory.parent_path();
        if (parent == directory) break;
        directory = parent;
    }
    return (fs::path{"/nonexistent"} / file).string();
}

struct RuntimeGuard {
    halo_runtime *runtime = nullptr;

    RuntimeGuard() {
        std::error_code directory_error;
        fs::create_directories("/tmp/opencode", directory_error);
        halo_config config{};
        config.abi_version = HALO_CAPI_ABI_VERSION;
        config.struct_size = sizeof(config);
        config.emergency_enabled = 0;
        if (!halo_status_ok(halo_runtime_create(&config, &runtime)) || runtime == nullptr) runtime = nullptr;
    }
    ~RuntimeGuard() {
        if (runtime != nullptr) {
            (void)halo_runtime_shutdown(runtime, 2'000);
            halo_runtime_destroy(runtime);
        }
    }
    RuntimeGuard(const RuntimeGuard &) = delete;
    RuntimeGuard &operator=(const RuntimeGuard &) = delete;
};

// Static plugin used to prove static and dynamic load paths share the same
// HALO binding/ownership behavior.
static halo_logger_id g_static_logger = 0;

halo_status static_plugin_init(const halo_host_api *api, uint64_t owner, uint32_t abi_version) {
    if (api == nullptr || abi_version != HALO_PLUGIN_API_VERSION) {
        return halo_status{HALO_ERROR_DOMAIN_ID, HALO_ERROR_INVALID_ARGUMENT, 0};
    }
    halo_sink_desc sink{};
    sink.abi_version = HALO_CAPI_ABI_VERSION;
    sink.struct_size = sizeof(sink);
    sink.kind = HALO_SINK_FILE;
    sink.flags = HALO_SINK_FLAG_TRUNCATE;
    const std::string sink_name = "static_file";
    const std::string path = "/tmp/opencode/halo_plugin_static.log";
    sink.name = view(sink_name);
    sink.path = view(path);
    sink.owner = owner;
    sink.min_level = HALO_LEVEL_TRACE;
    halo_sink_id sink_id = 0;
    auto status = api->register_sink(api->runtime, &sink, &sink_id);
    if (!halo_status_ok(status)) return status;

    halo_string_view names[] = {view(sink_name)};
    const std::string logger_name = "plugin.static";
    halo_logger_desc logger{};
    logger.abi_version = HALO_CAPI_ABI_VERSION;
    logger.struct_size = sizeof(logger);
    logger.name = view(logger_name);
    logger.sink_names = names;
    logger.sink_count = 1;
    logger.level = HALO_LEVEL_TRACE;
    logger.owner = owner;
    status = api->register_logger(api->runtime, &logger, &g_static_logger);
    if (!halo_status_ok(status)) return status;
    const std::string tags = "static";
    const std::string msg = "static init";
    return api->log(api->runtime, g_static_logger, HALO_LEVEL_INFO, view(tags), view(msg), nullptr, 0);
}

halo_logger_id static_logger_id() { return g_static_logger; }

}   // namespace

UTest case_dynamic_attach_retire{
    "halo.plugin.dynamic.attach_retire", tag{"[halo][plugin]"}, [] {
        std::remove("/tmp/opencode/halo_plugin_alpha.log");
        std::remove("/tmp/opencode/halo_plugin_beta.log");

        RuntimeGuard guard;
        expect(fatal(guard.runtime != nullptr));
        expect(fatal(halo_status_ok(halo_runtime_start(guard.runtime))));

        skl::abix::plugin::PluginGraph graph;
        skl::abix::plugin::GraphRequest request;
        request.roots = {"halo_alpha", "halo_beta"};
        expect(fatal(graph.load(request, {find_library("halo_plugin_a"), find_library("halo_plugin_b")}).ok()));

        skl::halo::plugin::Host host(guard.runtime);
        expect(fatal(host.attach_snapshot(graph.snapshot()).ok()));
        expect(fatal(host.attached().size() == 2));
        expect(fatal(host.owner_of("halo_alpha").has_value()));
        expect(fatal(host.owner_of("halo_beta").has_value()));
        expect(fatal(host.owner_of("halo_alpha") != host.owner_of("halo_beta")));

        auto alpha = graph.node("halo_alpha");
        auto beta = graph.node("halo_beta");
        expect(fatal(alpha != nullptr && beta != nullptr));

        auto *alpha_logger_fn = reinterpret_cast<halo_logger_id (*)()>(alpha->symbol("halo_plugin_a_logger_id"));
        auto *beta_logger_fn = reinterpret_cast<halo_logger_id (*)()>(beta->symbol("halo_plugin_beta_logger_id"));
        auto *beta_count_fn = reinterpret_cast<int (*)()>(beta->symbol("halo_plugin_beta_count"));
        auto *beta_filter_fn = reinterpret_cast<int (*)()>(beta->symbol("halo_plugin_beta_filter_count"));
        expect(fatal(alpha_logger_fn != nullptr
                     && beta_logger_fn != nullptr
                     && beta_count_fn != nullptr
                     && beta_filter_fn != nullptr));
        const halo_logger_id alpha_logger = alpha_logger_fn();
        const halo_logger_id beta_logger = beta_logger_fn();
        expect(fatal(alpha_logger != 0 && beta_logger != 0));

        const std::string tag_alpha = "alpha";
        const std::string extra = "alpha extra";
        expect(fatal(halo_status_ok(
            halo_log(guard.runtime, alpha_logger, HALO_LEVEL_INFO, view(tag_alpha), view(extra), nullptr, 0))));
        const std::string tag_beta = "beta";
        const std::string beta_extra = "beta extra";
        expect(fatal(halo_status_ok(
            halo_log(guard.runtime, beta_logger, HALO_LEVEL_INFO, view(tag_beta), view(beta_extra), nullptr, 0))));
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));

        expect(fatal(contains(read_file("/tmp/opencode/halo_plugin_alpha.log"), "alpha init")));
        expect(fatal(contains(read_file("/tmp/opencode/halo_plugin_alpha.log"), "alpha extra")));
        expect(fatal(contains(read_file("/tmp/opencode/halo_plugin_beta.log"), "beta init")));
        expect(fatal(contains(read_file("/tmp/opencode/halo_plugin_beta.log"), "beta extra")));
        const int count_before_retire = beta_count_fn();
        expect(fatal(count_before_retire >= 2));
        expect(fatal(beta_filter_fn() >= 2));

        // Duplicate registration against a plugin-owned logger returns conflict.
        halo_string_view conflict_names[] = {
            {"alpha_file", 10}
        };
        halo_logger_desc conflict_logger{};
        conflict_logger.abi_version = HALO_CAPI_ABI_VERSION;
        conflict_logger.struct_size = sizeof(conflict_logger);
        const std::string conflict_name = "plugin.alpha";
        conflict_logger.name = view(conflict_name);
        conflict_logger.sink_names = conflict_names;
        conflict_logger.sink_count = 1;
        conflict_logger.level = HALO_LEVEL_INFO;
        halo_logger_id duplicate_id = 0;
        const auto duplicate = halo_register_logger(guard.runtime, &conflict_logger, &duplicate_id);
        expect(fatal(!halo_status_ok(duplicate)));
        expect(fatal(duplicate.domain == HALO_ERROR_DOMAIN_ID && duplicate.value == HALO_ERROR_CONFLICT));

        // Callback filter drops matching output; the callback count reflects it.
        const int filters_before = beta_filter_fn();
        const std::string blocked_tags = "beta";
        const std::string blocked = "blocked sentence";
        expect(fatal(halo_status_ok(
            halo_log(guard.runtime, beta_logger, HALO_LEVEL_INFO, view(blocked_tags), view(blocked), nullptr, 0))));
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));
        expect(fatal(beta_count_fn() == count_before_retire));
        expect(fatal(beta_filter_fn() > filters_before));
        expect(fatal(!contains(read_file("/tmp/opencode/halo_plugin_beta.log"), "blocked sentence")));

        expect(fatal(host.retire("halo_beta").ok()));
        expect(fatal(!host.owner_of("halo_beta").has_value()));
        auto stale =
            halo_log(guard.runtime, beta_logger, HALO_LEVEL_INFO, view(tag_beta), view(beta_extra), nullptr, 0);
        expect(fatal(!halo_status_ok(stale)));
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));
        expect(fatal(beta_count_fn() == count_before_retire));
        expect(fatal(host.attached().size() == 1));

        const auto missing = host.retire("halo_beta");
        expect(fatal(!missing.ok()));
        expect(fatal(missing.error().domain == skl::halo::plugin::HaloPluginError_domain.descriptor.domain));

        expect(fatal(host.retire("halo_alpha").ok()));
        expect(fatal(host.attached().empty()));
    }};

UTest case_reconcile_reload{
    "halo.plugin.reconcile.reload", tag{"[halo][plugin]"}, [] {
        std::remove("/tmp/opencode/halo_plugin_alpha.log");
        std::remove("/tmp/opencode/halo_plugin_alpha2.log");

        RuntimeGuard guard;
        expect(fatal(guard.runtime != nullptr));
        expect(fatal(halo_status_ok(halo_runtime_start(guard.runtime))));

        skl::abix::plugin::PluginGraph first;
        skl::abix::plugin::GraphRequest request;
        request.roots = {"halo_alpha"};
        expect(fatal(first.load(request, {find_library("halo_plugin_a")}).ok()));

        skl::halo::plugin::Host host(guard.runtime);
        const auto first_snapshot = first.snapshot();
        expect(fatal(host.attach_snapshot(first_snapshot).ok()));
        const auto first_owner = host.owner_of("halo_alpha");
        expect(fatal(first_owner.has_value()));
        auto old_alpha = first.node("halo_alpha");
        expect(fatal(old_alpha != nullptr));
        auto *logger_fn = reinterpret_cast<halo_logger_id (*)()>(old_alpha->symbol("halo_plugin_a_logger_id"));
        auto *retired_fn = reinterpret_cast<int (*)()>(old_alpha->symbol("halo_plugin_a_retired"));
        expect(fatal(logger_fn != nullptr && retired_fn != nullptr));
        const halo_logger_id old_logger = logger_fn();
        expect(fatal(retired_fn() == 0));
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));
        expect(fatal(contains(read_file("/tmp/opencode/halo_plugin_alpha.log"), "alpha init")));

        skl::abix::plugin::PluginGraph second;
        expect(fatal(second.load(request, {find_library("halo_plugin_a2")}).ok()));
        const auto second_snapshot = second.snapshot();

        std::atomic<bool> stop_logging{false};
        std::jthread logging_thread([&] {
            const std::string loop_tags = "loop";
            const std::string loop_msg = "reload race";
            while (!stop_logging.load(std::memory_order_acquire)) {
                (void)halo_log(guard.runtime, old_logger, HALO_LEVEL_INFO, view(loop_tags), view(loop_msg), nullptr, 0);
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
        expect(fatal(host.reconcile(first_snapshot, second_snapshot).ok()));
        stop_logging.store(true, std::memory_order_release);
        logging_thread.join();
        expect(fatal(retired_fn() == 1));
        const auto second_owner = host.owner_of("halo_alpha");
        expect(fatal(second_owner.has_value()));
        expect(fatal(second_owner != first_owner));

        const std::string tag = "reload";
        const std::string stale_msg = "old logger";
        const auto stale_status =
            halo_log(guard.runtime, old_logger, HALO_LEVEL_INFO, view(tag), view(stale_msg), nullptr, 0);
        expect(fatal(!halo_status_ok(stale_status)));
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));
        expect(fatal(contains(read_file("/tmp/opencode/halo_plugin_alpha2.log"), "alpha v2 init")));
        // A saved error identity remains safe to hold after the plugin retires.
        expect(fatal(stale_status.domain == HALO_ERROR_DOMAIN_ID && stale_status.value != 0));
    }};

UTest case_abix_log_state_bridge{
    "halo.plugin.abix_log_bridge", tag{"[halo][plugin][bridge]"}, [] {
        const auto log_path = std::string{"/tmp/opencode/halo_abix_bridge.log"};
        std::remove(log_path.c_str());
        RuntimeGuard guard;
        expect(fatal(guard.runtime != nullptr));
        expect(fatal(halo_status_ok(halo_runtime_start(guard.runtime))));

        halo_sink_desc sink{};
        sink.abi_version = HALO_CAPI_ABI_VERSION;
        sink.struct_size = sizeof(sink);
        sink.kind = HALO_SINK_FILE;
        sink.flags = HALO_SINK_FLAG_TRUNCATE;
        sink.name = halo_string_view{"abix_file", 9};
        sink.path = halo_string_view{log_path.data(), log_path.size()};
        sink.min_level = HALO_LEVEL_TRACE;
        halo_sink_id sink_id = 0;
        expect(fatal(halo_status_ok(halo_register_sink(guard.runtime, &sink, &sink_id))));

        halo_string_view names[] = {
            {"abix_file", 9}
        };
        halo_logger_desc logger{};
        logger.abi_version = HALO_CAPI_ABI_VERSION;
        logger.struct_size = sizeof(logger);
        logger.name = halo_string_view{"abix.bridge", 11};
        logger.sink_names = names;
        logger.sink_count = 1;
        logger.level = HALO_LEVEL_TRACE;
        halo_logger_id logger_id = 0;
        expect(fatal(halo_status_ok(halo_register_logger(guard.runtime, &logger, &logger_id))));

        skl::abix::utils::LogState state;
        const std::string tags = "abix-tag";
        const auto attached = skl::halo::plugin::attach_abix_log_state(
            state, guard.runtime, logger_id, tags, skl::abix::utils::LogLevel::WARN);
        expect(fatal(attached.ok()));

        skl::abix::utils::log(state, skl::abix::utils::LogLevel::INFO, "filtered %d", 1);
        skl::abix::utils::log(state, skl::abix::utils::LogLevel::ERROR, "abix error %d", 42);
        const std::string long_message(1'200, 'x');
        skl::abix::utils::log(state, skl::abix::utils::LogLevel::ERROR, "%s", long_message.c_str());
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));

        auto text = read_file(log_path);
        expect(fatal(contains(text, "abix error 42")));
        expect(fatal(!contains(text, "filtered 1")));
        expect(fatal(contains(text, "[truncated]")));

        expect(fatal(skl::halo::plugin::detach_abix_log_state(state).ok()));
        skl::abix::utils::log(state, skl::abix::utils::LogLevel::ERROR, "after detach %d", 7);
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));
        expect(fatal(!contains(read_file(log_path), "after detach")));

        const auto second_detach = skl::halo::plugin::detach_abix_log_state(state);
        expect(fatal(!second_detach.ok()));
        expect(fatal(second_detach.error().domain == skl::halo::plugin::HaloPluginError_domain.descriptor.domain));

        // The explicit default state overload is also wired (per-DSO state is the caller's choice).
        expect(fatal(skl::halo::plugin::attach_default_abix_log_state(
            guard.runtime, logger_id, tags, skl::abix::utils::LogLevel::ERROR)
                .ok()));
        skl::abix::utils::log(skl::abix::utils::LogLevel::ERROR, "default state %d", 8);
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));
        expect(fatal(contains(read_file(log_path), "default state 8")));
        expect(fatal(skl::halo::plugin::detach_default_abix_log_state().ok()));
    }};

UTest case_static_plugin{
    "halo.plugin.static", tag{"[halo][plugin]"}, [] {
        std::remove("/tmp/opencode/halo_plugin_static.log");
        RuntimeGuard guard;
        expect(fatal(guard.runtime != nullptr));
        expect(fatal(halo_status_ok(halo_runtime_start(guard.runtime))));

        static const abix_plugin_capability capabilities[] = {
            {HALO_PLUGIN_CAPABILITY_ID_LO, HALO_PLUGIN_CAPABILITY_ID_HI, HALO_PLUGIN_API_VERSION, 0},
        };
        static const abix_plugin_manifest manifest{
            ABIX_PLUGIN_MANIFEST_VERSION,
            0,
            "halo_static",
            {1, 0, 0, 0},
            nullptr,
            0,
            1,
            capabilities,
            nullptr,
            0,
            0,
        };
        static const skl::abix::plugin::StaticSymbol symbols[] = {
            {"halo_plugin_init", reinterpret_cast<std::uintptr_t>(&static_plugin_init)},
        };
        static const skl::abix::plugin::StaticModule module{"halo_static", nullptr, nullptr, symbols, 1};
        auto state = std::make_shared<skl::abix::plugin::GraphNodeState>();
        state->name = "halo_static";
        state->manifest = &manifest;
        state->static_module = &module;
        state->generation = 1;

        skl::halo::plugin::Host host(guard.runtime);
        const auto status = host.attach(state);
        expect(fatal(status.ok()));
        expect(fatal(host.owner_of("halo_static").has_value()));
        expect(fatal(halo_status_ok(halo_runtime_flush_all(guard.runtime, 2'000))));
        expect(fatal(contains(read_file("/tmp/opencode/halo_plugin_static.log"), "static init")));

        expect(fatal(host.retire("halo_static").ok()));
        const std::string tag = "static";
        const std::string msg = "after retire";
        expect(fatal(!halo_status_ok(
            halo_log(guard.runtime, static_logger_id(), HALO_LEVEL_INFO, view(tag), view(msg), nullptr, 0))));
    }};
