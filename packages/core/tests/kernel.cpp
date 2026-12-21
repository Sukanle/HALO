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

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

import std.compat;

import skl.halo;
import skl.halo.host;
import skl.epcd;
import mcpplibs.mtest;

using namespace std::chrono_literals;
using mcpplibs::mtest::expect;
using mcpplibs::mtest::fatal;
using mcpplibs::mtest::tag;
using mcpplibs::mtest::UTest;

namespace {

namespace fs = std::filesystem;

std::string read_file(const fs::path &path) {
    std::ifstream input{path, std::ios::binary};
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

bool contains(const std::string &text, std::string_view needle) { return text.find(needle) != std::string::npos; }

fs::path fresh_dir(std::string_view name) {
    auto path = fs::path{"/tmp/opencode"} / ("halo_" + std::string{name});
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path, ec);
    return path;
}

skl::halo::SinkDesc file_sink(std::string name, fs::path path, bool append = false) {
    skl::halo::SinkDesc desc;
    desc.name = std::move(name);
    desc.kind = skl::halo::SinkDesc::Kind::file;
    desc.path = path.string();
    desc.append = append;
    return desc;
}

}   // namespace

UTest case_basic{"halo.basic.file", tag{"[halo][kernel]"}, [] {
                     auto dir = fresh_dir("basic");
                     auto log_path = dir / "app.log";

                     auto config = skl::halo::Config{};
                     config.log_pattern = "%(logger) %(log_level) [%(tags)] %(message)";
                     auto created = skl::halo::Runtime::create(std::move(config));
                     expect(fatal(static_cast<bool>(created)));
                     auto runtime = std::move(created).value();
                     expect(fatal(runtime->start().ok()));

                     auto sink_id = runtime->create_sink(file_sink("file", log_path));
                     expect(fatal(static_cast<bool>(sink_id)));

                     skl::halo::LoggerDesc logger_desc;
                     logger_desc.name = "host.app";
                     logger_desc.level = skl::halo::Level::trace;
                     logger_desc.sink_names = {"file"};

                     auto logger_result = runtime->create_logger(logger_desc);
                     expect(fatal(static_cast<bool>(logger_result)));
                     auto logger = logger_result.value();
                     expect(fatal(logger.valid()));
                     expect(fatal(logger.should_log(skl::halo::Level::trace)));

                     expect(fatal(skl::halo::host::log_info(logger, "boot", "hello {}", 42)));
                     expect(fatal(skl::halo::host::log_debug(logger, "boot", "debug {}", 7)));
                     expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

                     auto text = read_file(log_path);
                     expect(fatal(contains(text, "host.app")));
                     expect(fatal(contains(text, "hello 42")));
                     expect(fatal(contains(text, "debug 7")));
                     expect(fatal(contains(text, "[boot]")));

                     expect(runtime->set_level(logger.id(), skl::halo::Level::warn).ok());
                     expect(!logger.should_log(skl::halo::Level::info));
                     expect(!skl::halo::host::log_info(logger, "boot", "suppressed"));
                     expect(fatal(skl::halo::host::log_warn(logger, "boot", "warn {}", 9)));
                     expect(fatal(runtime->flush(skl::halo::FlushScope::one(logger.id()), 2'000ms).ok()));

                     auto text_after = read_file(log_path);
                     expect(fatal(!contains(text_after, "suppressed")));
                     expect(fatal(contains(text_after, "warn 9")));

                     auto snapshot = runtime->stats();
                     expect(fatal(!snapshot.loggers.empty()));
                     bool found_stats = false;
                     for (const auto &entry : snapshot.loggers) {
                         if (entry.name == "host.app") {
                             found_stats = true;
                             expect(fatal(entry.accepted >= 3));
                             expect(fatal(entry.filtered >= 1));
                         }
                     }
                     expect(fatal(found_stats));

                     auto effective = runtime->effective_level(logger.id());
                     expect(fatal(static_cast<bool>(effective)));
                     expect(fatal(effective.value() == skl::halo::Level::warn));

                     expect(fatal(runtime->destroy_logger(logger.id()).ok()));
                     expect(fatal(!logger.valid()));
                     expect(fatal(!logger.should_log(skl::halo::Level::error)));

                     expect(fatal(runtime->shutdown(2'000ms).ok()));
                     expect(fatal(!runtime->is_running()));
                 }};

UTest case_defaults_and_conflicts{
    "halo.defaults.conflicts", tag{"[halo][kernel]"}, [] {
        skl::halo::Config config;
        skl::halo::SinkDesc null_sink;
        null_sink.name = "null";
        null_sink.kind = skl::halo::SinkDesc::Kind::null_sink;
        config.default_sinks.push_back(null_sink);

        auto created = skl::halo::Runtime::create(std::move(config));
        expect(fatal(static_cast<bool>(created)));
        auto runtime = std::move(created).value();
        expect(fatal(runtime->start().ok()));

        auto second = skl::halo::Runtime::create(skl::halo::Config{});
        expect(fatal(!second));
        const auto error = second.error();
        expect(fatal(error.domain == skl::halo::HaloError_domain.descriptor.domain));
        expect(fatal(error.value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::already_initialized)));

        skl::halo::LoggerDesc desc;
        desc.name = "host.default";
        desc.level = skl::halo::Level::info;
        auto logger_result = runtime->create_logger(desc);
        expect(fatal(static_cast<bool>(logger_result)));
        auto logger = logger_result.value();

        auto duplicate = runtime->create_logger(desc);
        expect(fatal(!duplicate));
        expect(fatal(duplicate.error().value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::conflict)));

        desc.name = "host.parent";
        auto parent_result = runtime->create_logger(desc);
        expect(fatal(static_cast<bool>(parent_result)));
        auto child_desc = desc;
        child_desc.name = "host.child";
        child_desc.parent = "missing.parent";
        auto missing = runtime->create_logger(child_desc);
        expect(fatal(!missing));
        expect(fatal(missing.error().value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::not_found)));

        expect(fatal(skl::halo::host::log_info(logger, "", "null sink {}", 1)));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

        auto id = logger.id();
        expect(fatal(runtime->destroy_logger(id).ok()));
        auto stale = runtime->destroy_logger(id);
        expect(fatal(!stale));

        auto replacement_desc = desc;
        replacement_desc.name = "host.default";
        auto replacement = runtime->create_logger(replacement_desc);
        expect(fatal(static_cast<bool>(replacement)));
        auto reused = runtime->destroy_logger(id);
        expect(fatal(!reused));
        expect(
            fatal(reused.error().value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::stale_generation)));

        expect(fatal(runtime->shutdown(2'000ms).ok()));
    }};

UTest case_callback_filter{
    "halo.callback.filter", tag{"[halo][kernel]"}, [] {
        std::mutex mutex;
        std::vector<std::string> lines;

        auto config = skl::halo::Config{};
        auto created = skl::halo::Runtime::create(std::move(config));
        expect(fatal(static_cast<bool>(created)));
        auto runtime = std::move(created).value();
        expect(fatal(runtime->start().ok()));

        skl::halo::SinkDesc sink_desc;
        sink_desc.name = "callback";
        sink_desc.kind = skl::halo::SinkDesc::Kind::callback;
        sink_desc.callback = [&](std::string_view line) {
            std::lock_guard<std::mutex> lock{mutex};
            lines.emplace_back(line);
        };
        auto sink_id = runtime->create_sink(std::move(sink_desc));
        expect(fatal(static_cast<bool>(sink_id)));

        skl::halo::LoggerDesc logger_desc;
        logger_desc.name = "host.filter";
        logger_desc.level = skl::halo::Level::trace;
        logger_desc.sink_names = {"callback"};
        auto logger_result = runtime->create_logger(logger_desc);
        expect(fatal(static_cast<bool>(logger_result)));
        auto logger = logger_result.value();

        skl::halo::FilterDesc filter;
        filter.name = "tag.keep";
        filter.logger_prefix = "host.filter";
        filter.required_tag = "keep";
        auto filter_id = runtime->create_filter(std::move(filter));
        expect(fatal(static_cast<bool>(filter_id)));

        expect(fatal(skl::halo::host::log_info(logger, "drop", "hidden message")));
        expect(fatal(skl::halo::host::log_info(logger, "keep", "visible message")));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

        std::vector<std::string> snapshot;
        {
            std::lock_guard<std::mutex> lock{mutex};
            snapshot = lines;
        }
        expect(fatal(snapshot.size() == 1));
        if (!snapshot.empty()) {
            expect(fatal(snapshot.front().find("visible message") != std::string::npos));
        }

        expect(fatal(runtime->destroy_filter(filter_id.value()).ok()));
        expect(fatal(skl::halo::host::log_info(logger, "drop", "now visible")));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
        {
            std::lock_guard<std::mutex> lock{mutex};
            expect(fatal(lines.size() == 2));
        }

        // A sink referenced by a logger cannot be removed first.
        auto remove_used = runtime->destroy_sink(sink_id.value());
        expect(fatal(!remove_used));
        expect(fatal(remove_used.error().value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::conflict)));

        // A filter scoped to another logger prefix must not affect this logger.
        skl::halo::FilterDesc scoped;
        scoped.name = "other.logger.tag";
        scoped.logger_prefix = "other.";
        scoped.required_tag = "only-other";
        auto scoped_id = runtime->create_filter(std::move(scoped));
        expect(fatal(static_cast<bool>(scoped_id)));
        expect(fatal(skl::halo::host::log_info(logger, "drop", "still visible for host.filter")));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
        {
            std::lock_guard<std::mutex> lock{mutex};
            expect(fatal(lines.size() == 3));
        }
        expect(fatal(runtime->destroy_filter(scoped_id.value()).ok()));

        expect(fatal(runtime->shutdown(2'000ms).ok()));
    }};

UTest case_rotating_file{"halo.sink.rotating", tag{"[halo][kernel]"}, [] {
                             auto dir = fresh_dir("rotating");
                             auto log_path = dir / "rot.log";

                             auto created = skl::halo::Runtime::create(skl::halo::Config{});
                             expect(fatal(static_cast<bool>(created)));
                             auto runtime = std::move(created).value();
                             expect(fatal(runtime->start().ok()));

                             skl::halo::SinkDesc sink_desc;
                             sink_desc.name = "rotating";
                             sink_desc.kind = skl::halo::SinkDesc::Kind::rotating_file;
                             sink_desc.path = log_path.string();
                             sink_desc.append = false;
                             sink_desc.max_file_size = 512;
                             sink_desc.max_backup_files = 2;
                             auto sink_id = runtime->create_sink(std::move(sink_desc));
                             expect(fatal(static_cast<bool>(sink_id)));

                             skl::halo::LoggerDesc logger_desc;
                             logger_desc.name = "host.rotating";
                             logger_desc.level = skl::halo::Level::trace;
                             logger_desc.sink_names = {"rotating"};
                             auto logger_result = runtime->create_logger(logger_desc);
                             expect(fatal(static_cast<bool>(logger_result)));
                             auto logger = logger_result.value();

                             for (int i = 0; i < 40; ++i) {
                                 auto message = std::string(160, 'x') + std::to_string(i);
                                 expect(fatal(skl::halo::host::log_warn(logger, "rot", "{}", message)));
                             }
                             expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

                             expect(fatal(fs::exists(log_path)));
                             expect(fatal(fs::exists(dir / "rot.1.log")));
                             expect(fatal(runtime->shutdown(2'000ms).ok()));
                         }};

UTest case_reconfigure{"halo.reconfigure", tag{"[halo][kernel]"}, [] {
                           auto dir = fresh_dir("reconfigure");
                           auto first_path = dir / "first.log";
                           auto moved_path = dir / "moved.log";
                           auto other_path = dir / "other.log";

                           auto created = skl::halo::Runtime::create(skl::halo::Config{});
                           expect(fatal(static_cast<bool>(created)));
                           auto runtime = std::move(created).value();
                           expect(fatal(runtime->start().ok()));

                           auto app_sink = runtime->create_sink(file_sink("app", first_path));
                           expect(fatal(static_cast<bool>(app_sink)));
                           auto other_sink = runtime->create_sink(file_sink("other", other_path));
                           expect(fatal(static_cast<bool>(other_sink)));

                           skl::halo::LoggerDesc logger_desc;
                           logger_desc.name = "host.reconfig";
                           logger_desc.level = skl::halo::Level::trace;
                           logger_desc.sink_names = {"app"};
                           auto logger_result = runtime->create_logger(logger_desc);
                           expect(fatal(static_cast<bool>(logger_result)));
                           auto logger = logger_result.value();
                           const auto stable_id = logger.id();

                           expect(fatal(skl::halo::host::log_info(logger, "phase", "first message")));
                           expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
                           expect(fatal(contains(read_file(first_path), "first message")));

                           auto moved_desc = file_sink("app", moved_path);
                           expect(fatal(runtime->reconfigure_sink(app_sink.value(), moved_desc).ok()));
                           expect(fatal(logger.valid()));
                           expect(fatal(logger.id() == stable_id));
                           expect(fatal(skl::halo::host::log_info(logger, "phase", "second message")));
                           expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
                           auto moved_text = read_file(moved_path);
                           expect(fatal(contains(moved_text, "second message")));
                           expect(fatal(!contains(moved_text, "first message")));

                           auto changed_logger = logger_desc;
                           changed_logger.sink_names = {"other"};
                           changed_logger.level = skl::halo::Level::warn;
                           expect(fatal(runtime->reconfigure_logger(stable_id, changed_logger).ok()));
                           expect(fatal(logger.valid()));
                           expect(fatal(logger.id() == stable_id));

                           expect(!skl::halo::host::log_info(logger, "phase", "suppressed after reconfigure"));
                           expect(fatal(skl::halo::host::log_warn(logger, "phase", "third message")));
                           expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
                           auto other_text = read_file(other_path);
                           expect(fatal(contains(other_text, "third message")));
                           expect(fatal(!contains(other_text, "suppressed after reconfigure")));
                           expect(fatal(!contains(read_file(moved_path), "third message")));

                           expect(fatal(runtime->destroy_sink(app_sink.value()).ok()));
                           expect(fatal(runtime->shutdown(2'000ms).ok()));
                       }};

UTest case_owner_quota{"halo.quota.owner", tag{"[halo][kernel]"}, [] {
                           skl::halo::Config config;
                           config.emergency_enabled = false;
                           skl::halo::OwnerQuotaDesc quota;
                           quota.owner = 7;
                           quota.max_events_per_second = 1;
                           quota.burst = 2;
                           config.owner_quotas.push_back(quota);

                           auto created = skl::halo::Runtime::create(std::move(config));
                           expect(fatal(static_cast<bool>(created)));
                           auto runtime = std::move(created).value();
                           expect(fatal(runtime->start().ok()));

                           skl::halo::SinkDesc null_sink;
                           null_sink.name = "null";
                           null_sink.kind = skl::halo::SinkDesc::Kind::null_sink;
                           expect(fatal(static_cast<bool>(runtime->create_sink(std::move(null_sink)))));

                           skl::halo::LoggerDesc desc;
                           desc.name = "host.quota";
                           desc.level = skl::halo::Level::trace;
                           desc.sink_names = {"null"};
                           desc.owner = 7;
                           auto logger_result = runtime->create_logger(desc);
                           expect(fatal(static_cast<bool>(logger_result)));
                           auto logger = logger_result.value();

                           expect(fatal(skl::halo::host::log_info(logger, "", "quota 1")));
                           expect(fatal(skl::halo::host::log_info(logger, "", "quota 2")));
                           expect(!skl::halo::host::log_info(logger, "", "quota 3"));
                           expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

                           auto snapshot = runtime->stats();
                           bool found = false;
                           for (const auto &entry : snapshot.loggers) {
                               if (entry.name == "host.quota") {
                                   found = true;
                                   expect(fatal(entry.quota_dropped >= 1));
                               }
                           }
                           expect(fatal(found));

                           expect(fatal(runtime->set_owner_quota(7, 0, 0).ok()));
                           expect(fatal(skl::halo::host::log_info(logger, "", "quota 3 after disable")));
                           expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
                           expect(fatal(runtime->shutdown(2'000ms).ok()));
                       }};

UTest case_critical_emergency{"halo.critical.emergency", tag{"[halo][kernel]"}, [] {
                                  auto dir = fresh_dir("emergency");
                                  auto emergency_path = dir / "EMERGENCY.log";
                                  auto normal_path = dir / "normal.log";

                                  skl::halo::Config config;
                                  config.emergency_path = emergency_path.string();
                                  config.emergency_queue_capacity = 8;
                                  auto created = skl::halo::Runtime::create(std::move(config));
                                  expect(fatal(static_cast<bool>(created)));
                                  auto runtime = std::move(created).value();
                                  expect(fatal(runtime->start().ok()));

                                  auto sink_id = runtime->create_sink(file_sink("normal", normal_path));
                                  expect(fatal(static_cast<bool>(sink_id)));

                                  skl::halo::LoggerDesc desc;
                                  desc.name = "host.emergency";
                                  desc.level = skl::halo::Level::off;
                                  desc.sink_names = {"normal"};
                                  auto logger_result = runtime->create_logger(desc);
                                  expect(fatal(static_cast<bool>(logger_result)));
                                  auto logger = logger_result.value();

                                  // CRITICAL still reaches the emergency lane while the normal logger is
                                  // disabled, and formatting happens before entering the lane.
                                  expect(fatal(skl::halo::host::log_critical(logger, "panic", "boom {}", 42)));
                                  expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

                                  auto text = read_file(emergency_path);
                                  expect(fatal(contains(text, "[CRITICAL] logger=host.emergency tags=panic boom 42")));
                                  expect(fatal(!contains(read_file(normal_path), "boom 42")));

                                  // More entries than the emergency ring capacity must still be kept.
                                  for (int i = 0; i < 300; ++i) {
                                      expect(fatal(skl::halo::host::log_critical(logger, "stress", "critical {}", i)));
                                  }
                                  expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

                                  auto snapshot = runtime->stats();
                                  expect(fatal(snapshot.emergency_written >= 301));

                                  auto emergency_text = read_file(emergency_path);
                                  std::size_t lines = 0;
                                  for (char c : emergency_text) {
                                      if (c == '\n') ++lines;
                                  }
                                  expect(fatal(lines == 301));

                                  expect(fatal(runtime->shutdown(2'000ms).ok()));
                              }};

UTest case_multi_sink_and_parent{
    "halo.routing.multi_sink_parent", tag{"[halo][kernel]"}, [] {
        auto dir = fresh_dir("multi_sink");
        auto log_path = dir / "multi.log";
        std::mutex mutex;
        std::vector<std::string> callback_lines;

        skl::halo::Config config;
        config.emergency_enabled = false;
        auto created = skl::halo::Runtime::create(std::move(config));
        expect(fatal(static_cast<bool>(created)));
        auto runtime = std::move(created).value();
        expect(fatal(runtime->start().ok()));

        auto file_id = runtime->create_sink(file_sink("file", log_path));
        expect(fatal(static_cast<bool>(file_id)));

        skl::halo::SinkDesc cb_desc;
        cb_desc.name = "errors_only";
        cb_desc.kind = skl::halo::SinkDesc::Kind::callback;
        cb_desc.min_level = skl::halo::Level::error;
        cb_desc.callback = [&](std::string_view line) {
            std::lock_guard<std::mutex> lock{mutex};
            callback_lines.emplace_back(line);
        };
        auto cb_id = runtime->create_sink(std::move(cb_desc));
        expect(fatal(static_cast<bool>(cb_id)));

        skl::halo::LoggerDesc parent_desc;
        parent_desc.name = "host.parent";
        parent_desc.level = skl::halo::Level::trace;
        parent_desc.sink_names = {"file", "errors_only"};
        auto parent_result = runtime->create_logger(parent_desc);
        expect(fatal(static_cast<bool>(parent_result)));
        auto parent = parent_result.value();

        // Child with empty sink_names inherits the parent's sink route.
        skl::halo::LoggerDesc child_desc;
        child_desc.name = "host.parent.child";
        child_desc.parent = "host.parent";
        child_desc.level = skl::halo::Level::trace;
        auto child_result = runtime->create_logger(child_desc);
        expect(fatal(static_cast<bool>(child_result)));
        auto child = child_result.value();

        expect(fatal(skl::halo::host::log_info(child, "child", "child info")));
        expect(fatal(skl::halo::host::log_error(child, "child", "child error")));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

        auto text = read_file(log_path);
        expect(fatal(contains(text, "child info")));
        expect(fatal(contains(text, "child error")));
        {
            std::lock_guard<std::mutex> lock{mutex};
            expect(fatal(callback_lines.size() == 1));
            if (!callback_lines.empty()) {
                expect(fatal(callback_lines.front().find("child error") != std::string::npos));
            }
        }
        (void)parent;
        expect(fatal(runtime->shutdown(2'000ms).ok()));
    }};

UTest case_owner_invalidate{
    "halo.owner.invalidate", tag{"[halo][kernel]"}, [] {
        auto dir = fresh_dir("owner");
        auto plugin_path = dir / "plugin.log";
        auto disabled = skl::halo::Config{};
        disabled.emergency_enabled = false;
        skl::halo::SinkDesc host_null;
        host_null.name = "host_null";
        host_null.kind = skl::halo::SinkDesc::Kind::null_sink;
        disabled.default_sinks.push_back(host_null);

        auto created = skl::halo::Runtime::create(std::move(disabled));
        expect(fatal(static_cast<bool>(created)));
        auto runtime = std::move(created).value();
        expect(fatal(runtime->start().ok()));

        auto plugin_sink_desc = file_sink("plugin_file", plugin_path);
        plugin_sink_desc.owner = 42;
        auto plugin_sink = runtime->create_sink(std::move(plugin_sink_desc));
        expect(fatal(static_cast<bool>(plugin_sink)));

        // Another owner cannot route to a plugin-owned sink.
        skl::halo::LoggerDesc foreign;
        foreign.name = "host.foreign";
        foreign.sink_names = {"plugin_file"};
        foreign.owner = 0;
        auto denied = runtime->create_logger(foreign);
        expect(fatal(!denied));
        expect(
            fatal(denied.error().value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::permission_denied)));

        skl::halo::LoggerDesc plugin_desc;
        plugin_desc.name = "plugin.alpha";
        plugin_desc.level = skl::halo::Level::trace;
        plugin_desc.sink_names = {"plugin_file"};
        plugin_desc.owner = 42;
        auto plugin_result = runtime->create_logger(plugin_desc);
        expect(fatal(static_cast<bool>(plugin_result)));
        auto plugin_logger = plugin_result.value();

        skl::halo::LoggerDesc host_desc;
        host_desc.name = "host.stays";
        host_desc.level = skl::halo::Level::trace;
        auto host_result = runtime->create_logger(host_desc);
        expect(fatal(static_cast<bool>(host_result)));
        auto host_logger = host_result.value();

        expect(fatal(skl::halo::host::log_info(plugin_logger, "", "plugin line")));
        expect(fatal(skl::halo::host::log_info(host_logger, "", "host line")));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

        expect(fatal(runtime->invalidate_owner(42).ok()));
        expect(fatal(!plugin_logger.valid()));
        expect(!skl::halo::host::log_info(plugin_logger, "", "after invalidate"));
        expect(fatal(host_logger.valid()));
        expect(fatal(skl::halo::host::log_info(host_logger, "", "host still works")));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));

        // Same owner can register a fresh generation after invalidation.
        auto fresh_sink_desc = file_sink("plugin_file", plugin_path, true);
        fresh_sink_desc.owner = 42;
        auto fresh_sink = runtime->create_sink(std::move(fresh_sink_desc));
        expect(fatal(static_cast<bool>(fresh_sink)));
        auto fresh_logger = runtime->create_logger(plugin_desc);
        expect(fatal(static_cast<bool>(fresh_logger)));
        expect(fatal(skl::halo::host::log_info(fresh_logger.value(), "", "fresh generation")));
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
        expect(fatal(contains(read_file(plugin_path), "fresh generation")));

        expect(fatal(runtime->shutdown(2'000ms).ok()));
    }};

UTest case_filter_timeout{"halo.filter.timeout_circuit", tag{"[halo][kernel]"}, [] {
                              auto dir = fresh_dir("filter_timeout");
                              auto log_path = dir / "filter.log";

                              skl::halo::Config config;
                              config.emergency_enabled = false;
                              auto created = skl::halo::Runtime::create(std::move(config));
                              expect(fatal(static_cast<bool>(created)));
                              auto runtime = std::move(created).value();
                              expect(fatal(runtime->start().ok()));
                              expect(fatal(static_cast<bool>(runtime->create_sink(file_sink("file", log_path)))));

                              skl::halo::LoggerDesc logger_desc;
                              logger_desc.name = "host.filter_timeout";
                              logger_desc.level = skl::halo::Level::trace;
                              logger_desc.sink_names = {"file"};
                              auto logger_result = runtime->create_logger(logger_desc);
                              expect(fatal(static_cast<bool>(logger_result)));
                              auto logger = logger_result.value();

                              std::atomic<int> calls{0};
                              std::atomic<bool> finished{false};
                              skl::halo::FilterDesc filter;
                              filter.name = "slow_callback";
                              filter.logger_prefix = "host.filter_timeout";
                              filter.timeout_ms = 20;
                              filter.callback = [&](std::string_view, skl::halo::Level, std::string_view,
                                                    std::string_view, std::uint64_t) -> bool {
                                  calls.fetch_add(1, std::memory_order_release);
                                  std::this_thread::sleep_for(120ms);
                                  finished.store(true, std::memory_order_release);
                                  return true;
                              };
                              expect(fatal(static_cast<bool>(runtime->create_filter(std::move(filter)))));

                              expect(fatal(skl::halo::host::log_info(logger, "", "first")));
                              expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 500ms).ok()));
                              expect(fatal(calls.load(std::memory_order_acquire) == 1));
                              expect(fatal(runtime->stats().filter_timeouts >= 1));
                              expect(fatal(!contains(read_file(log_path), "first")));

                              // The circuit is open: later events are rejected without calling the plugin callback.
                              expect(fatal(skl::halo::host::log_info(logger, "", "second")));
                              expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 500ms).ok()));
                              expect(fatal(calls.load(std::memory_order_acquire) == 1));
                              expect(fatal(!contains(read_file(log_path), "second")));

                              while (!finished.load(std::memory_order_acquire))
                                  std::this_thread::yield();
                              expect(fatal(runtime->shutdown(2'000ms).ok()));
                          }};

UTest case_callback_shutdown_bounded{
    "halo.callback.shutdown_bounded", tag{"[halo][kernel]"}, [] {
        skl::halo::Config config;
        config.emergency_enabled = false;
        auto created = skl::halo::Runtime::create(std::move(config));
        expect(fatal(static_cast<bool>(created)));
        auto runtime = std::move(created).value();
        expect(fatal(runtime->start().ok()));

        std::atomic<bool> started{false};
        std::atomic<bool> finished{false};
        skl::halo::SinkDesc slow;
        slow.name = "slow_shutdown";
        slow.kind = skl::halo::SinkDesc::Kind::callback;
        slow.callback = [&](std::string_view) {
            started.store(true, std::memory_order_release);
            std::this_thread::sleep_for(250ms);
            finished.store(true, std::memory_order_release);
        };
        expect(fatal(static_cast<bool>(runtime->create_sink(std::move(slow)))));

        skl::halo::LoggerDesc logger_desc;
        logger_desc.name = "host.slow_shutdown";
        logger_desc.level = skl::halo::Level::trace;
        logger_desc.sink_names = {"slow_shutdown"};
        auto logger_result = runtime->create_logger(logger_desc);
        expect(fatal(static_cast<bool>(logger_result)));
        auto logger = logger_result.value();

        expect(fatal(skl::halo::host::log_info(logger, "", "blocked in callback")));
        while (!started.load(std::memory_order_acquire))
            std::this_thread::yield();

        const auto begin = std::chrono::steady_clock::now();
        const auto shutdown_status = runtime->shutdown(40ms);
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        expect(fatal(!shutdown_status.ok()));
        expect(
            fatal(shutdown_status.error().value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::timeout)));
        expect(fatal(elapsed < 200ms));

        while (!finished.load(std::memory_order_acquire))
            std::this_thread::yield();
        std::this_thread::sleep_for(10ms);
    }};

UTest case_callback_isolation{
    "halo.callback.isolation", tag{"[halo][kernel]"}, [] {
        auto dir = fresh_dir("callback_isolation");
        auto log_path = dir / "fast.log";
        std::atomic<bool> entered{false};
        std::atomic<bool> finished{false};

        skl::halo::Config config;
        config.emergency_enabled = false;
        auto created = skl::halo::Runtime::create(std::move(config));
        expect(fatal(static_cast<bool>(created)));
        auto runtime = std::move(created).value();
        expect(fatal(runtime->start().ok()));

        expect(fatal(static_cast<bool>(runtime->create_sink(file_sink("fast_file", log_path)))));

        skl::halo::SinkDesc slow;
        slow.name = "slow";
        slow.kind = skl::halo::SinkDesc::Kind::callback;
        slow.callback = [&](std::string_view) {
            entered.store(true, std::memory_order_release);
            std::this_thread::sleep_for(300ms);
            finished.store(true, std::memory_order_release);
        };
        expect(fatal(static_cast<bool>(runtime->create_sink(std::move(slow)))));

        skl::halo::LoggerDesc slow_logger_desc;
        slow_logger_desc.name = "host.slow";
        slow_logger_desc.level = skl::halo::Level::trace;
        slow_logger_desc.sink_names = {"slow"};
        auto slow_logger_result = runtime->create_logger(slow_logger_desc);
        expect(fatal(static_cast<bool>(slow_logger_result)));
        auto slow_logger = slow_logger_result.value();

        skl::halo::LoggerDesc fast_logger_desc;
        fast_logger_desc.name = "host.fast";
        fast_logger_desc.level = skl::halo::Level::trace;
        fast_logger_desc.sink_names = {"fast_file"};
        auto fast_logger_result = runtime->create_logger(fast_logger_desc);
        expect(fatal(static_cast<bool>(fast_logger_result)));
        auto fast_logger = fast_logger_result.value();

        expect(fatal(skl::halo::host::log_info(slow_logger, "", "slow line")));
        while (!entered.load(std::memory_order_acquire))
            std::this_thread::yield();
        expect(fatal(skl::halo::host::log_info(fast_logger, "", "fast line")));

        // A logger-scoped flush is not blocked by an unrelated slow callback sink.
        expect(fatal(runtime->flush(skl::halo::FlushScope::one(fast_logger.id()), 200ms).ok()));
        expect(fatal(contains(read_file(log_path), "fast line")));

        // Global flush observes the slow callback and returns timeout while it is in flight.
        auto timed_out = runtime->flush(skl::halo::FlushScope::all(), 20ms);
        expect(fatal(!timed_out));
        expect(fatal(timed_out.error().value == static_cast<skl::epcd::ErrorValue>(skl::halo::HaloError::timeout)));

        while (!finished.load(std::memory_order_acquire))
            std::this_thread::yield();
        expect(fatal(runtime->flush(skl::halo::FlushScope::all(), 2'000ms).ok()));
        expect(fatal(runtime->shutdown(2'000ms).ok()));
    }};

UTest case_restart_process_scope{"halo.lifecycle.restart", tag{"[halo][kernel]"}, [] {
                                     {
                                         auto created = skl::halo::Runtime::create(skl::halo::Config{});
                                         expect(fatal(static_cast<bool>(created)));
                                         auto runtime = std::move(created).value();
                                         expect(fatal(runtime->start().ok()));
                                         expect(fatal(runtime->shutdown(1'000ms).ok()));
                                     }
                                     auto created = skl::halo::Runtime::create(skl::halo::Config{});
                                     expect(fatal(static_cast<bool>(created)));
                                     auto runtime = std::move(created).value();
                                     expect(fatal(runtime->start().ok()));
                                     expect(fatal(runtime->shutdown(1'000ms).ok()));
                                 }};
