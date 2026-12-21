# skl.halo.plugin

Host-side adapter binding ABIX plugin graph nodes to the HALO stable C ABI.

- `include/SKL/HALO/Plugin/Plugin.h` defines the plugin capability ID/version,
  `halo_plugin_extension` mode flags and the explicit entry symbols
  `halo_plugin_init` / `halo_plugin_retire`.
- `skl::halo::plugin::Host` validates a node's ABIX manifest HALO capability and
  extension, injects `halo_host_api`, assigns a per-generation owner, and keeps
  the loaded graph node alive until `retire` has completed:
  1. call optional `halo_plugin_retire`,
  2. flush the HALO runtime,
  3. `halo_invalidate_owner` to disable registrations, drain queues/callbacks,
  4. release the node reference so ABIX may unload the image.
- `reconcile(previous, next)` keeps unchanged nodes, retires changed/removed
  plugins, attaches new nodes and rolls back to the previous attachments on
  failure. Static modules (`StaticModule` symbol tables) use the same path.
- ABIX diagnostic bridge: `attach_abix_log_state` / `detach_abix_log_state` connect explicit
  ABIX `LogState` / `LogRecord` instances to a HALO logger (level mapping, borrowed record
  copy, `[truncated]` marker on truncated records, previous sink/level restoration).
  `attach_default_abix_log_state` is available for a per-DSO convenience state.
- Adapter errors use the EPCD `HALO.PLUGIN` static domain
  (`skl::halo::plugin::HaloPluginError`, HALO module id `0x004`, local `0x0002`).

Plugins never import Quill or link the HALO core. They include only the HALO C
headers, declare the HALO capability in their ABIX manifest, and receive the
function table through `halo_plugin_init`.

## 动态库与平台边界

- 插件包不直接调用 `dlopen` / `LoadLibrary` / `GetProcAddress`；动态库定位、打开、符号解析、Windows UTF-8 路径转换与依赖目录搜索（`LOAD_WITH_ALTERED_SEARCH_PATH`）、卸载都由 ABIX 的 `skl.abix.plugin` / `skl.abix.loader` / `skl.abix.dll` 承担。
- 宿主侧测试只需定位 mcpp 生成的插件产物路径（Unix `lib<name>.dylib/.so`、Windows `<name>.dll`）；运行时的平台差异不再由 HALO 插件或宿主适配层处理。
- Windows 测试可执行文件自身的直接依赖（如 `halo-capi.dll`）由 OS 加载器在 `main` 之前解析，这不属于 ABIX 插件加载阶段；运行 `mcpp test` 前需让目标输出 `bin` 目录位于 `PATH`，或由构建/测试运行器负责复制/配置搜索路径。
