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
#include <stdio.h>

#include "SKL/ABIX/Plugin/Manifest.h"
#include "SKL/HALO/CABI/Halo.h"
#include "SKL/HALO/Plugin/Plugin.h"

#define VIEW(text) ((halo_string_view){(text), sizeof(text) - 1U})

static const halo_plugin_extension halo_extension = {
    HALO_PLUGIN_EXTENSION_KIND,
    HALO_PLUGIN_API_VERSION,
    sizeof(halo_plugin_extension),
    HALO_PLUGIN_MODE_HOST_LOGGER | HALO_PLUGIN_MODE_SINK,
    {NULL, 0},
    0,
};

static const abix_plugin_capability halo_capabilities[] = {
    {HALO_PLUGIN_CAPABILITY_ID_LO, HALO_PLUGIN_CAPABILITY_ID_HI, HALO_PLUGIN_API_VERSION, 0},
};

static const abix_plugin_manifest halo_manifest = {
    ABIX_PLUGIN_MANIFEST_VERSION,
    0,
    "halo_beta",
    {1, 0, 0, 0},
    NULL,
    0,
    1,
    halo_capabilities,
    &halo_extension,
    1,
    0,
};

ABIX_DEFINE_PLUGIN_QUERY(&halo_manifest)

static halo_host_api g_api;
static halo_logger_id g_logger = 0;
static halo_sink_id g_sink = 0;
static halo_filter_id g_filter = 0;
static int g_callback_count = 0;
static int g_filter_calls = 0;

static void beta_write(void *context, const char *data, size_t size) {
    (void)context;
    ++g_callback_count;
    FILE *file = fopen("/tmp/opencode/halo_plugin_beta.log", "ab");
    if (file == NULL) return;
    fwrite(data, 1, size, file);
    fputc('\n', file);
    fclose(file);
}

static int beta_filter(void *context, const halo_filter_event *event) {
    (void)context;
    ++g_filter_calls;
    if (event == NULL || event->message.data == NULL) return 1;
    static const char blocked[] = "blocked";
    const size_t needle_len = sizeof(blocked) - 1U;
    if (event->message.size < needle_len) return 1;
    for (size_t i = 0; i + needle_len <= event->message.size; ++i) {
        size_t j = 0;
        while (j < needle_len && event->message.data[i + j] == blocked[j])
            ++j;
        if (j == needle_len) return 0;
    }
    return 1;
}

HALO_PLUGIN_API halo_status halo_plugin_init(const halo_host_api *api, uint64_t owner, uint32_t abi_version) {
    if (api == NULL || abi_version != HALO_PLUGIN_API_VERSION) {
        return (halo_status){HALO_ERROR_DOMAIN_ID, HALO_ERROR_INVALID_ARGUMENT, {0}};
    }
    g_api = *api;
    g_callback_count = 0;
    g_filter_calls = 0;

    halo_sink_desc sink = {0};
    sink.abi_version = HALO_CAPI_ABI_VERSION;
    sink.struct_size = sizeof(sink);
    sink.kind = HALO_SINK_CALLBACK;
    sink.name = VIEW("beta_cb");
    sink.owner = owner;
    sink.min_level = HALO_LEVEL_TRACE;
    sink.callback_write = &beta_write;
    halo_status status = api->register_sink(api->runtime, &sink, &g_sink);
    if (!halo_status_ok(status)) return status;

    halo_string_view names[] = {VIEW("beta_cb")};
    halo_logger_desc logger = {0};
    logger.abi_version = HALO_CAPI_ABI_VERSION;
    logger.struct_size = sizeof(logger);
    logger.name = VIEW("plugin.beta");
    logger.sink_names = names;
    logger.sink_count = 1;
    logger.level = HALO_LEVEL_TRACE;
    logger.owner = owner;
    status = api->register_logger(api->runtime, &logger, &g_logger);
    if (!halo_status_ok(status)) return status;

    halo_string_view filter_sinks[] = {VIEW("beta_cb")};
    halo_filter_desc filter = {0};
    filter.abi_version = HALO_CAPI_ABI_VERSION;
    filter.struct_size = sizeof(filter);
    filter.name = VIEW("beta_filter");
    filter.logger_prefix = VIEW("plugin.beta");
    filter.sink_names = filter_sinks;
    filter.sink_count = 1;
    filter.owner = owner;
    filter.min_level = HALO_LEVEL_TRACE;
    filter.kind = HALO_FILTER_KIND_CALLBACK;
    filter.callback = &beta_filter;
    status = api->register_filter(api->runtime, &filter, &g_filter);
    if (!halo_status_ok(status)) return status;

    return api->log(api->runtime, g_logger, HALO_LEVEL_INFO, VIEW("beta"), VIEW("beta init"), NULL, 0);
}

HALO_PLUGIN_API halo_status halo_plugin_retire(const halo_host_api *api, uint64_t owner, uint32_t abi_version) {
    (void)api;
    (void)owner;
    (void)abi_version;
    return (halo_status){0, 0, 0};
}

HALO_PLUGIN_API uint64_t halo_plugin_beta_logger_id(void) { return g_logger; }
HALO_PLUGIN_API int halo_plugin_beta_count(void) { return g_callback_count; }
HALO_PLUGIN_API int halo_plugin_beta_filter_count(void) { return g_filter_calls; }
