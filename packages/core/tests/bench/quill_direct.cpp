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
#include <new>
#include <typeinfo>
#include <utility>

import std.compat;
import quill;

#ifndef QUILL_USE_MODULE
#  define QUILL_USE_MODULE
#endif
#include "quill/LogMacros.h"

import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using namespace mcpplibs::mtest;

// Direct Quill baseline using the same BoundedDropping queue configuration as
// HALO's host path. Both compile-time macro and runtime-metadata entry points
// are measured so HALO wrapper overhead can be separated from Quill itself.

namespace {

struct BenchFrontendOptions : quill::FrontendOptions {
    static constexpr quill::QueueType queue_type = quill::QueueType::BoundedDropping;
    static constexpr size_t initial_queue_capacity = 512U * 1'024U;
};

using BenchFrontend = quill::FrontendImpl<BenchFrontendOptions>;
using BenchLogger = quill::LoggerImpl<BenchFrontendOptions>;

Bench bench_quill_direct{
    "bench.quill.direct", [] {
        quill::BackendOptions backend_options;
        backend_options.thread_name = "QUILL_BENCH";
        quill::Backend::start(backend_options);

        auto sink = BenchFrontend::create_sink<quill::NullSink>("bench_null");
        auto *logger = BenchFrontend::create_logger(
            "bench.quill", sink, quill::PatternFormatterOptions{}, quill::ClockSourceType::Tsc);
        if (logger == nullptr) std::abort();
        logger->set_log_level(quill::LogLevel::Info);

        auto *disabled = BenchFrontend::create_logger(
            "bench.quill.disabled", sink, quill::PatternFormatterOptions{}, quill::ClockSourceType::Tsc);
        if (disabled == nullptr) std::abort();
        disabled->set_log_level(quill::LogLevel::None);

        static constexpr quill::MacroMetadata runtime_metadata{"bench", "bench", "bench", nullptr,
            quill::LogLevel::Info, quill::MacroMetadata::Event::LogWithRuntimeMetadataDeepCopy};

        auto options = bench::options{.samples = 20, .warmup = 2, .sample_time = std::chrono::milliseconds{20}};
        bench::measure("BM_Quill_Direct_Macro", [&] { LOG_INFO(logger, "iteration {} {}", 42, "value"); }, options);
        bench::measure(
            "BM_Quill_Direct_RuntimeMetadata",
            [&] {
                const bool queued = logger->template log_statement_runtime_metadata<false>(
                    &runtime_metadata, "iteration {} {}", "", "", "bench", 0, quill::LogLevel::Info, 42, "value");
                bench::keep(queued);
            },
            options);
        bench::measure(
            "BM_Quill_Direct_Macro_Disabled", [&] { LOG_INFO(disabled, "iteration {} {}", 42, "value"); }, options);

        BenchFrontend::remove_logger_blocking(logger);
        BenchFrontend::remove_logger_blocking(disabled);
        quill::Backend::stop();
    }};

}   // namespace
