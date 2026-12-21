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
#define _POSIX_C_SOURCE 200809L

#include <SKL/HALO/CABI/Halo.h>

#include <stdint.h>
#include <stdio.h>
#include <time.h>

#define VIEW(text) ((halo_string_view){(text), sizeof(text) - 1U})

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int check(halo_status status, int line) {
    if (!halo_status_ok(status)) {
        fprintf(stderr, "line %d: domain=%llu value=%d\n", line, (unsigned long long)status.domain, (int)status.value);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    uint32_t iterations = 200000U;
    if (argc > 1) {
        unsigned long value = 0;
        if (sscanf(argv[1], "%lu", &value) == 1 && value > 0) iterations = (uint32_t)value;
    }

    halo_config config = {0};
    config.abi_version = HALO_CAPI_ABI_VERSION;
    config.struct_size = (uint32_t)sizeof(config);
    config.emergency_enabled = 0;

    halo_runtime *runtime = NULL;
    if (check(halo_runtime_create(&config, &runtime), __LINE__)) return 1;
    if (check(halo_runtime_start(runtime), __LINE__)) return 2;

    halo_sink_desc sink = {0};
    sink.abi_version = HALO_CAPI_ABI_VERSION;
    sink.struct_size = (uint32_t)sizeof(sink);
    sink.kind = HALO_SINK_NULL;
    sink.name = VIEW("null");
    sink.min_level = HALO_LEVEL_TRACE;
    halo_sink_id sink_id = 0;
    if (check(halo_register_sink(runtime, &sink, &sink_id), __LINE__)) return 3;

    halo_string_view names[] = {VIEW("null")};
    halo_logger_desc logger = {0};
    logger.abi_version = HALO_CAPI_ABI_VERSION;
    logger.struct_size = (uint32_t)sizeof(logger);
    logger.name = VIEW("bench.logger");
    logger.sink_names = names;
    logger.sink_count = 1;
    logger.level = HALO_LEVEL_TRACE;
    halo_logger_id logger_id = 0;
    if (check(halo_register_logger(runtime, &logger, &logger_id), __LINE__)) return 4;

    halo_arg args[2] = {0};
    args[0].kind = HALO_ARG_INT64;
    args[0].value.int64_value = 42;
    args[1].kind = HALO_ARG_STRING;
    args[1].value.string_value = VIEW("value");

    const uint64_t format_start = now_ns();
    uint32_t dropped = 0;
    for (uint32_t i = 0; i < iterations; ++i) {
        if (!halo_status_ok(
                halo_log(runtime, logger_id, HALO_LEVEL_INFO, VIEW("bench"), VIEW("iteration {} {}"), args, 2))) {
            ++dropped;
        }
    }
    if (check(halo_runtime_flush_all(runtime, 5000), __LINE__)) return 6;
    const uint64_t format_ns = now_ns() - format_start;

    if (check(halo_set_logger_level(runtime, logger_id, HALO_LEVEL_OFF), __LINE__)) return 7;
    const uint64_t disabled_start = now_ns();
    for (uint32_t i = 0; i < iterations; ++i) {
        if (!halo_status_ok(
                halo_log(runtime, logger_id, HALO_LEVEL_INFO, VIEW("bench"), VIEW("disabled {}"), args, 1))) {
            return 8;
        }
    }
    const uint64_t disabled_ns = now_ns() - disabled_start;

    if (check(halo_runtime_shutdown(runtime, 5000), __LINE__)) return 9;
    halo_runtime_destroy(runtime);

    printf("iterations: %u (queue_dropped=%u)\n", iterations, dropped);
    printf("formatted+async_enqueue: %.1f ns/op (%.0f ops/s)\n", (double)format_ns / (double)iterations,
        (double)iterations * 1e9 / (double)format_ns);
    printf("disabled_path: %.1f ns/op (%.0f ops/s)\n", (double)disabled_ns / (double)iterations,
        (double)iterations * 1e9 / (double)disabled_ns);
    return 0;
}
