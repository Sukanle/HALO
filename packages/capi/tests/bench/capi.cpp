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
import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using namespace mcpplibs::mtest;

// Stable C ABI / host function table caller hot-path benchmarks (null sink).

namespace {

#define VIEW(text) ((halo_string_view){(text), sizeof(text) - 1U})

void require_ok(halo_status status) {
    if (!halo_status_ok(status)) std::abort();
}

Bench bench_halo_capi{
    "bench.halo.capi", [] {
        halo_config config{};
        config.abi_version = HALO_CAPI_ABI_VERSION;
        config.struct_size = sizeof(config);
        config.backend_thread_name = VIEW("HALO_CAPI_BENCH");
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
        auto make_logger = [&](halo_string_view name, uint8_t level) {
            halo_logger_desc desc{};
            desc.abi_version = HALO_CAPI_ABI_VERSION;
            desc.struct_size = sizeof(desc);
            desc.name = name;
            desc.sink_names = names;
            desc.sink_count = 1;
            desc.level = level;
            halo_logger_id id = 0;
            require_ok(halo_register_logger(runtime, &desc, &id));
            return id;
        };
        const auto logger = make_logger(VIEW("bench.capi"), HALO_LEVEL_TRACE);
        const auto disabled = make_logger(VIEW("bench.capi.disabled"), HALO_LEVEL_OFF);

        halo_host_api api{};
        require_ok(halo_host_api_init(runtime, &api));

        halo_arg args[2]{};
        args[0].kind = HALO_ARG_INT64;
        args[0].value.int64_value = 42;
        args[1].kind = HALO_ARG_STRING;
        args[1].value.string_value = VIEW("value");

        auto options = bench::options{.samples = 20, .warmup = 2, .sample_time = std::chrono::milliseconds{20}};
        bench::measure(
            "BM_Halo_CAPI_LogFormatted",
            [&] {
                const auto status =
                    api.log(runtime, logger, HALO_LEVEL_INFO, VIEW("bench"), VIEW("iteration {} {}"), args, 2);
                bench::keep(status);
            },
            options);
        bench::measure(
            "BM_Halo_CAPI_LogPreformatted",
            [&] {
                const auto status =
                    api.log_preformatted(runtime, logger, HALO_LEVEL_INFO, VIEW("bench"), VIEW("iteration 42 value"));
                bench::keep(status);
            },
            options);
        bench::measure(
            "BM_Halo_CAPI_LogDisabled",
            [&] {
                const auto status =
                    api.log(runtime, disabled, HALO_LEVEL_INFO, VIEW("bench"), VIEW("iteration {} {}"), args, 2);
                bench::keep(status);
            },
            options);

        require_ok(halo_runtime_flush_all(runtime, 5'000));
        require_ok(halo_runtime_shutdown(runtime, 5'000));
        halo_runtime_destroy(runtime);
    }};

}   // namespace
