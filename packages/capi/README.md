# skl.halo.capi

HALO stable C ABI shared library (`libhalo-capi`).

## Header

```c
#include <SKL/HALO/CABI/Halo.h>
```

All exported symbols are prefixed with `halo_` and declared in `include/SKL/HALO/CABI/Halo.h`. The exact Unix export map lives in `abi/exports.txt` and is passed to mcpp via `exports = "abi/exports.txt"`; on MSVC the header's `__declspec(dllexport)` declarations are authoritative (`windows_auto_export = true`).

## ABI rules

- Descriptors start with `abi_version` and `struct_size`; mismatches are rejected with EPCD status `HALO_ERROR_DOMAIN_ID` / `HALO_ERROR_ABI_MISMATCH`.
- Status is a 16-byte record: `domain == 0 && value == 0` is success; failures carry the HALO EPCD domain (`0x1004000000000001`) and a `halo_error_code`.
- Handles (`halo_logger_id`, `halo_sink_id`, `halo_filter_id`) are opaque 64-bit IDs with generation validation; stale handles fail closed.
- `halo_arg` supports fixed slots only: `INT64`, `UINT64`, `FLOAT64`, `BOOL`, `STRING`. At most `HALO_MAX_LOG_ARGS` (8) arguments per call.
- Format strings currently accept `{}` placeholders and `{{` / `}}` literal escapes. Format specs (`{:...}`) and placeholder/argument count mismatches return `HALO_ERROR_INVALID_ARGUMENT`.
- Limits: format 4096 bytes, each string argument 4096 bytes, formatted message 65536 bytes; over-limit messages return `HALO_ERROR_MESSAGE_TOO_LARGE`.
- Input strings are `data + size` spans borrowed only for the duration of the call. The host kernel formats and copies the event into the async queue before returning; callers may reuse buffers immediately.
- `halo_log_preformatted` treats bytes as opaque text (no format expansion).
- `halo_filter_desc` keeps the original 88-byte rule prefix and appends callback-filter fields. `kind = HALO_FILTER_KIND_CALLBACK` installs `callback`; it receives a borrowed `halo_filter_event` (`level`, `logger_name`, `tags`, `message`, `timestamp`) and returns nonzero to keep the event, zero to drop it. `timeout_ms` defaults to 100 ms; a timed-out callback opens a circuit breaker and subsequent events are dropped without reinvoking it. Older callers with the smaller `struct_size` continue to use the rule fields.
- `halo_log` validates and copies the template/argument snapshot on the caller and formats through a Quill deferred codec on the backend worker. CRITICAL still formats synchronously for the host emergency lane.
- `CRITICAL` events route through the host emergency lane and bypass normal queue/filters/quota.
- `halo_host_api_init` returns a versioned function pointer table for plugin-style consumers; the table embeds the opaque runtime pointer and never exposes Quill or C++ types.

## Export check

```sh
mcpp build
python3 scripts/check_abi_surfaces.py
```

The script verifies that `abi/exports.txt` matches the declarations in `Halo.h`, that `libhalo-capi.so` exports only those `halo_*` symbols, rejects C++ mangling leaks, and loads the shared library standalone with `RTLD_NOW`.
