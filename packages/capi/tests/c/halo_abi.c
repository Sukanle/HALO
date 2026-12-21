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

#include <SKL/HALO/CABI/Halo.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  include <direct.h>
#else
#  include <sys/stat.h>
#  include <sys/types.h>
#endif

static void ensure_temp_dir(void) {
#if defined(_WIN32)
    (void)_mkdir("/tmp");
    (void)_mkdir("/tmp/opencode");
#else
    (void)mkdir("/tmp", 0755);
    (void)mkdir("/tmp/opencode", 0755);
#endif
}

#define VIEW(text) ((halo_string_view){(text), sizeof(text) - 1u})

static char *read_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long size = ftell(file);
    if (size < 0) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    char *buffer = (char *)malloc((size_t)size + 1u);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    size_t read = fread(buffer, 1, (size_t)size, file);
    fclose(file);
    buffer[read] = '\0';
    return buffer;
}

static int contains(const char *path, const char *needle) {
    char *text = read_file(path);
    if (text == NULL) return 0;
    int found = strstr(text, needle) != NULL;
    free(text);
    return found;
}

static int expect_status(halo_status status, int code) {
    if (!halo_status_ok(status)) {
        fprintf(stderr, "unexpected failure: domain=%llu value=%d\n",
                (unsigned long long)status.domain, (int)status.value);
        return code;
    }
    return 0;
}

static int expect_error(halo_status status, int error_code) {
    if (halo_status_ok(status)) return 0;
    if (status.domain != HALO_ERROR_DOMAIN_ID || status.value != error_code) {
        fprintf(stderr, "unexpected error: domain=%llu value=%d expected=%d\n",
                (unsigned long long)status.domain, (int)status.value, error_code);
        return 0;
    }
    return 1;
}

