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
#include <string.h>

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
    "halo_alpha",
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
static int g_retired = 0;

HALO_PLUGIN_API halo_status halo_plugin_init(const halo_host_api *api, uint64_t owner, uint32_t abi_version) {
    if (api == NULL || abi_version != HALO_PLUGIN_API_VERSION) {
        return (halo_status){HALO_ERROR_DOMAIN_ID, HALO_ERROR_INVALID_ARGUMENT, {0}};
    }
    g_api = *api;
    g_retired = 0;

    halo_sink_desc sink = {0};
    sink.abi_version = HALO_CAPI_ABI_VERSION;
    sink.struct_size = sizeof(sink);
    sink.kind = HALO_SINK_FILE;
    sink.flags = HALO_SINK_FLAG_TRUNCATE;
    sink.name = VIEW("alpha_file");
    sink.path = VIEW("/tmp/opencode/halo_plugin_alpha.log");
    sink.owner = owner;
    sink.min_level = HALO_LEVEL_TRACE;
    halo_status status = api->register_sink(api->runtime, &sink, &g_sink);
    if (!halo_status_ok(status)) return status;

    halo_string_view names[] = {VIEW("alpha_file")};
    halo_logger_desc logger = {0};
    logger.abi_version = HALO_CAPI_ABI_VERSION;
    logger.struct_size = sizeof(logger);
    logger.name = VIEW("plugin.alpha");
    logger.sink_names = names;
    logger.sink_count = 1;
    logger.level = HALO_LEVEL_TRACE;
    logger.owner = owner;
    status = api->register_logger(api->runtime, &logger, &g_logger);
    if (!halo_status_ok(status)) return status;

    return api->log(api->runtime, g_logger, HALO_LEVEL_INFO, VIEW("alpha"), VIEW("alpha init"), NULL, 0);
}

HALO_PLUGIN_API halo_status halo_plugin_retire(const halo_host_api *api, uint64_t owner, uint32_t abi_version) {
    (void)api;
    (void)owner;
    (void)abi_version;
    g_retired = 1;
    return (halo_status){0, 0, 0};
}

HALO_PLUGIN_API uint64_t halo_plugin_a_logger_id(void) { return g_logger; }
HALO_PLUGIN_API int halo_plugin_a_retired(void) { return g_retired; }
