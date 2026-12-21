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

#include <chrono>
#include <cstdio>

import std.compat;
import skl.abix.utils;
import skl.halo.plugin;
import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using namespace mcpplibs::mtest;

// ABIX LogRecord/LogState bridge overhead versus a direct preformatted C ABI
// call on the same HALO logger (null sink).

namespace {

#define VIEW(text) ((halo_string_view){(text), sizeof(text) - 1U})

void require_ok(halo_status status) {
    if (!halo_status_ok(status)) std::abort();
}

Bench bench_halo_abix_bridge{
    "bench.halo.abix_bridge", [] {
        halo_config config{};
        config.abi_version = HALO_CAPI_ABI_VERSION;
        config.struct_size = sizeof(config);
        config.backend_thread_name = VIEW("HALO_BRIDGE_BENCH");
        config.emergency_enabled = 0;

        halo_runtime *runtime = nullptr;
        require_ok(halo_runtime_create(&config, &runtime));
        require_ok(halo_runtime_start(runtime));

        halo_sink_desc sink{};
        sink.abi_version = HALO_CAPI_ABI_VERSION;
        sink.struct_size = sizeof(sink);
        sink.kind = HALO_SINK_NULL;
        sink.name = VIEW("bench_null");
        sink.min_level = HALO_LEVEL_TRACE;
        halo_sink_id sink_id = 0;
        require_ok(halo_register_sink(runtime, &sink, &sink_id));

        halo_string_view names[] = {VIEW("bench_null")};
        halo_logger_desc logger_desc{};
        logger_desc.abi_version = HALO_CAPI_ABI_VERSION;
        logger_desc.struct_size = sizeof(logger_desc);
        logger_desc.name = VIEW("bench.bridge");
        logger_desc.sink_names = names;
        logger_desc.sink_count = 1;
        logger_desc.level = HALO_LEVEL_TRACE;
        halo_logger_id logger = 0;
        require_ok(halo_register_logger(runtime, &logger_desc, &logger));

        skl::abix::utils::LogState state;
        if (!skl::halo::plugin::attach_abix_log_state(
                state, runtime, logger, "bench", skl::abix::utils::LogLevel::DEBUG)
                .ok()) {
            std::abort();
        }

        auto options = bench::options{.samples = 20, .warmup = 2, .sample_time = std::chrono::milliseconds{20}};
        bench::measure(
            "BM_Halo_ABIXBridge_Log",
            [&] { skl::abix::utils::log(state, skl::abix::utils::LogLevel::INFO, "iteration %d %s", 42, "value"); },
            options);
        bench::measure(
            "BM_Halo_CAPI_LogPreformatted_SameLogger",
            [&] {
                const auto status =
                    halo_log_preformatted(runtime, logger, HALO_LEVEL_INFO, VIEW("bench"), VIEW("iteration 42 value"));
                bench::keep(status);
            },
            options);

        if (!skl::halo::plugin::detach_abix_log_state(state).ok()) std::abort();
        require_ok(halo_runtime_flush_all(runtime, 5'000));
        require_ok(halo_runtime_shutdown(runtime, 5'000));
        halo_runtime_destroy(runtime);
    }};

}   // namespace
