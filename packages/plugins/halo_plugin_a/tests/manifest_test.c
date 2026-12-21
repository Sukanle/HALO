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

extern const abix_plugin_manifest *abix_plugin_query(void);

int main(void) {
    const abix_plugin_manifest *manifest = abix_plugin_query();
    if (manifest == NULL) return 1;
    if (strcmp(manifest->name, "halo_alpha") != 0) return 2;
    if (manifest->capability_count != 1) return 3;
    if (manifest->capabilities[0].interface_id.lo != 0XE85B4D5CAA52418BULL) return 4;
    return 0;
}
