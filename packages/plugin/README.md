# skl.halo.plugin

Host-side adapter binding ABIX plugin graph nodes to the HALO stable C ABI.

- `include/SKL/HALO/Plugin/Plugin.h` defines the plugin capability ID/version, `halo_plugin_extension` mode flags and the explicit entry symbols `halo_plugin_init` / `halo_plugin_retire`.
- `skl::halo::plugin::Host` validates a node's ABIX manifest HALO capability and extension, injects `halo_host_api`, assigns a per-generation owner, and keeps the loaded graph node alive until `retire` has completed:
  1. call optional `halo_plugin_retire`,
  2. flush the HALO runtime,
  3. `halo_invalidate_owner` to disable registrations, drain queues/callbacks,
  4. release the node reference so ABIX may unload the image.
- `reconcile(previous, next)` keeps unchanged nodes, retires changed/removed plugins, attaches new nodes and rolls back to the previous attachments on failure. Static modules (`StaticModule` symbol tables) use the same path.
- ABIX diagnostic bridge: `attach_abix_log_state` / `detach_abix_log_state` connect explicit ABIX `LogState` / `LogRecord` instances to a HALO logger (level mapping, borrowed record copy, `[truncated]` marker on truncated records, previous sink/level restoration). `attach_default_abix_log_state` is available for a per-DSO convenience state.
- Adapter errors use the EPCD `HALO.PLUGIN` static domain (`skl::halo::plugin::HaloPluginError`, HALO module id `0x004`, local `0x0002`).

Plugins never import Quill or link the HALO core. They include only the HALO C headers, declare the HALO capability in their ABIX manifest, and receive the function table through `halo_plugin_init`.

## Dynamic library and platform boundary

- Plugin packages never call `dlopen` / `LoadLibrary` / `GetProcAddress` directly. Library discovery, opening, symbol resolution, UTF-8 path conversion and dependency-directory search on Windows (`LOAD_WITH_ALTERED_SEARCH_PATH`), and unloading are all handled by ABIX's `skl.abix.plugin` / `skl.abix.loader` / `skl.abix.dll`.
- Host-side tests only locate the plugin artifacts produced by mcpp (Unix `lib<name>.dylib/.so`, Windows `<name>.dll`); runtime platform differences are no longer handled by HALO plugins or the host adapter.
- The direct dependencies of Windows test executables themselves (such as `halo-capi.dll`) are resolved by the OS loader before `main`; this is not part of the ABIX plugin loading phase. Before running `mcpp test`, put the target output `bin` directory on `PATH`, or let the build/test runner copy or configure the search path.
