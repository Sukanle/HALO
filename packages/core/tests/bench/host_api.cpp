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
#include <chrono>

import std.compat;
import skl.halo;
import skl.halo.host;
import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using namespace mcpplibs::mtest;

// Host-side C++ API microbenchmarks: caller hot path with a null sink under
// the same bounded-dropping Quill frontend options used by HALO.

namespace {

using namespace skl::halo;

Bench bench_halo_host_api{
    "bench.halo.host_api", [] {
        Config config;
        config.backend_thread_name = "HALO_BENCH";
        config.emergency_enabled = false;

        auto created = Runtime::create(std::move(config));
        if (!created) std::abort();
        auto runtime = std::move(created).value();
        if (!runtime->start().ok()) std::abort();

        SinkDesc sink_desc;
        sink_desc.name = "bench_null";
        sink_desc.kind = SinkDesc::Kind::null_sink;
        sink_desc.min_level = Level::trace;
        auto sink = runtime->create_sink(std::move(sink_desc));
        if (!sink) std::abort();

        auto make_logger = [&](std::string name, Level level) {
            LoggerDesc desc;
            desc.name = std::move(name);
            desc.level = level;
            desc.sink_names = {"bench_null"};
            auto logger = runtime->create_logger(std::move(desc));
            if (!logger) std::abort();
            return logger.value();
        };

        auto logger = make_logger("bench.host", Level::trace);
        auto disabled = make_logger("bench.host.disabled", Level::off);

        auto options = bench::options{.samples = 20, .warmup = 2, .sample_time = std::chrono::milliseconds{20}};
        bench::measure(
            "BM_Halo_Host_LogInfo",
            [&] {
                const bool queued = host::log_info(logger, "bench", "iteration {} {}", 42, "value");
                bench::keep(queued);
            },
            options);
        bench::measure(
            "BM_Halo_Host_LogInfo_NoArgs",
            [&] {
                const bool queued = host::log_info(logger, "bench", "iteration static value");
                bench::keep(queued);
            },
            options);
        bench::measure(
            "BM_Halo_Host_LogInfo_Disabled",
            [&] {
                const bool queued = host::log_info(disabled, "bench", "iteration {} {}", 42, "value");
                bench::keep(queued);
            },
            options);

        (void)runtime->flush(FlushScope::all(), std::chrono::milliseconds{5'000});
        (void)runtime->shutdown(std::chrono::milliseconds{5'000});
    }};

}   // namespace
