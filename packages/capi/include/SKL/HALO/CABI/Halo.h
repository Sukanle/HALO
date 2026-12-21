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
#ifndef SKL_HALO_CABI_HALO_H
#define SKL_HALO_CABI_HALO_H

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

/* HALO stable C ABI: host runtime, logger/sink/filter registration, log writes
 * and the host function table injected into plugins. */

#include <stddef.h>
#include <stdint.h>

#include "SKL/HALO/CABI/Export.h"

#define HALO_CAPI_ABI_VERSION 1U
#define HALO_DEFAULT_FLUSH_TIMEOUT_MS 1'000U

#define HALO_ERROR_DOMAIN_ID UINT64_C(0X1004000000000001)

#define HALO_MAX_LOG_ARGS 8U
#define HALO_MAX_FORMAT_BYTES 4'096U
#define HALO_MAX_STRING_BYTES 4'096U
#define HALO_MAX_MESSAGE_BYTES 65'536U

#ifdef __cplusplus
extern "C" {
#endif

typedef struct halo_status {
    uint64_t domain; /* 0 on success, HALO_ERROR_DOMAIN_ID on failure */
    int32_t value;   /* halo_error_code on failure */
    int32_t reserved;
} halo_status;

static inline int halo_status_ok(halo_status status) { return status.domain == 0 && status.value == 0; }

typedef enum halo_error_code {
    HALO_ERROR_OK = 0,
    HALO_ERROR_NOT_INITIALIZED = 1,
    HALO_ERROR_ALREADY_INITIALIZED = 2,
    HALO_ERROR_ALREADY_STARTED = 3,
    HALO_ERROR_INVALID_ARGUMENT = 4,
    HALO_ERROR_NOT_FOUND = 5,
    HALO_ERROR_CONFLICT = 6,
    HALO_ERROR_INVALID_HANDLE = 7,
    HALO_ERROR_STALE_GENERATION = 8,
    HALO_ERROR_WRONG_HANDLE_KIND = 9,
    HALO_ERROR_BACKEND_THREAD_FORBIDDEN = 10,
    HALO_ERROR_TIMEOUT = 11,
    HALO_ERROR_QUEUE_OVERFLOW = 12,
    HALO_ERROR_IO_ERROR = 13,
    HALO_ERROR_PERMISSION_DENIED = 14,
    HALO_ERROR_DISABLED = 15,
    HALO_ERROR_INTERNAL = 16,
    HALO_ERROR_MESSAGE_TOO_LARGE = 17,
    HALO_ERROR_ABI_MISMATCH = 18
} halo_error_code;

typedef struct halo_string_view {
    const char *data;
    size_t size;
} halo_string_view;

typedef enum halo_level {
    HALO_LEVEL_TRACE = 0,
    HALO_LEVEL_DEBUG = 1,
    HALO_LEVEL_INFO = 2,
    HALO_LEVEL_WARN = 3,
    HALO_LEVEL_ERROR = 4,
    HALO_LEVEL_CRITICAL = 5,
    HALO_LEVEL_OFF = 6
} halo_level;

typedef enum halo_arg_kind {
    HALO_ARG_INT64 = 1,
    HALO_ARG_UINT64 = 2,
    HALO_ARG_FLOAT64 = 3,
    HALO_ARG_BOOL = 4,
    HALO_ARG_STRING = 5
} halo_arg_kind;

typedef struct halo_arg {
    uint32_t kind; /* halo_arg_kind */
    uint32_t reserved;
    union {
        int64_t int64_value;
        uint64_t uint64_value;
        double float64_value;
        int32_t bool_value;
        halo_string_view string_value;
    } value;
} halo_arg;

typedef struct halo_runtime halo_runtime;

typedef uint64_t halo_logger_id;
typedef uint64_t halo_sink_id;
typedef uint64_t halo_filter_id;

typedef enum halo_sink_kind {
    HALO_SINK_CONSOLE = 0,
    HALO_SINK_FILE = 1,
    HALO_SINK_ROTATING_FILE = 2,
    HALO_SINK_NULL = 3,
    HALO_SINK_CALLBACK = 4
} halo_sink_kind;

#define HALO_SINK_FLAG_STDERR (1U << 0)
#define HALO_SINK_FLAG_COLORS (1U << 1)
#define HALO_SINK_FLAG_TRUNCATE (1U << 2)

#define HALO_LOGGER_FLAG_INHERIT_DEFAULT_SINKS (1U << 0)

typedef void (*halo_sink_write_fn)(void *context, const char *data, size_t size);

typedef struct halo_sink_desc {
    uint32_t abi_version;
    uint32_t struct_size;
    halo_string_view name;
    halo_string_view path;
    uint32_t kind; /* halo_sink_kind */
    uint32_t flags;
    uint64_t max_file_size;
    uint64_t max_backup_files;
    uint64_t owner;
    uint8_t min_level; /* halo_level */
    uint8_t reserved[7];
    void *callback_context;
    halo_sink_write_fn callback_write;
} halo_sink_desc;

#define HALO_FILTER_KIND_RULE 0U
#define HALO_FILTER_KIND_CALLBACK 1U

typedef struct halo_filter_event {
    uint8_t level; /* halo_level */
    uint8_t reserved[7];
    halo_string_view logger_name;
    halo_string_view tags;
    halo_string_view message;
    uint64_t timestamp;
} halo_filter_event;

/* Return nonzero to keep the event, zero to drop it. The event and its string
 * views are borrowed only for the duration of the callback. */
typedef int (*halo_filter_fn)(void *context, const halo_filter_event *event);

typedef struct halo_filter_desc {
    uint32_t abi_version;
    uint32_t struct_size;
    halo_string_view name;
    halo_string_view logger_prefix;
    halo_string_view required_tag;
    const halo_string_view *sink_names;
    uint32_t sink_count;
    uint32_t reserved0;
    uint64_t owner;
    uint8_t min_level; /* halo_level */
    uint8_t reserved1[7];
    /* Appended extension (optional for older, smaller descriptors):
     * kind == 0 uses the rule fields above; kind == 1 calls callback. */
    uint32_t kind;
    uint32_t reserved2;
    void *callback_context;
    halo_filter_fn callback;
    uint32_t timeout_ms; /* appended later: 0 = default (100 ms) */
    uint32_t reserved3;
} halo_filter_desc;

typedef struct halo_logger_desc {
    uint32_t abi_version;
    uint32_t struct_size;
    halo_string_view name;
    halo_string_view parent;
    halo_string_view pattern;
    const halo_string_view *sink_names;
    uint32_t sink_count;
    uint32_t flags; /* HALO_LOGGER_FLAG_* */
    uint64_t owner;
    uint8_t level; /* halo_level */
    uint8_t reserved[7];
} halo_logger_desc;

typedef struct halo_owner_quota {
    uint64_t owner;
    uint64_t max_events_per_second;
    uint64_t burst;
} halo_owner_quota;

typedef struct halo_config {
    uint32_t abi_version;
    uint32_t struct_size;
    halo_string_view backend_thread_name;
    halo_string_view log_pattern;
    halo_string_view emergency_path;
    const halo_sink_desc *default_sinks;
    const halo_owner_quota *owner_quotas;
    uint32_t default_sink_count;
    uint32_t owner_quota_count;
    uint32_t emergency_queue_capacity;
    uint8_t default_level; /* halo_level */
    uint8_t emergency_enabled;
    uint16_t reserved0;
} halo_config;

typedef struct halo_host_api {
    uint32_t abi_version;
    uint32_t struct_size;
    halo_runtime *runtime;
    halo_status (*runtime_flush)(halo_runtime *runtime, uint32_t timeout_ms);
    halo_status (*flush_logger)(halo_runtime *runtime, halo_logger_id id, uint32_t timeout_ms);
    halo_status (*register_logger)(halo_runtime *runtime, const halo_logger_desc *desc, halo_logger_id *out_id);
    halo_status (*unregister_logger)(halo_runtime *runtime, halo_logger_id id);
    halo_status (*register_sink)(halo_runtime *runtime, const halo_sink_desc *desc, halo_sink_id *out_id);
    halo_status (*unregister_sink)(halo_runtime *runtime, halo_sink_id id);
    halo_status (*register_filter)(halo_runtime *runtime, const halo_filter_desc *desc, halo_filter_id *out_id);
    halo_status (*unregister_filter)(halo_runtime *runtime, halo_filter_id id);
    halo_status (*log)(halo_runtime *runtime, halo_logger_id id, uint8_t level, halo_string_view tags,
        halo_string_view fmt, const halo_arg *args, uint32_t arg_count);
    halo_status (*log_preformatted)(
        halo_runtime *runtime, halo_logger_id id, uint8_t level, halo_string_view tags, halo_string_view message);
    halo_status (*set_logger_level)(halo_runtime *runtime, halo_logger_id id, uint8_t level);
    halo_status (*set_owner_quota)(
        halo_runtime *runtime, uint64_t owner, uint64_t max_events_per_second, uint64_t burst);
    halo_status (*invalidate_owner)(halo_runtime *runtime, uint64_t owner);
    halo_status (*reconfigure_logger)(halo_runtime *runtime, halo_logger_id id, const halo_logger_desc *desc);
    halo_status (*reconfigure_sink)(halo_runtime *runtime, halo_sink_id id, const halo_sink_desc *desc);
} halo_host_api;

HALO_CAPI_API uint32_t halo_abi_version(void);
HALO_CAPI_API uint64_t halo_error_domain(void);

HALO_CAPI_API halo_status halo_runtime_create(const halo_config *config, halo_runtime **out_runtime);
HALO_CAPI_API void halo_runtime_destroy(halo_runtime *runtime);
HALO_CAPI_API halo_status halo_runtime_start(halo_runtime *runtime);
HALO_CAPI_API halo_status halo_runtime_shutdown(halo_runtime *runtime, uint32_t timeout_ms);
HALO_CAPI_API halo_status halo_runtime_flush_all(halo_runtime *runtime, uint32_t timeout_ms);
HALO_CAPI_API halo_status halo_runtime_flush_logger(halo_runtime *runtime, halo_logger_id id, uint32_t timeout_ms);

HALO_CAPI_API halo_status halo_register_sink(halo_runtime *runtime, const halo_sink_desc *desc, halo_sink_id *out_id);
HALO_CAPI_API halo_status halo_unregister_sink(halo_runtime *runtime, halo_sink_id id);
HALO_CAPI_API halo_status halo_register_logger(
    halo_runtime *runtime, const halo_logger_desc *desc, halo_logger_id *out_id);
HALO_CAPI_API halo_status halo_unregister_logger(halo_runtime *runtime, halo_logger_id id);
HALO_CAPI_API halo_status halo_register_filter(
    halo_runtime *runtime, const halo_filter_desc *desc, halo_filter_id *out_id);
HALO_CAPI_API halo_status halo_unregister_filter(halo_runtime *runtime, halo_filter_id id);
HALO_CAPI_API halo_status halo_reconfigure_logger(
    halo_runtime *runtime, halo_logger_id id, const halo_logger_desc *desc);
HALO_CAPI_API halo_status halo_reconfigure_sink(halo_runtime *runtime, halo_sink_id id, const halo_sink_desc *desc);

HALO_CAPI_API halo_status halo_log(halo_runtime *runtime, halo_logger_id id, uint8_t level, halo_string_view tags,
    halo_string_view fmt, const halo_arg *args, uint32_t arg_count);
HALO_CAPI_API halo_status halo_log_preformatted(
    halo_runtime *runtime, halo_logger_id id, uint8_t level, halo_string_view tags, halo_string_view message);
HALO_CAPI_API halo_status halo_set_logger_level(halo_runtime *runtime, halo_logger_id id, uint8_t level);
HALO_CAPI_API halo_status halo_get_logger_level(halo_runtime *runtime, halo_logger_id id, uint8_t *out_level);
HALO_CAPI_API halo_status halo_set_owner_quota(
    halo_runtime *runtime, uint64_t owner, uint64_t max_events_per_second, uint64_t burst);
HALO_CAPI_API halo_status halo_invalidate_owner(halo_runtime *runtime, uint64_t owner);
HALO_CAPI_API halo_status halo_host_api_init(halo_runtime *runtime, halo_host_api *out_api);

#ifdef __cplusplus
}
#endif

#endif /* SKL_HALO_CABI_HALO_H */
