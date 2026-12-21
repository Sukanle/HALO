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

// A C++ plugin-style consumer: it includes only the stable C ABI header,
// receives the host function table and never imports Quill or the C++ core.

#include <SKL/HALO/CABI/Halo.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

halo_string_view view(std::string const &text) { return halo_string_view{text.data(), text.size()}; }

std::string read_file(char const *path) {
    std::ifstream input{path, std::ios::binary};
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

}  // namespace

int main() {
    std::error_code directory_error;
    std::filesystem::create_directories("/tmp/opencode", directory_error);
    char const *path = "/tmp/opencode/halo_capi_cpp_plugin.log";
    std::remove(path);

    halo_config config{};
    config.abi_version = HALO_CAPI_ABI_VERSION;
    config.struct_size = sizeof(config);
    config.emergency_enabled = 0;

    halo_runtime *runtime = nullptr;
    if (!halo_status_ok(halo_runtime_create(&config, &runtime)) || runtime == nullptr) return 1;
    if (!halo_status_ok(halo_runtime_start(runtime))) return 2;

    halo_host_api api{};
    if (!halo_status_ok(halo_host_api_init(runtime, &api))) return 3;
    if (api.abi_version != HALO_CAPI_ABI_VERSION || api.struct_size != sizeof(halo_host_api)) return 4;
    if (api.runtime == nullptr || api.log == nullptr || api.register_logger == nullptr) return 5;

    halo_sink_desc sink{};
    sink.abi_version = HALO_CAPI_ABI_VERSION;
    sink.struct_size = sizeof(sink);
    sink.kind = HALO_SINK_CALLBACK;
    std::string captured;
    sink.name = halo_string_view{"plugin_cb", 9};
    sink.callback_context = &captured;
    sink.callback_write = [](void *context, char const *data, size_t size) {
        auto *out = static_cast<std::string *>(context);
        out->append(data, size);
    };
    sink.min_level = HALO_LEVEL_TRACE;
    halo_sink_id sink_id = 0;
    if (!halo_status_ok(api.register_sink(api.runtime, &sink, &sink_id)) || sink_id == 0) return 6;

    halo_string_view names[] = {{"plugin_cb", 9}};
    halo_logger_desc logger{};
    logger.abi_version = HALO_CAPI_ABI_VERSION;
    logger.struct_size = sizeof(logger);
    logger.name = halo_string_view{"plugin.consumer", 15};
    logger.sink_names = names;
    logger.sink_count = 1;
    logger.level = HALO_LEVEL_TRACE;
    logger.flags = HALO_LOGGER_FLAG_INHERIT_DEFAULT_SINKS;
    halo_logger_id logger_id = 0;
    if (!halo_status_ok(api.register_logger(api.runtime, &logger, &logger_id))) return 7;

    // The borrowed argument must be copied before log returns.
    std::string borrowed = "first";
    halo_arg arg{};
    arg.kind = HALO_ARG_STRING;
    arg.value.string_value = view(borrowed);
    if (!halo_status_ok(api.log(api.runtime, logger_id, HALO_LEVEL_INFO, halo_string_view{"plug", 4},
                                halo_string_view{"msg {}", 6}, &arg, 1))) {
        return 8;
    }
    borrowed.assign("mutated-after-return");

    auto const preformatted = api.log_preformatted(api.runtime, logger_id, HALO_LEVEL_ERROR,
                                                   halo_string_view{"plug", 4}, halo_string_view{"err {}", 6});
    if (!halo_status_ok(preformatted)) return 9;

    if (!halo_status_ok(api.runtime_flush(api.runtime, 2000))) return 10;
    if (captured.find("msg first") == std::string::npos) return 11;
    if (captured.find("mutated-after-return") != std::string::npos) return 12;
    if (captured.find("err {}") == std::string::npos) return 13;

    // Also verify the format mismatch error survives the function table path.
    std::string const bad_format = "{}";
    halo_status bad = api.log(api.runtime, logger_id, HALO_LEVEL_INFO, halo_string_view{}, view(bad_format), nullptr, 0);
    if (halo_status_ok(bad) || bad.domain != HALO_ERROR_DOMAIN_ID ||
        bad.value != HALO_ERROR_INVALID_ARGUMENT) {
        return 14;
    }

    if (!halo_status_ok(halo_runtime_shutdown(runtime, 2000))) return 15;
    halo_runtime_destroy(runtime);
    return 0;
}