int main(void) {
    ensure_temp_dir();
    const char *log_path = "/tmp/opencode/halo_capi_basic.log";
    const char *emergency_path = "/tmp/opencode/halo_capi_emergency.log";
    remove(log_path);
    remove(emergency_path);

    if (halo_abi_version() != HALO_CAPI_ABI_VERSION) return 1;
    if (halo_error_domain() != HALO_ERROR_DOMAIN_ID) return 2;

    halo_config config = {0};
    config.abi_version = HALO_CAPI_ABI_VERSION;
    config.struct_size = (uint32_t)sizeof(config);
    config.backend_thread_name = VIEW("HALO_CAPI");
    config.log_pattern = VIEW("%(logger) %(log_level) [%(tags)] %(message)");
    config.emergency_path = VIEW("/tmp/opencode/halo_capi_emergency.log");
    config.emergency_enabled = 1;
    config.emergency_queue_capacity = 8;

    halo_runtime *runtime = NULL;
    int rc = expect_status(halo_runtime_create(&config, &runtime), 3);
    if (rc != 0) return rc;
    if (runtime == NULL) return 4;
    rc = expect_status(halo_runtime_start(runtime), 5);
    if (rc != 0) return rc;

    halo_sink_desc sink = {0};
    sink.abi_version = HALO_CAPI_ABI_VERSION;
    sink.struct_size = (uint32_t)sizeof(sink);
    sink.kind = HALO_SINK_FILE;
    sink.flags = HALO_SINK_FLAG_TRUNCATE;
    sink.name = VIEW("file");
    sink.path = VIEW("/tmp/opencode/halo_capi_basic.log");
    sink.min_level = HALO_LEVEL_TRACE;

    halo_sink_id sink_id = 0;
    rc = expect_status(halo_register_sink(runtime, &sink, &sink_id), 6);
    if (rc != 0) return rc;
    if (sink_id == 0) return 7;

    halo_string_view sink_names[] = {VIEW("file")};
    halo_logger_desc logger = {0};
    logger.abi_version = HALO_CAPI_ABI_VERSION;
    logger.struct_size = (uint32_t)sizeof(logger);
    logger.name = VIEW("host.capi");
    logger.sink_names = sink_names;
    logger.sink_count = 1;
    logger.level = HALO_LEVEL_TRACE;

    halo_logger_id logger_id = 0;
    rc = expect_status(halo_register_logger(runtime, &logger, &logger_id), 8);
    if (rc != 0) return rc;
    if (logger_id == 0) return 9;

    halo_arg args[3] = {0};
    args[0].kind = HALO_ARG_INT64;
    args[0].value.int64_value = -42;
    args[1].kind = HALO_ARG_STRING;
    args[1].value.string_value = VIEW("world");
    args[2].kind = HALO_ARG_BOOL;
    args[2].value.bool_value = 1;

    rc = expect_status(halo_log(runtime, logger_id, HALO_LEVEL_INFO, VIEW("boot"),
                                VIEW("hello {} {} {}"), args, 3),
                       10);
    if (rc != 0) return rc;

    rc = expect_status(halo_log_preformatted(runtime, logger_id, HALO_LEVEL_WARN, VIEW(""),
                                             VIEW("preformatted {literal}")),
                       11);
    if (rc != 0) return rc;

    rc = expect_status(halo_runtime_flush_all(runtime, 2000), 12);
    if (rc != 0) return rc;

    if (!contains(log_path, "host.capi INFO [boot] hello -42 world true")) return 13;
    if (!contains(log_path, "preformatted {literal}")) return 14;

    // Format mismatch is an explicit error and does not crash.
    if (!expect_error(halo_log(runtime, logger_id, HALO_LEVEL_INFO, VIEW(""),
                               VIEW("{} {}"), args, 1),
                      HALO_ERROR_INVALID_ARGUMENT)) {
        return 15;
    }

    // ABI version/size mismatches are rejected.
    halo_sink_id bad_id = 0;
    halo_sink_desc bad_sink = sink;
    bad_sink.abi_version = 0;
    if (!expect_error(halo_register_sink(runtime, &bad_sink, &bad_id), HALO_ERROR_ABI_MISMATCH)) return 16;
    bad_sink = sink;
    bad_sink.struct_size = 4;
    if (!expect_error(halo_register_sink(runtime, &bad_sink, &bad_id), HALO_ERROR_ABI_MISMATCH)) return 17;

    // Invalid handle fails closed.
    halo_status invalid = halo_log(runtime, (halo_logger_id)12345, HALO_LEVEL_INFO, VIEW(""),
                                   VIEW("bad handle"), NULL, 0);
    if (halo_status_ok(invalid)) return 18;

    // Dynamic level filtering.
    rc = expect_status(halo_set_logger_level(runtime, logger_id, HALO_LEVEL_WARN), 19);
    if (rc != 0) return rc;
    uint8_t level = 0;
    rc = expect_status(halo_get_logger_level(runtime, logger_id, &level), 20);
    if (rc != 0) return rc;
    if (level != HALO_LEVEL_WARN) return 21;
    rc = expect_status(halo_log(runtime, logger_id, HALO_LEVEL_INFO, VIEW(""), VIEW("filtered line"), NULL, 0), 22);
    if (rc != 0) return rc;
    rc = expect_status(halo_runtime_flush_all(runtime, 2000), 23);
    if (rc != 0) return rc;
    if (contains(log_path, "filtered line")) return 24;

    // CRITICAL emergency lane bypasses a disabled normal logger.
    rc = expect_status(halo_set_logger_level(runtime, logger_id, HALO_LEVEL_OFF), 25);
    if (rc != 0) return rc;
    rc = expect_status(halo_log(runtime, logger_id, HALO_LEVEL_CRITICAL, VIEW("panic"),
                                VIEW("emergency {}"), &(halo_arg){.kind = HALO_ARG_INT64,
                                                                  .value.int64_value = 7},
                                1),
                       26);
    if (rc != 0) return rc;
    rc = expect_status(halo_runtime_flush_all(runtime, 2000), 27);
    if (rc != 0) return rc;
    if (!contains(emergency_path, "host.capi")) return 28;
    if (!contains(emergency_path, "emergency 7")) return 29;

    rc = expect_status(halo_runtime_shutdown(runtime, 2000), 30);
    if (rc != 0) return rc;
    halo_runtime_destroy(runtime);
    return 0;
}
