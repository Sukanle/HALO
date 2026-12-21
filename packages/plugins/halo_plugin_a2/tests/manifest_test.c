#include <string.h>

#include "SKL/ABIX/Plugin/Manifest.h"

extern const abix_plugin_manifest *abix_plugin_query(void);

int main(void) {
    const abix_plugin_manifest *manifest = abix_plugin_query();
    if (manifest == NULL) return 1;
    if (strcmp(manifest->name, "halo_alpha") != 0) return 2;
    if (manifest->version.minor != 1) return 3;
    if (manifest->capability_count != 1) return 4;
    return 0;
}
