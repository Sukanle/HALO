# HALO — Host-managed Asynchronous Logging Orchestrator

<p align="center">
  中文 · <a href="README.md">English</a>
</p>

HALO 是 SKL 生态的宿主托管异步日志编排层：宿主独占唯一 Quill 异步后端，宿主内核、稳定 C ABI 与 ABIX 插件适配分别成包；插件只通过 C ABI/ABIX 契约注册 logger、sink、filter 并写入日志，不接触 Quill 或内核 C++ 对象。

## 包

```text
packages/core      skl.halo         宿主日志内核（shared，私有依赖 Quill）
packages/capi      skl.halo.capi    稳定 C ABI（shared，仅导出 halo_*）
packages/plugin    skl.halo.plugin  ABIX 插件适配 + ABIX LogState/LogRecord 桥
packages/plugins/  halo_plugin_a/a2/b 集成测试动态插件（shared）
```

## 构建与验证

```sh
mcpp build
mcpp test
python3 scripts/check_abi_surfaces.py
python3 scripts/bench_halo_mtest.py   # release profile mtest Bench 基线
python3 scripts/bench_halo_capi.py 50000
```

C 消费者只包含 `SKL/HALO/CABI/Halo.h`；宿主侧 C++ 消费 `skl.halo` / `skl.halo.host` 模块：

```cpp
import skl.halo;
import skl.halo.host;

using namespace skl::halo::host;
// log_info(logger, tags, "value {}", 42);
```

## 当前能力

- 宿主内核：单 Runtime 生命周期、逻辑句柄 + generation、EPCD 错误域（module id `0x004`）、文件/轮转/控制台/null/callback sink、级别/tag/路由/filter、owner quota、owner invalidation、CRITICAL 应急通道。
- 回调隔离：callback sink 有界队列/独立 worker，shutdown 有界等待并允许超时返回；filter callback 独立 worker 超时/熔断（`StatsSnapshot::filter_timeouts`），回调执行不持宿主锁。
- C ABI：版本化结构、16B `halo_status`（EPCD HALO 域）、固定类型槽位参数（最多 8 个，`{}`/`{{`/`}}`）、`halo_host_api` 函数表；固定上限写入 `packages/capi/README.md`。
- C ABI 运行时格式化：格式与参数在调用线程完成校验与所有权限定复制，实际格式化通过自定义 Quill deferred codec 在 backend worker 惰性完成。
- 插件适配：ABIX capability/extension 校验、显式 `halo_plugin_init`/`halo_plugin_retire`、per-generation owner、`reconcile(previous, next)` 回滚、静态/动态一致性、插件自定义 sink/filter 回调。
- 宿主函数入口：`skl.halo.host` 提供函数 API，不再提供 `HostLog.h` 宏。

## 已知限制与待办

- EPCD/ABIX 的第三方静态包在多个共享镜像中重复携带警告（Linux 可运行；Mach-O/PE 需等待 workspace per-dependency linkage 或上游 shared 链接形态）。
- filter callback 超时后熔断，但极端挂死回调的线程终态仍依赖回调自行返回；是否允许卸载镜像由上层在超时错误上 fail-closed。
- 平台验证：Linux x86_64、Windows x86_64（MSVC）与 macOS aarch64（Apple Clang）全 workspace 6 members / 9 test programs 通过。Windows 下运行 `mcpp test` 需先将 `target/x86_64-windows-msvc/<hash>/bin` 加入 `PATH`（测试可执行文件自身的 DLL 依赖在 `main` 前解析）。
- 基准基线由 mtest release profile 生成（Linux/Windows KVM/macOS，mtest Bench + direct Quill 对照）；稳定对比前应固定 CPU 频率并串行运行，避免环境噪声影响回归判断。

## 许可证

请参阅 [`LICENSE`](LICENSE)。
