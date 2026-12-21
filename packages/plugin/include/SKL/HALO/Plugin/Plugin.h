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
#ifndef SKL_HALO_PLUGIN_PLUGIN_H
#define SKL_HALO_PLUGIN_PLUGIN_H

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

#define HALO_PLUGIN_API_VERSION HALO_CAPI_ABI_VERSION

#define HALO_PLUGIN_CAPABILITY_ID_LO UINT64_C(0XE85B4D5CAA52418B)
#define HALO_PLUGIN_CAPABILITY_ID_HI UINT64_C(0XE60F9C92F5CC6AEC)

#define HALO_PLUGIN_EXTENSION_KIND 0X48414C4FU /* "HALO" */

#define HALO_PLUGIN_INIT_SYMBOL "halo_plugin_init"
#define HALO_PLUGIN_RETIRE_SYMBOL "halo_plugin_retire"

/* Declared logging modes; host policy remains authoritative. */
typedef enum halo_plugin_mode {
    HALO_PLUGIN_MODE_SELF_LOG = 1U << 0,
    HALO_PLUGIN_MODE_HOST_LOGGER = 1U << 1,
    HALO_PLUGIN_MODE_BRIDGE = 1U << 2,
    HALO_PLUGIN_MODE_SINK = 1U << 3,
    HALO_PLUGIN_MODE_FILTER = 1U << 4
} halo_plugin_mode;

typedef struct halo_plugin_extension {
    uint32_t kind; /* HALO_PLUGIN_EXTENSION_KIND */
    uint32_t abi_version;
    uint32_t struct_size;
    uint32_t mode_flags; /* halo_plugin_mode bitmask */
    halo_string_view self_log_root;
    uint64_t reserved;
} halo_plugin_extension;

typedef halo_status (*halo_plugin_init_fn)(const halo_host_api *api, uint64_t owner, uint32_t abi_version);
typedef halo_status (*halo_plugin_retire_fn)(const halo_host_api *api, uint64_t owner, uint32_t abi_version);

#if defined(_WIN32) || defined(__CYGWIN__)
#  define HALO_PLUGIN_API __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#  define HALO_PLUGIN_API __attribute__((visibility("default")))
#else
#  define HALO_PLUGIN_API
#endif

#endif /* SKL_HALO_PLUGIN_PLUGIN_H */
