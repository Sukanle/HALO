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

module;

#include <cstdio>

module skl.halo;

import std.compat;
import skl.epcd;
import skl.halo.detail;

namespace skl::halo {

struct HaloDeferredArg {
    LogArg::Kind kind = LogArg::Kind::int64;
    std::int64_t int64_value = 0;
    std::uint64_t uint64_value = 0;
    double float64_value = 0.0;
    bool bool_value = false;
    std::string string_value;
};

// Owned snapshot of a runtime-formatted call. Quill's deferred codec copies it
// into the queue and our fmtquill formatter runs on the backend worker.
struct HaloDeferredMessage {
    std::string format;
    std::array<HaloDeferredArg, 8> args;
    std::uint32_t arg_count = 0;
};

[[nodiscard]] skl::epcd::Status format_deferred_message(HaloDeferredMessage const &message,
                                                        std::string &out) noexcept;

}  // namespace skl::halo

namespace fmtquill {

template<>
struct formatter<skl::halo::HaloDeferredMessage> {
    constexpr auto parse(fmtquill::format_parse_context &ctx) { return ctx.begin(); }

    auto format(skl::halo::HaloDeferredMessage const &message, fmtquill::format_context &ctx) const {
        std::string out;
        auto const status = skl::halo::format_deferred_message(message, out);
        if (!status.ok()) out = "[HALO format error]";
        return fmtquill::format_to(ctx.out(), "{}", out);
    }
};

}  // namespace fmtquill

namespace quill {

template<>
struct Codec<skl::halo::HaloDeferredMessage>
    : DeferredFormatCodec<skl::halo::HaloDeferredMessage> {};

}  // namespace quill

namespace skl::halo {
namespace {

using skl::epcd::Error;
using skl::epcd::Result;
using skl::epcd::Status;

std::atomic<bool> g_runtime_active{false};

Error halo_error(HaloError code) noexcept {
    return make_error(code);
}

constexpr std::uint8_t KIND_LOGGER = 1;
constexpr std::uint8_t KIND_SINK = 2;
constexpr std::uint8_t KIND_FILTER = 3;

constexpr std::uint64_t pack_handle(std::uint8_t kind, std::uint32_t index, std::uint32_t generation) noexcept {
    return (static_cast<std::uint64_t>(kind) << 56) | (static_cast<std::uint64_t>(generation) << 24) |
           static_cast<std::uint64_t>(index);
}

struct HandleParts {
    std::uint8_t kind = 0;
    std::uint32_t index = 0;
    std::uint32_t generation = 0;
};

constexpr HandleParts unpack_handle(std::uint64_t handle) noexcept {
    return HandleParts{
        static_cast<std::uint8_t>((handle >> 56) & 0XFFu),
        static_cast<std::uint32_t>(handle & 0X00FFFFFFu),
        static_cast<std::uint32_t>((handle >> 24) & 0XFFFFFFFFu),
    };
}

template<typename T>
struct Slot {
    bool used = false;
    std::uint32_t generation = 0;
    std::shared_ptr<T> object;
};

constexpr quill::LogLevel to_quill_level(Level level) noexcept {
    switch (level) {
        case Level::trace:
            return quill::LogLevel::TraceL3;
        case Level::debug:
            return quill::LogLevel::Debug;
        case Level::info:
            return quill::LogLevel::Info;
        case Level::warn:
            return quill::LogLevel::Warning;
        case Level::error:
            return quill::LogLevel::Error;
        case Level::critical:
            return quill::LogLevel::Critical;
        case Level::off:
        default:
            return quill::LogLevel::None;
    }
}

constexpr Level from_quill_level(quill::LogLevel level) noexcept {
    switch (level) {
        case quill::LogLevel::TraceL3:
        case quill::LogLevel::TraceL2:
        case quill::LogLevel::TraceL1:
            return Level::trace;
        case quill::LogLevel::Debug:
            return Level::debug;
        case quill::LogLevel::Info:
        case quill::LogLevel::Notice:
            return Level::info;
        case quill::LogLevel::Warning:
            return Level::warn;
        case quill::LogLevel::Error:
            return Level::error;
        case quill::LogLevel::Critical:
            return Level::critical;
        case quill::LogLevel::Backtrace:
        case quill::LogLevel::None:
        default:
            return Level::trace;
    }
}

struct SinkMetrics {
    std::atomic<std::uint64_t> written{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> errors{0};
};

struct FilterState {
    mutable std::mutex mutex;
    std::shared_ptr<const std::vector<FilterDesc>> filters =
        std::make_shared<const std::vector<FilterDesc>>();
};

// Runs a plugin callback-filter on its own worker so a slow callback cannot
// hold the Quill backend indefinitely. Once a call exceeds its timeout the
// gate opens (circuit breaker) and rejects subsequent events without invoking
// plugin code again.
class CallbackFilterGate {
public:
    CallbackFilterGate(FilterCallback callback, std::uint32_t timeout_ms,
                       std::shared_ptr<std::atomic<std::uint64_t>> timeout_counter)
        : state_(std::make_shared<State>())
        , timeout_(std::chrono::milliseconds{timeout_ms == 0 ? 100u : timeout_ms})
        , timeouts_(std::move(timeout_counter)) {
        state_->callback = std::move(callback);
        worker_ = std::thread([state = state_] { run(state); });
    }

    ~CallbackFilterGate() {
        {
            std::lock_guard<std::mutex> lock{state_->mutex};
            state_->stopping = true;
        }
        state_->condition.notify_all();
        if (worker_.joinable()) {
            bool finished = false;
            {
                std::lock_guard<std::mutex> lock{state_->mutex};
                finished = state_->finished;
            }
            if (finished) {
                worker_.join();
            } else {
                // A timed-out callback may still be inside plugin code. Detach
                // rather than blocking the host; the shared state stays alive
                // with the worker.
                worker_.detach();
            }
        }
    }

    [[nodiscard]] bool invoke(std::string_view logger_name, Level level, std::string_view tags,
                              std::string_view message, std::uint64_t timestamp) noexcept {
        if (open_.load(std::memory_order_acquire)) return false;
        try {
            auto job = std::make_shared<Job>();
            job->logger_name.assign(logger_name.data(), logger_name.size());
            job->tags.assign(tags.data(), tags.size());
            job->message.assign(message.data(), message.size());
            job->level = level;
            job->timestamp = timestamp;
            {
                std::lock_guard<std::mutex> lock{state_->mutex};
                if (state_->stopping || state_->busy || state_->has_job) {
                    open_.store(true, std::memory_order_release);
                    return false;
                }
                state_->job = job;
                state_->has_job = true;
                state_->busy = true;
            }
            state_->condition.notify_one();

            std::unique_lock<std::mutex> job_lock{job->mutex};
            bool const done = job->condition.wait_for(job_lock, timeout_, [&] { return job->done; });
            if (!done) {
                open_.store(true, std::memory_order_release);
                if (timeouts_) ++(*timeouts_);
                return false;
            }
            return job->result;
        } catch (...) {
            open_.store(true, std::memory_order_release);
            return false;
        }
    }

private:
    struct Job {
        std::string logger_name;
        std::string tags;
        std::string message;
        Level level = Level::trace;
        std::uint64_t timestamp = 0;
        std::mutex mutex;
        std::condition_variable condition;
        bool done = false;
        bool result = false;
    };

    struct State {
        FilterCallback callback;
        std::mutex mutex;
        std::condition_variable condition;
        std::shared_ptr<Job> job;
        bool has_job = false;
        bool busy = false;
        bool stopping = false;
        bool finished = false;
    };

    static void run(std::shared_ptr<State> state) noexcept {
        for (;;) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock<std::mutex> lock{state->mutex};
                state->condition.wait(lock, [&] { return state->stopping || state->has_job; });
                if (state->has_job) {
                    job = std::move(state->job);
                    state->has_job = false;
                } else if (state->stopping) {
                    state->finished = true;
                    state->condition.notify_all();
                    return;
                }
            }
            if (job) {
                bool result = false;
                if (state->callback) {
                    try {
                        result = state->callback(job->logger_name, job->level, job->tags, job->message,
                                                 job->timestamp);
                    } catch (...) {
                        result = false;
                    }
                }
                {
                    std::lock_guard<std::mutex> lock{job->mutex};
                    job->result = result;
                    job->done = true;
                }
                job->condition.notify_all();
                {
                    std::lock_guard<std::mutex> lock{state->mutex};
                    state->busy = false;
                    if (state->stopping) {
                        state->finished = true;
                        state->condition.notify_all();
                        return;
                    }
                }
            }
        }
    }

    std::shared_ptr<State> state_;
    std::chrono::milliseconds timeout_;
    std::shared_ptr<std::atomic<std::uint64_t>> timeouts_;
    std::atomic<bool> open_{false};
    std::thread worker_;
};

struct LoggerMetrics {
    std::atomic<std::uint64_t> accepted{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> filtered{0};
    std::atomic<std::uint64_t> quota_dropped{0};
};

class OwnerQuotaState {
public:
    struct Bucket {
        double tokens = 0.0;
        std::chrono::steady_clock::time_point updated{};
        std::uint64_t rate = 0;
        std::uint64_t burst = 0;
    };

    void configure(std::uint64_t owner, std::uint64_t rate, std::uint64_t burst) noexcept {
        try {
            std::lock_guard<std::mutex> lock{mutex_};
            if (rate == 0) {
                buckets_.erase(owner);
                configured_.store(buckets_.size(), std::memory_order_release);
                return;
            }
            auto effective_burst = burst == 0 ? rate : burst;
            if (effective_burst == 0) effective_burst = 1;
            Bucket bucket;
            bucket.tokens = static_cast<double>(effective_burst);
            bucket.updated = std::chrono::steady_clock::now();
            bucket.rate = rate;
            bucket.burst = effective_burst;
            buckets_[owner] = bucket;
            configured_.store(buckets_.size(), std::memory_order_release);
        } catch (...) {
        }
    }

    [[nodiscard]] bool consume(std::uint64_t owner) noexcept {
        // No owner quota configured: avoid taking the quota lock and hashing
        // the owner on every log call.
        if (configured_.load(std::memory_order_acquire) == 0) return true;
        try {
            std::lock_guard<std::mutex> lock{mutex_};
            auto it = buckets_.find(owner);
            if (it == buckets_.end()) return true;
            auto &bucket = it->second;
            auto const now = std::chrono::steady_clock::now();
            auto const elapsed = std::chrono::duration<double>(now - bucket.updated).count();
            if (elapsed > 0.0) {
                auto const refill = elapsed * static_cast<double>(bucket.rate);
                bucket.tokens = std::min(static_cast<double>(bucket.burst), bucket.tokens + refill);
                bucket.updated = now;
            }
            if (bucket.tokens >= 1.0) {
                bucket.tokens -= 1.0;
                return true;
            }
            return false;
        } catch (...) {
            return true;
        }
    }

private:
    std::mutex mutex_;
    std::unordered_map<std::uint64_t, Bucket> buckets_;
    std::atomic<std::size_t> configured_{0};
};

class EmergencyLane {
public:
    EmergencyLane() = default;
    ~EmergencyLane() { stop(); }

    EmergencyLane(EmergencyLane const &) = delete;
    EmergencyLane &operator=(EmergencyLane const &) = delete;

    bool start(Config const &config) {
        enabled_ = config.emergency_enabled;
        capacity_ = config.emergency_queue_capacity == 0 ? 1 : config.emergency_queue_capacity;
        if (!enabled_) return true;

        if (config.emergency_path.empty()) {
            file_ = stderr;
            owns_file_ = false;
        } else {
            auto parent = std::filesystem::path{config.emergency_path}.parent_path();
            if (!parent.empty()) std::filesystem::create_directories(parent);
            file_ = std::fopen(config.emergency_path.c_str(), "ab");
            if (file_ == nullptr) return false;
            owns_file_ = true;
        }

        stopping_ = false;
        worker_ = std::thread([this] { run(); });
        return true;
    }

    [[nodiscard]] bool emit(std::string_view line) noexcept {
        if (!enabled_ || file_ == nullptr) return false;
        bool direct = false;
        {
            std::lock_guard<std::mutex> lock{mutex_};
            if (stopping_) return false;
            if (queue_.size() < capacity_) {
                queue_.emplace_back(line);
                ++pending_;
                condition_.notify_one();
                return true;
            }
            direct = true;
        }
        if (direct) write_line(line);
        return true;
    }

    [[nodiscard]] bool flush(std::chrono::milliseconds timeout) noexcept {
        if (!enabled_) return true;
        std::unique_lock<std::mutex> lock{mutex_};
        return condition_.wait_for(lock, timeout, [&] { return pending_ == 0; });
    }

    void stop() noexcept {
        if (!enabled_) return;
        {
            std::lock_guard<std::mutex> lock{mutex_};
            if (stopping_) return;
            stopping_ = true;
        }
        condition_.notify_all();
        if (worker_.joinable()) {
            try {
                worker_.join();
            } catch (...) {
            }
        }
        std::lock_guard<std::mutex> io_lock{io_mutex_};
        if (owns_file_ && file_ != nullptr) {
            std::fflush(file_);
            std::fclose(file_);
        }
        file_ = nullptr;
    }

    [[nodiscard]] std::uint64_t written() const noexcept { return written_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t errors() const noexcept { return errors_.load(std::memory_order_acquire); }

private:
    void write_line(std::string_view line) noexcept {
        std::lock_guard<std::mutex> io_lock{io_mutex_};
        auto *target = file_ != nullptr ? file_ : stderr;
        auto const written = std::fwrite(line.data(), 1, line.size(), target);
        if (written == line.size()) {
            std::fputc('\n', target);
            std::fflush(target);
            ++written_;
            return;
        }
        ++errors_;
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    }

    void run() noexcept {
        for (;;) {
            std::string line;
            {
                std::unique_lock<std::mutex> lock{mutex_};
                condition_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
                if (queue_.empty()) {
                    if (stopping_) return;
                    continue;
                }
                line = std::move(queue_.front());
                queue_.pop_front();
            }
            write_line(line);
            {
                std::lock_guard<std::mutex> lock{mutex_};
                if (pending_ > 0) --pending_;
            }
            condition_.notify_all();
        }
    }

    bool enabled_ = false;
    bool owns_file_ = false;
    bool stopping_ = false;
    std::size_t capacity_ = 256;
    std::FILE *file_ = nullptr;
    std::mutex mutex_;
    std::mutex io_mutex_;
    std::condition_variable condition_;
    std::deque<std::string> queue_;
    std::size_t pending_ = 0;
    std::thread worker_;
    std::atomic<std::uint64_t> written_{0};
    std::atomic<std::uint64_t> errors_{0};
};

struct Binding {
    skl::halo::detail::QuillLogger *logger = nullptr;
    std::vector<std::shared_ptr<quill::Sink>> sinks;
};

struct LoggerControl {
    LoggerId id = 0;
    std::string name;
    std::string parent;
    std::string pattern;
    std::uint64_t owner = 0;
    std::atomic<bool> active{true};
    std::atomic<bool> rebuilding{false};
    std::atomic<std::uint8_t> threshold{static_cast<std::uint8_t>(Level::info)};
    std::shared_ptr<std::atomic<bool>> runtime_running;
    std::shared_ptr<LoggerMetrics> metrics = std::make_shared<LoggerMetrics>();
    std::shared_ptr<OwnerQuotaState> quota_state;
    std::shared_ptr<EmergencyLane> emergency;

    [[nodiscard]] std::shared_ptr<Binding> load_binding() const noexcept {
        try {
            std::lock_guard<std::mutex> lock{binding_mutex};
            return binding;
        } catch (...) {
            return {};
        }
    }

    [[nodiscard]] std::shared_ptr<Binding> load_binding_for_pin(void *&logger) const noexcept {
        try {
            std::lock_guard<std::mutex> lock{binding_mutex};
            if (!binding || binding->logger == nullptr) return {};
            logger = binding->logger;
            return binding;
        } catch (...) {
            return {};
        }
    }

    void store_binding(std::shared_ptr<Binding> value) noexcept {
        try {
            std::lock_guard<std::mutex> lock{binding_mutex};
            binding = std::move(value);
        } catch (...) {
        }
    }

    [[nodiscard]] std::shared_ptr<Binding> exchange_binding(std::shared_ptr<Binding> value) noexcept {
        try {
            std::lock_guard<std::mutex> lock{binding_mutex};
            auto old = std::move(binding);
            binding = std::move(value);
            return old;
        } catch (...) {
            return {};
        }
    }

private:
    mutable std::mutex binding_mutex;
    std::shared_ptr<Binding> binding;
};

struct BackendErrorCounter {
    std::atomic<std::uint64_t> count{0};
};

bool tag_list_contains(std::string_view tags, std::string_view required) noexcept {
    if (required.empty()) return true;
    if (tags.empty()) return false;

    std::size_t start = 0;
    while (start < tags.size()) {
        while (start < tags.size() && (tags[start] == ' ' || tags[start] == ',' || tags[start] == ';')) {
            ++start;
        }
        if (start >= tags.size()) break;
        std::size_t end = start;
        while (end < tags.size() && tags[end] != ' ' && tags[end] != ',' && tags[end] != ';') ++end;
        if (tags.substr(start, end - start) == required) return true;
        start = end;
    }
    return false;
}

bool filter_applies(FilterDesc const &desc, std::string_view sink_name, std::string_view logger_name) noexcept {
    if (!desc.logger_prefix.empty() && !logger_name.starts_with(desc.logger_prefix)) return false;
    if (!desc.sink_names.empty()) {
        bool sink_match = false;
        for (auto const &name : desc.sink_names) {
            if (name == sink_name) {
                sink_match = true;
                break;
            }
        }
        if (!sink_match) return false;
    }
    return true;
}

bool filter_passes(FilterDesc const &desc, Level level, std::string_view tags) noexcept {
    return level_rank(level) >= level_rank(desc.min_level) && tag_list_contains(tags, desc.required_tag);
}

class HaloPolicyFilter final : public quill::Filter {
public:
    HaloPolicyFilter(std::string filter_name, std::string sink_name, std::shared_ptr<FilterState> state)
        : quill::Filter(std::move(filter_name))
        , sink_name_(std::move(sink_name))
        , state_(std::move(state)) {}

    bool filter(quill::MacroMetadata const *metadata, std::uint64_t log_timestamp,
                std::string_view, std::string_view, std::string_view logger_name, quill::LogLevel log_level,
                std::string_view log_message, std::string_view) noexcept override {
        try {
            std::string_view tags;
            if (metadata != nullptr && metadata->tags() != nullptr) tags = metadata->tags();
            Level const level = from_quill_level(log_level);

            std::shared_ptr<const std::vector<FilterDesc>> filters;
            {
                std::lock_guard<std::mutex> lock{state_->mutex};
                filters = state_->filters;
            }
            for (auto const &desc : *filters) {
                if (!filter_applies(desc, sink_name_, logger_name)) continue;
                if (desc.callback) {
                    bool allowed = false;
                    if (desc.callback_gate) {
                        auto const gate = std::static_pointer_cast<CallbackFilterGate>(desc.callback_gate);
                        allowed = gate->invoke(logger_name, level, tags, log_message, log_timestamp);
                    } else {
                        try {
                            allowed = desc.callback(logger_name, level, tags, log_message, log_timestamp);
                        } catch (...) {
                            allowed = false;
                        }
                    }
                    if (!allowed) return false;
                } else if (!filter_passes(desc, level, tags)) {
                    return false;
                }
            }
            return true;
        } catch (...) {
            return true;
        }
    }

private:
    std::string sink_name_;
    std::shared_ptr<FilterState> state_;
};

class CallbackSink final : public quill::Sink {
    struct State {
        HostSinkCallback callback;
        std::shared_ptr<SinkMetrics> metrics;
        std::mutex mutex;
        std::condition_variable condition;
        std::deque<std::string> queue;
        std::size_t max_queue_size = 4096;
        bool stopping = false;
        bool abandoned = false;
        bool finished = false;
        std::atomic<std::uint64_t> enqueued{0};
        std::atomic<std::uint64_t> processed{0};
    };

public:
    CallbackSink(HostSinkCallback callback, std::shared_ptr<SinkMetrics> metrics)
        : state_(std::make_shared<State>()) {
        state_->callback = std::move(callback);
        state_->metrics = std::move(metrics);
        worker_ = std::thread([state = state_] { run(state); });
    }

    ~CallbackSink() override { (void)stop(std::chrono::milliseconds{0}); }

    CallbackSink(CallbackSink const &) = delete;
    CallbackSink &operator=(CallbackSink const &) = delete;

    void write_log(quill::MacroMetadata const *, std::uint64_t, std::string_view,
                   std::string_view, std::string const &, std::string_view,
                   quill::LogLevel, std::string_view, std::string_view,
                   std::vector<std::pair<std::string, std::string>> const *,
                   std::string_view log_message, std::string_view) override {
        std::lock_guard<std::mutex> lock{state_->mutex};
        if (state_->stopping || state_->abandoned || state_->queue.size() >= state_->max_queue_size) {
            ++state_->metrics->dropped;
            ++state_->enqueued;
            ++state_->processed;
            return;
        }
        state_->queue.emplace_back(log_message);
        ++state_->enqueued;
        state_->condition.notify_one();
    }

    void flush_sink() override {}

    [[nodiscard]] bool wait_idle(std::chrono::milliseconds timeout) {
        auto const target = state_->enqueued.load(std::memory_order_acquire);
        std::unique_lock<std::mutex> lock{state_->mutex};
        return state_->condition.wait_for(
            lock, timeout, [&] { return state_->processed.load(std::memory_order_acquire) >= target; });
    }

    // Returns true when the worker exited within the timeout. On timeout the
    // worker is abandoned and detached; any in-flight callback may still be
    // running in plugin code, so the caller must treat the plugin as unsafe to
    // unload.
    [[nodiscard]] bool stop(std::chrono::milliseconds timeout) noexcept {
        std::unique_lock<std::mutex> lock{state_->mutex};
        state_->stopping = true;
        state_->condition.notify_all();
        bool const done = state_->condition.wait_for(lock, timeout, [&] { return state_->finished; });
        if (done) {
            lock.unlock();
            if (worker_.joinable()) {
                try {
                    worker_.join();
                } catch (...) {
                }
            }
            return true;
        }
        state_->abandoned = true;
        state_->condition.notify_all();
        lock.unlock();
        if (worker_.joinable()) {
            try {
                worker_.detach();
            } catch (...) {
            }
        }
        return false;
    }

private:
    static void run(std::shared_ptr<State> state) noexcept {
        for (;;) {
            std::string message;
            {
                std::unique_lock<std::mutex> lock{state->mutex};
                state->condition.wait(lock, [&] { return state->stopping || !state->queue.empty(); });
                if (state->abandoned) {
                    while (!state->queue.empty()) {
                        state->queue.pop_front();
                        ++state->processed;
                    }
                    state->finished = true;
                    state->condition.notify_all();
                    return;
                }
                if (state->queue.empty()) {
                    if (state->stopping) {
                        state->finished = true;
                        state->condition.notify_all();
                        return;
                    }
                    continue;
                }
                message = std::move(state->queue.front());
                state->queue.pop_front();
            }

            try {
                if (state->callback) state->callback(message);
                ++state->metrics->written;
            } catch (...) {
                ++state->metrics->errors;
            }
            ++state->processed;
            state->condition.notify_all();
        }
    }

    std::shared_ptr<State> state_;
    std::thread worker_;
};

struct SinkEntry {
    SinkId id = 0;
    SinkDesc desc;
    std::shared_ptr<quill::Sink> sink;
    std::shared_ptr<CallbackSink> callback_sink;
    std::shared_ptr<SinkMetrics> metrics = std::make_shared<SinkMetrics>();
};

struct FilterEntry {
    FilterId id = 0;
    FilterDesc desc;
};

std::string make_quill_sink_name(std::string_view name, std::uint64_t serial) {
    return "skl.halo.sink." + std::string{name} + "." + std::to_string(serial);
}

void write_backend_error(std::string const &message) noexcept {
    try {
        std::fwrite(message.data(), 1, message.size(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    } catch (...) {
    }
}

constexpr std::size_t MAX_RUNTIME_MESSAGE_BYTES = 64u * 1024u;

Status format_runtime_message(std::string_view format, std::span<const LogArg> args,
                              std::string &out) noexcept {
    try {
        out.clear();
        std::size_t arg_index = 0;
        auto append = [&](std::string_view piece) -> bool {
            if (out.size() + piece.size() > MAX_RUNTIME_MESSAGE_BYTES) return false;
            out.append(piece.data(), piece.size());
            return true;
        };
        auto append_arg = [&](LogArg const &arg) -> Status {
            switch (arg.kind) {
                case LogArg::Kind::int64: {
                    char buffer[32];
                    auto const result = std::to_chars(buffer, buffer + sizeof(buffer), arg.int64_value);
                    if (result.ec != std::errc{}) return halo_error(HaloError::internal_error);
                    if (!append(std::string_view{buffer, static_cast<std::size_t>(result.ptr - buffer)})) {
                        return halo_error(HaloError::message_too_large);
                    }
                    return Status::success();
                }
                case LogArg::Kind::uint64: {
                    char buffer[32];
                    auto const result = std::to_chars(buffer, buffer + sizeof(buffer), arg.uint64_value);
                    if (result.ec != std::errc{}) return halo_error(HaloError::internal_error);
                    if (!append(std::string_view{buffer, static_cast<std::size_t>(result.ptr - buffer)})) {
                        return halo_error(HaloError::message_too_large);
                    }
                    return Status::success();
                }
                case LogArg::Kind::float64: {
                    char buffer[64];
                    auto const result = std::to_chars(buffer, buffer + sizeof(buffer), arg.float64_value);
                    if (result.ec != std::errc{}) return halo_error(HaloError::internal_error);
                    if (!append(std::string_view{buffer, static_cast<std::size_t>(result.ptr - buffer)})) {
                        return halo_error(HaloError::message_too_large);
                    }
                    return Status::success();
                }
                case LogArg::Kind::boolean:
                    if (!append(arg.bool_value ? "true" : "false")) {
                        return halo_error(HaloError::message_too_large);
                    }
                    return Status::success();
                case LogArg::Kind::string:
                    if (!append(arg.string_value)) {
                        return halo_error(HaloError::message_too_large);
                    }
                    return Status::success();
                default:
                    return halo_error(HaloError::invalid_argument);
            }
        };

        std::size_t i = 0;
        while (i < format.size()) {
            auto const c = format[i];
            if (c == '{') {
                if (i + 1 < format.size() && format[i + 1] == '{') {
                    if (!append("{")) return halo_error(HaloError::message_too_large);
                    i += 2;
                    continue;
                }
                auto const close = format.find('}', i + 1);
                if (close == std::string_view::npos || close != i + 1) {
                    return halo_error(HaloError::invalid_argument);
                }
                if (arg_index >= args.size()) return halo_error(HaloError::invalid_argument);
                auto const status = append_arg(args[arg_index++]);
                if (!status.ok()) return status;
                i = close + 1;
            } else if (c == '}') {
                if (i + 1 < format.size() && format[i + 1] == '}') {
                    if (!append("}")) return halo_error(HaloError::message_too_large);
                    i += 2;
                    continue;
                }
                return halo_error(HaloError::invalid_argument);
            } else {
                if (out.size() + 1 > MAX_RUNTIME_MESSAGE_BYTES) {
                    return halo_error(HaloError::message_too_large);
                }
                out.push_back(c);
                ++i;
            }
        }
        if (arg_index != args.size()) return halo_error(HaloError::invalid_argument);
        return Status::success();
    } catch (...) {
        return halo_error(HaloError::internal_error);
    }
}

}  // namespace

namespace {

Status validate_runtime_format(std::string_view format, std::size_t arg_count) noexcept {
    try {
        std::size_t count = 0;
        std::size_t i = 0;
        while (i < format.size()) {
            if (format[i] == '{') {
                if (i + 1 < format.size() && format[i + 1] == '{') {
                    i += 2;
                    continue;
                }
                auto const close = format.find('}', i + 1);
                if (close == std::string_view::npos || close != i + 1) {
                    return halo_error(HaloError::invalid_argument);
                }
                ++count;
                i = close + 1;
            } else if (format[i] == '}') {
                if (i + 1 < format.size() && format[i + 1] == '}') {
                    i += 2;
                    continue;
                }
                return halo_error(HaloError::invalid_argument);
            } else {
                ++i;
            }
        }
        if (count != arg_count) return halo_error(HaloError::invalid_argument);
        return Status::success();
    } catch (...) {
        return halo_error(HaloError::internal_error);
    }
}

}  // namespace

Status format_deferred_message(HaloDeferredMessage const &message, std::string &out) noexcept {
    std::array<LogArg, 8> views{};
    auto const count = std::min<std::size_t>(message.arg_count, views.size());
    for (std::size_t i = 0; i < count; ++i) {
        auto const &src = message.args[i];
        auto &dst = views[i];
        dst.kind = src.kind;
        dst.int64_value = src.int64_value;
        dst.uint64_value = src.uint64_value;
        dst.float64_value = src.float64_value;
        dst.bool_value = src.bool_value;
        dst.string_value = src.string_value;
    }
    return format_runtime_message(message.format,
                                  std::span<const LogArg>{views.data(), count}, out);
}

struct Runtime::Impl {
    enum class State : std::uint8_t {
        created,
        started,
        stopping,
        stopped,
    };

    Config config;
    State state = State::created;
    mutable std::mutex mutex;
    std::shared_ptr<FilterState> filter_state = std::make_shared<FilterState>();
    std::shared_ptr<BackendErrorCounter> backend_errors = std::make_shared<BackendErrorCounter>();
    std::shared_ptr<std::atomic<bool>> running = std::make_shared<std::atomic<bool>>(false);

    std::vector<Slot<SinkEntry>> sink_slots;
    std::vector<Slot<FilterEntry>> filter_slots;
    std::vector<Slot<LoggerControl>> logger_slots;
    std::vector<SinkId> default_sink_ids;

    std::shared_ptr<OwnerQuotaState> quota_state = std::make_shared<OwnerQuotaState>();
    std::shared_ptr<EmergencyLane> emergency = std::make_shared<EmergencyLane>();
    std::shared_ptr<std::atomic<std::uint64_t>> filter_timeouts =
        std::make_shared<std::atomic<std::uint64_t>>(0);

    std::uint64_t next_native_serial = 1;
    std::atomic<std::uint64_t> flush_timeouts{0};

    ~Impl() = default;

    struct BuiltSink {
        std::shared_ptr<quill::Sink> sink;
        std::shared_ptr<CallbackSink> callback_sink;
        std::shared_ptr<SinkMetrics> metrics;
    };

    template<typename T>
    static Result<std::pair<std::uint32_t, std::uint32_t>> allocate_slot_locked(std::vector<Slot<T>> &slots) {
        for (std::uint32_t i = 0; i < slots.size(); ++i) {
            if (!slots[i].used) {
                auto &slot = slots[i];
                slot.used = true;
                if (slot.generation == 0XFFFFFFFFu) {
                    slot.used = false;
                    continue;
                }
                ++slot.generation;
                if (slot.generation == 0) slot.generation = 1;
                return std::pair{i, slot.generation};
            }
        }
        if (slots.size() >= 0X00FFFFFFu) {
            return halo_error(HaloError::queue_overflow);
        }
        auto const index = static_cast<std::uint32_t>(slots.size());
        slots.push_back(Slot<T>{true, 1, nullptr});
        return std::pair{index, 1u};
    }

    template<typename T, typename Search>
    static auto find_slot_locked(std::vector<Slot<T>> &slots, std::uint8_t kind, std::uint64_t handle,
                                 Search &&search) -> Result<std::shared_ptr<T>> {
        auto const parts = unpack_handle(handle);
        if (parts.kind != kind) return halo_error(HaloError::wrong_handle_kind);
        if (parts.index >= slots.size()) return halo_error(HaloError::invalid_handle);
        auto &slot = slots[parts.index];
        if (!slot.used) {
            return slot.generation != 0 && slot.generation != parts.generation
                       ? halo_error(HaloError::stale_generation)
                       : halo_error(HaloError::invalid_handle);
        }
        if (slot.generation != parts.generation) return halo_error(HaloError::stale_generation);
        if (!search(slot)) return halo_error(HaloError::not_found);
        return std::static_pointer_cast<T>(slot.object);
    }

    Result<BuiltSink> build_sink_native(SinkDesc const &desc) {
        if (desc.kind == SinkDesc::Kind::callback && !desc.callback) {
            return halo_error(HaloError::invalid_argument);
        }

        auto const serial = next_native_serial++;
        auto const quill_name = make_quill_sink_name(desc.name, serial);
        auto metrics = std::make_shared<SinkMetrics>();
        std::shared_ptr<quill::Sink> sink;
        std::shared_ptr<CallbackSink> callback_sink;

        try {
            switch (desc.kind) {
                case SinkDesc::Kind::console: {
                    quill::ConsoleSinkConfig cfg;
                    cfg.set_stream(desc.to_stderr ? "stderr" : "stdout");
                    cfg.set_colour_mode(desc.colors ? quill::ConsoleSinkConfig::ColourMode::Always
                                                    : quill::ConsoleSinkConfig::ColourMode::Never);
                    sink = skl::halo::detail::QuillFrontend::create_sink<quill::ConsoleSink>(quill_name, cfg);
                    break;
                }
                case SinkDesc::Kind::file: {
                    if (desc.path.empty()) return halo_error(HaloError::invalid_argument);
                    auto parent = std::filesystem::path{desc.path}.parent_path();
                    if (!parent.empty()) std::filesystem::create_directories(parent);
                    quill::FileSinkConfig cfg;
                    cfg.set_open_mode(desc.append ? "a" : "w");
                    sink = skl::halo::detail::QuillFrontend::create_sink<quill::FileSink>(desc.path, cfg);
                    break;
                }
                case SinkDesc::Kind::rotating_file: {
                    if (desc.path.empty()) return halo_error(HaloError::invalid_argument);
                    if (desc.max_file_size != 0 && desc.max_file_size < 512) {
                        return halo_error(HaloError::invalid_argument);
                    }
                    auto parent = std::filesystem::path{desc.path}.parent_path();
                    if (!parent.empty()) std::filesystem::create_directories(parent);
                    quill::RotatingFileSinkConfig cfg;
                    cfg.set_open_mode(desc.append ? "a" : "w");
                    if (desc.max_file_size != 0) cfg.set_rotation_max_file_size(desc.max_file_size);
                    if (desc.max_backup_files != 0) cfg.set_max_backup_files(desc.max_backup_files);
                    sink = skl::halo::detail::QuillFrontend::create_sink<quill::RotatingFileSink>(
                        desc.path, cfg);
                    break;
                }
                case SinkDesc::Kind::null_sink:
                    sink = skl::halo::detail::QuillFrontend::create_sink<quill::NullSink>(quill_name);
                    break;
                case SinkDesc::Kind::callback:
                    sink = skl::halo::detail::QuillFrontend::create_sink<CallbackSink>(
                        quill_name, desc.callback, metrics);
                    callback_sink = std::static_pointer_cast<CallbackSink>(sink);
                    break;
                default:
                    return halo_error(HaloError::invalid_argument);
            }
        } catch (std::filesystem::filesystem_error const &) {
            return halo_error(HaloError::io_error);
        } catch (quill::QuillError const &) {
            return halo_error(HaloError::io_error);
        } catch (...) {
            return halo_error(HaloError::internal_error);
        }

        if (!sink) return halo_error(HaloError::internal_error);

        try {
            sink->set_log_level_filter(to_quill_level(desc.min_level));
            sink->add_filter(std::make_unique<HaloPolicyFilter>(
                "skl.halo.policy." + quill_name, desc.name, filter_state));
        } catch (quill::QuillError const &) {
            return halo_error(HaloError::internal_error);
        }

        return BuiltSink{std::move(sink), std::move(callback_sink), std::move(metrics)};
    }

    Result<std::vector<std::shared_ptr<quill::Sink>>> resolve_sinks_locked(LoggerDesc const &desc) {
        std::vector<std::shared_ptr<SinkEntry>> selected_sinks;
        auto resolve_sink = [&](std::string_view name) -> Result<std::shared_ptr<SinkEntry>> {
            for (auto const &slot : sink_slots) {
                if (slot.used && slot.object && slot.object->desc.name == name) {
                    return slot.object;
                }
            }
            return halo_error(HaloError::not_found);
        };

        if (!desc.sink_names.empty()) {
            for (auto const &name : desc.sink_names) {
                auto result = resolve_sink(name);
                if (!result) return result.error();
                if (result.value()->desc.owner != 0 && result.value()->desc.owner != desc.owner) {
                    return halo_error(HaloError::permission_denied);
                }
                selected_sinks.push_back(result.value());
            }
        } else if (desc.inherit_default_sinks) {
            bool inherited_from_parent = false;
            if (!desc.parent.empty()) {
                for (auto const &slot : logger_slots) {
                    if (slot.used && slot.object && slot.object->name == desc.parent) {
                        auto parent_binding = slot.object->load_binding();
                        if (parent_binding) {
                            std::vector<std::shared_ptr<quill::Sink>> inherited = parent_binding->sinks;
                            if (!inherited.empty()) return inherited;
                        }
                        inherited_from_parent = true;
                        break;
                    }
                }
            }
            if (!inherited_from_parent) {
                for (auto const id : default_sink_ids) {
                    for (auto const &slot : sink_slots) {
                        if (slot.used && slot.object && slot.object->id == id) {
                            selected_sinks.push_back(slot.object);
                            break;
                        }
                    }
                }
            }
        }

        if (selected_sinks.empty()) return halo_error(HaloError::invalid_argument);
        std::vector<std::shared_ptr<quill::Sink>> quill_sinks;
        quill_sinks.reserve(selected_sinks.size());
        for (auto const &entry : selected_sinks) quill_sinks.push_back(entry->sink);
        return quill_sinks;
    }

    Result<std::shared_ptr<Binding>> create_binding_locked(
        std::shared_ptr<LoggerControl> const &control,
        std::vector<std::shared_ptr<quill::Sink>> quill_sinks) {
        quill::PatternFormatterOptions pattern_options;
        auto const &pattern = control->pattern.empty() ? config.log_pattern : control->pattern;
        if (!pattern.empty()) pattern_options = quill::PatternFormatterOptions{pattern};

        skl::halo::detail::QuillLogger *native_logger = nullptr;
        auto const level = static_cast<Level>(control->threshold.load(std::memory_order_acquire));
        try {
            native_logger = skl::halo::detail::QuillFrontend::create_logger(
                control->name, quill_sinks, pattern_options, quill::ClockSourceType::Tsc);
            if (native_logger != nullptr) native_logger->set_log_level(to_quill_level(level));
        } catch (quill::QuillError const &) {
            return halo_error(HaloError::conflict);
        } catch (...) {
            return halo_error(HaloError::internal_error);
        }
        if (native_logger == nullptr) return halo_error(HaloError::internal_error);

        auto binding = std::make_shared<Binding>();
        binding->logger = native_logger;
        binding->sinks = std::move(quill_sinks);
        return binding;
    }

    Status rebuild_logger_control_locked(std::shared_ptr<LoggerControl> const &control,
                                         std::vector<std::shared_ptr<quill::Sink>> new_sinks) {
        control->rebuilding.store(true, std::memory_order_release);
        auto old = control->exchange_binding(nullptr);

        if (old && old->logger != nullptr) {
            while (old.use_count() > 1) std::this_thread::yield();
            try {
                old->logger->flush_log();
                skl::halo::detail::QuillFrontend::remove_logger_blocking(old->logger);
            } catch (quill::QuillError const &) {
                control->store_binding(old);
                control->rebuilding.store(false, std::memory_order_release);
                return halo_error(HaloError::backend_thread_forbidden);
            } catch (...) {
                control->store_binding(old);
                control->rebuilding.store(false, std::memory_order_release);
                return halo_error(HaloError::internal_error);
            }
        }

        auto new_binding = create_binding_locked(control, std::move(new_sinks));
        if (!new_binding) {
            if (old && old->logger != nullptr) {
                auto restored = create_binding_locked(control, old->sinks);
                if (restored) control->store_binding(restored.value());
            }
            control->rebuilding.store(false, std::memory_order_release);
            return new_binding.error();
        }
        control->store_binding(new_binding.value());
        control->rebuilding.store(false, std::memory_order_release);
        return Status::success();
    }

    Result<SinkId> create_sink_locked(SinkDesc desc, bool default_route) {
        if (desc.name.empty()) return halo_error(HaloError::invalid_argument);
        for (auto const &slot : sink_slots) {
            if (slot.used && slot.object && slot.object->desc.name == desc.name) {
                return halo_error(HaloError::conflict);
            }
        }

        auto built = build_sink_native(desc);
        if (!built) return built.error();

        auto allocated = allocate_slot_locked(sink_slots);
        if (!allocated) return allocated.error();
        auto [index, generation] = allocated.value();

        auto entry = std::make_shared<SinkEntry>();
        entry->id = pack_handle(KIND_SINK, index, generation);
        entry->desc = std::move(desc);
        entry->sink = std::move(built.value().sink);
        entry->callback_sink = std::move(built.value().callback_sink);
        entry->metrics = std::move(built.value().metrics);

        sink_slots[index].object = entry;
        auto id = entry->id;
        if (default_route) default_sink_ids.push_back(id);
        return id;
    }

    Result<std::shared_ptr<void>> create_logger_locked(LoggerDesc desc) {
        if (desc.name.empty()) return halo_error(HaloError::invalid_argument);
        for (auto const &slot : logger_slots) {
            if (slot.used && slot.object && slot.object->name == desc.name) {
                return halo_error(HaloError::conflict);
            }
        }
        if (!desc.parent.empty()) {
            bool parent_found = false;
            for (auto const &slot : logger_slots) {
                if (slot.used && slot.object && slot.object->name == desc.parent) {
                    parent_found = true;
                    break;
                }
            }
            if (!parent_found) return halo_error(HaloError::not_found);
        }

        auto resolved = resolve_sinks_locked(desc);
        if (!resolved) return resolved.error();

        auto control = std::make_shared<LoggerControl>();
        control->name = desc.name;
        control->parent = desc.parent;
        control->pattern = desc.pattern;
        control->owner = desc.owner;
        control->threshold.store(static_cast<std::uint8_t>(desc.level), std::memory_order_release);
        control->runtime_running = running;
        control->quota_state = quota_state;
        control->emergency = emergency;

        auto binding = create_binding_locked(control, std::move(resolved).value());
        if (!binding) return binding.error();

        auto allocated = allocate_slot_locked(logger_slots);
        if (!allocated) {
            try {
                skl::halo::detail::QuillFrontend::remove_logger_blocking(binding.value()->logger);
            } catch (...) {
            }
            return allocated.error();
        }
        auto [index, generation] = allocated.value();
        control->id = pack_handle(KIND_LOGGER, index, generation);
        control->store_binding(binding.value());

        logger_slots[index].object = control;
        return std::static_pointer_cast<void>(control);
    }

    Status reconfigure_logger_locked(LoggerId id, LoggerDesc desc) {
        auto result = find_slot_locked(logger_slots, KIND_LOGGER, id, [](auto const &) { return true; });
        if (!result) return result.error();
        auto control = result.value();

        if (desc.name.empty()) desc.name = control->name;
        if (desc.name != control->name) return halo_error(HaloError::invalid_argument);
        if (!desc.parent.empty()) {
            if (desc.parent == control->name) return halo_error(HaloError::invalid_argument);
            bool parent_found = false;
            for (auto const &slot : logger_slots) {
                if (slot.used && slot.object && slot.object->name == desc.parent) {
                    parent_found = true;
                    break;
                }
            }
            if (!parent_found) return halo_error(HaloError::not_found);
        }

        auto resolved = resolve_sinks_locked(desc);
        if (!resolved) return resolved.error();

        auto const old_threshold = control->threshold.load(std::memory_order_acquire);
        auto const old_parent = control->parent;
        auto const old_pattern = control->pattern;
        auto const old_owner = control->owner;

        control->threshold.store(static_cast<std::uint8_t>(desc.level), std::memory_order_release);
        if (!desc.pattern.empty()) control->pattern = desc.pattern;
        control->parent = desc.parent;
        control->owner = desc.owner;

        auto rebuilt = rebuild_logger_control_locked(control, std::move(resolved).value());
        if (!rebuilt) {
            control->threshold.store(old_threshold, std::memory_order_release);
            control->parent = old_parent;
            control->pattern = old_pattern;
            control->owner = old_owner;
            return rebuilt.error();
        }
        return Status::success();
    }

    Status reconfigure_sink_locked(SinkId id, SinkDesc desc) {
        auto parts = unpack_handle(id);
        if (parts.kind != KIND_SINK) return halo_error(HaloError::wrong_handle_kind);
        if (parts.index >= sink_slots.size()) return halo_error(HaloError::invalid_handle);
        auto &slot = sink_slots[parts.index];
        if (!slot.used || !slot.object) {
            return slot.generation != 0 && slot.generation != parts.generation
                       ? halo_error(HaloError::stale_generation)
                       : halo_error(HaloError::invalid_handle);
        }
        if (slot.generation != parts.generation) return halo_error(HaloError::stale_generation);

        auto entry = slot.object;
        if (desc.name.empty()) desc.name = entry->desc.name;
        if (desc.name != entry->desc.name) return halo_error(HaloError::invalid_argument);
        if (desc.kind != entry->desc.kind) return halo_error(HaloError::invalid_argument);

        auto built = build_sink_native(desc);
        if (!built) return built.error();

        auto const old_sink = entry->sink;
        std::vector<std::pair<std::shared_ptr<LoggerControl>, std::vector<std::shared_ptr<quill::Sink>>>>
            affected;
        for (auto const &logger_slot : logger_slots) {
            if (!logger_slot.used || !logger_slot.object) continue;
            auto control = logger_slot.object;
            auto binding = control->load_binding();
            if (!binding) continue;
            bool uses_sink = false;
            std::vector<std::shared_ptr<quill::Sink>> replaced;
            replaced.reserve(binding->sinks.size());
            for (auto const &sink : binding->sinks) {
                if (sink.get() == old_sink.get()) {
                    uses_sink = true;
                    replaced.push_back(built.value().sink);
                } else {
                    replaced.push_back(sink);
                }
            }
            if (uses_sink) affected.emplace_back(control, std::move(replaced));
        }

        for (auto &[control, sinks] : affected) {
            auto rebuilt = rebuild_logger_control_locked(control, std::move(sinks));
            if (!rebuilt) return rebuilt.error();
        }

        entry->desc = std::move(desc);
        entry->sink = std::move(built.value().sink);
        entry->callback_sink = std::move(built.value().callback_sink);
        entry->metrics = std::move(built.value().metrics);
        return Status::success();
    }

    Status invalidate_owner_locked(std::uint64_t owner) {
        std::vector<std::shared_ptr<Binding>> old_bindings;
        std::vector<std::string> removed_filter_names;
        std::vector<SinkId> removed_sink_ids;

        for (auto &slot : logger_slots) {
            if (!slot.used || !slot.object) continue;
            if (slot.object->owner != owner) continue;
            auto control = slot.object;
            control->active.store(false, std::memory_order_release);
            control->threshold.store(static_cast<std::uint8_t>(Level::off), std::memory_order_release);
            auto old = control->exchange_binding(nullptr);
            if (old && old->logger != nullptr) old_bindings.push_back(std::move(old));
            slot.object.reset();
            slot.used = false;
        }

        for (auto &slot : filter_slots) {
            if (!slot.used || !slot.object) continue;
            if (slot.object->desc.owner != owner) continue;
            removed_filter_names.push_back(slot.object->desc.name);
            slot.object.reset();
            slot.used = false;
        }

        if (!removed_filter_names.empty()) {
            std::lock_guard<std::mutex> filter_lock{filter_state->mutex};
            auto next = std::make_shared<std::vector<FilterDesc>>(*filter_state->filters);
            std::erase_if(*next, [&](FilterDesc const &desc) {
                for (auto const &name : removed_filter_names) {
                    if (desc.name == name) return true;
                }
                return false;
            });
            filter_state->filters = std::move(next);
        }

        for (auto const &binding : old_bindings) {
            while (binding.use_count() > 1) std::this_thread::yield();
            try {
                binding->logger->flush_log();
                skl::halo::detail::QuillFrontend::remove_logger_blocking(binding->logger);
            } catch (quill::QuillError const &) {
                return halo_error(HaloError::backend_thread_forbidden);
            } catch (...) {
                return halo_error(HaloError::internal_error);
            }
        }

        // Sinks with the same owner are removed after the owner's loggers are
        // gone. A logger from another owner cannot reference them due to the
        // ownership check in resolve_sinks_locked().
        for (auto const &logger_slot : logger_slots) {
            if (!logger_slot.used || !logger_slot.object) continue;
            auto binding = logger_slot.object->load_binding();
            if (!binding) continue;
            for (auto const &sink_slot : sink_slots) {
                if (!sink_slot.used || !sink_slot.object) continue;
                if (sink_slot.object->desc.owner != owner) continue;
                for (auto const &sink : binding->sinks) {
                    if (sink.get() == sink_slot.object->sink.get()) {
                        return halo_error(HaloError::conflict);
                    }
                }
            }
        }

        for (auto &slot : sink_slots) {
            if (!slot.used || !slot.object) continue;
            if (slot.object->desc.owner != owner) continue;
            removed_sink_ids.push_back(slot.object->id);
            slot.object.reset();
            slot.used = false;
        }
        for (auto const id : removed_sink_ids) std::erase(default_sink_ids, id);
        return Status::success();
    }

    void clear_locked() {
        logger_slots.clear();
        sink_slots.clear();
        filter_slots.clear();
        default_sink_ids.clear();
        std::lock_guard<std::mutex> filter_lock{filter_state->mutex};
        filter_state->filters = std::make_shared<std::vector<FilterDesc>>();
    }
};

// ------------------------------- Logger ----------------------------------

bool Logger::valid() const noexcept {
    if (!state_) return false;
    auto *control = static_cast<LoggerControl *>(state_.get());
    return control != nullptr && control->active.load(std::memory_order_acquire);
}

LoggerId Logger::id() const noexcept {
    if (!state_) return 0;
    auto *control = static_cast<LoggerControl *>(state_.get());
    return control != nullptr ? control->id : 0;
}

bool Logger::should_log(Level level) const noexcept {
    if (!state_) return false;
    auto *control = static_cast<LoggerControl *>(state_.get());
    if (!control || !control->active.load(std::memory_order_acquire)) return false;
    if (!control->runtime_running || !control->runtime_running->load(std::memory_order_acquire)) return false;
    if (!is_event_level(level)) return false;
    auto const threshold = control->threshold.load(std::memory_order_acquire);
    return level_rank(level) >= threshold;
}

bool Logger::consume_quota() const noexcept {
    if (!state_) return true;
    auto *control = static_cast<LoggerControl *>(state_.get());
    if (!control || !control->quota_state) return true;
    return control->quota_state->consume(control->owner);
}

NativeLoggerPin Logger::pin() const noexcept {
    NativeLoggerPin result;
    if (!state_) return result;
    auto *control = static_cast<LoggerControl *>(state_.get());
    if (!control || !control->active.load(std::memory_order_acquire)) return result;
    if (control->rebuilding.load(std::memory_order_acquire)) return result;
    void *native_logger = nullptr;
    auto keepalive = control->load_binding_for_pin(native_logger);
    if (!keepalive || native_logger == nullptr) return result;
    result.logger_ = native_logger;
    result.keepalive_ = std::move(keepalive);
    return result;
}

void Logger::record_result(bool queued) const noexcept {
    if (!state_) return;
    auto *control = static_cast<LoggerControl *>(state_.get());
    if (!control) return;
    if (queued) {
        control->metrics->accepted.fetch_add(1, std::memory_order_relaxed);
    } else {
        control->metrics->dropped.fetch_add(1, std::memory_order_relaxed);
    }
}

void Logger::record_filtered() const noexcept {
    if (!state_) return;
    auto *control = static_cast<LoggerControl *>(state_.get());
    if (control) control->metrics->filtered.fetch_add(1, std::memory_order_relaxed);
}

void Logger::record_drop() const noexcept {
    if (!state_) return;
    auto *control = static_cast<LoggerControl *>(state_.get());
    if (control) control->metrics->dropped.fetch_add(1, std::memory_order_relaxed);
}

void Logger::record_quota_drop() const noexcept {
    if (!state_) return;
    auto *control = static_cast<LoggerControl *>(state_.get());
    if (control) control->metrics->quota_dropped.fetch_add(1, std::memory_order_relaxed);
}

Status Logger::log_runtime(Level level, std::string_view tags, std::string_view format,
                           std::span<const LogArg> args) const noexcept {
    try {
        if (!state_) return halo_error(HaloError::invalid_handle);
        auto *control = static_cast<LoggerControl *>(state_.get());
        if (!control) return halo_error(HaloError::invalid_handle);
        if (!control->active.load(std::memory_order_acquire)) return halo_error(HaloError::stale_generation);
        if (!control->runtime_running || !control->runtime_running->load(std::memory_order_acquire)) {
            return halo_error(HaloError::not_initialized);
        }
        if (!is_event_level(level)) return halo_error(HaloError::invalid_argument);

        if (args.size() > 8) return halo_error(HaloError::invalid_argument);

        auto const emit_preformatted_normal = [&](std::string const &message) -> Status {
            auto native_pin = pin();
            if (!native_pin) {
                record_drop();
                return halo_error(HaloError::disabled);
            }
            auto *native = static_cast<skl::halo::detail::QuillLogger *>(native_pin.native_logger());
            if (native == nullptr) {
                record_drop();
                return halo_error(HaloError::internal_error);
            }
            static constexpr quill::MacroMetadata metadata{
                "",
                "",
                "",
                nullptr,
                quill::LogLevel::None,
                quill::MacroMetadata::Event::LogWithRuntimeMetadataDeepCopy,
            };
            std::string tags_copy{tags};
            bool queued = false;
            try {
                queued = native->template log_statement_runtime_metadata<false>(
                    &metadata, "{}", "", "", tags_copy.c_str(), 0, to_quill_level(level), message);
            } catch (...) {
                queued = false;
            }
            record_result(queued);
            return queued ? Status::success() : halo_error(HaloError::queue_overflow);
        };

        auto const emit_normal = [&]() -> Status {
            auto const valid = validate_runtime_format(format, args.size());
            if (!valid.ok()) return valid;
            if (format.size() > MAX_RUNTIME_MESSAGE_BYTES) return halo_error(HaloError::message_too_large);

            HaloDeferredMessage deferred;
            try {
                deferred.format.assign(format.data(), format.size());
                deferred.arg_count = static_cast<std::uint32_t>(args.size());
                for (std::size_t i = 0; i < args.size(); ++i) {
                    auto const &src = args[i];
                    auto &dst = deferred.args[i];
                    dst.kind = src.kind;
                    dst.int64_value = src.int64_value;
                    dst.uint64_value = src.uint64_value;
                    dst.float64_value = src.float64_value;
                    dst.bool_value = src.bool_value;
                    if (src.kind == LogArg::Kind::string) {
                        if (src.string_value.size() > MAX_RUNTIME_MESSAGE_BYTES) {
                            return halo_error(HaloError::message_too_large);
                        }
                        dst.string_value.assign(src.string_value.data(), src.string_value.size());
                    }
                }
            } catch (...) {
                return halo_error(HaloError::internal_error);
            }

            auto native_pin = pin();
            if (!native_pin) {
                record_drop();
                return halo_error(HaloError::disabled);
            }
            auto *native = static_cast<skl::halo::detail::QuillLogger *>(native_pin.native_logger());
            if (native == nullptr) {
                record_drop();
                return halo_error(HaloError::internal_error);
            }
            static constexpr quill::MacroMetadata metadata{
                "",
                "",
                "",
                nullptr,
                quill::LogLevel::None,
                quill::MacroMetadata::Event::LogWithRuntimeMetadataDeepCopy,
            };
            std::string tags_copy{tags};
            bool queued = false;
            try {
                queued = native->template log_statement_runtime_metadata<false>(
                    &metadata,
                    "{}",
                    "",
                    "",
                    tags_copy.c_str(),
                    0,
                    to_quill_level(level),
                    std::move(deferred));
            } catch (...) {
                queued = false;
            }
            record_result(queued);
            return queued ? Status::success() : halo_error(HaloError::queue_overflow);
        };

        if (level == Level::critical) {
            std::string message;
            auto const formatted = format_runtime_message(format, args, message);
            if (!formatted.ok()) return formatted;
            bool const emergency = emit_critical(tags, message);
            bool normal = false;
            if (level_rank(level) >= control->threshold.load(std::memory_order_acquire)) {
                auto const status = emit_preformatted_normal(message);
                normal = status.ok();
            }
            return (emergency || normal) ? Status::success() : halo_error(HaloError::disabled);
        }

        auto const threshold = control->threshold.load(std::memory_order_acquire);
        if (level_rank(level) < threshold) {
            ++control->metrics->filtered;
            return Status::success();
        }
        if (!consume_quota()) {
            ++control->metrics->quota_dropped;
            return Status::success();
        }
        return emit_normal();
    } catch (...) {
        return halo_error(HaloError::internal_error);
    }
}

bool Logger::emit_critical(std::string_view tags, std::string_view message) const noexcept {
    try {
        if (!state_) return false;
        auto *control = static_cast<LoggerControl *>(state_.get());
        if (!control || !control->active.load(std::memory_order_acquire)) return false;
        if (!control->runtime_running || !control->runtime_running->load(std::memory_order_acquire)) return false;
        if (!control->emergency) return false;

        std::string line;
        line.reserve(message.size() + tags.size() + control->name.size() + 32);
        line += "[CRITICAL] logger=";
        line += control->name;
        if (!tags.empty()) {
            line += " tags=";
            line += tags;
        }
        line += ' ';
        line += message;
        return control->emergency->emit(line);
    } catch (...) {
        return false;
    }
}

// ------------------------------- Runtime ---------------------------------

Runtime::Runtime() = default;

Runtime::~Runtime() {
    if (impl_) {
        try {
            (void)shutdown(std::chrono::milliseconds{100});
        } catch (...) {
        }
    }
}

Runtime::Runtime(Runtime &&) noexcept = default;
Runtime &Runtime::operator=(Runtime &&) noexcept = default;

bool Runtime::is_running() const noexcept {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lock{impl_->mutex};
    return impl_->state == Impl::State::started;
}

Result<std::unique_ptr<Runtime>> Runtime::create(Config config) {
    bool expected = false;
    if (!g_runtime_active.compare_exchange_strong(expected, true)) {
        return halo_error(HaloError::already_initialized);
    }

    std::unique_ptr<Runtime> runtime{new Runtime()};
    runtime->impl_ = std::make_unique<Impl>();
    runtime->impl_->config = std::move(config);

    if (config.default_level < Level::trace || config.default_level > Level::off) {
        g_runtime_active.store(false);
        return halo_error(HaloError::invalid_argument);
    }

    return runtime;
}

Status Runtime::start() {
    if (!impl_) return halo_error(HaloError::not_initialized);

    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state == Impl::State::started) return halo_error(HaloError::already_started);
    if (impl_->state != Impl::State::created) return halo_error(HaloError::disabled);

    for (auto const &desc : impl_->config.default_sinks) {
        auto result = impl_->create_sink_locked(desc, true);
        if (!result) {
            return result.error();
        }
    }

    for (auto const &quota : impl_->config.owner_quotas) {
        impl_->quota_state->configure(quota.owner, quota.max_events_per_second, quota.burst);
    }

    if (!impl_->emergency->start(impl_->config)) {
        return halo_error(HaloError::io_error);
    }

    try {
        quill::BackendOptions options;
        options.thread_name = impl_->config.backend_thread_name;
        auto counter = impl_->backend_errors;
        options.error_notifier = [counter](std::string const &message) {
            ++counter->count;
            write_backend_error(message);
        };
        quill::Backend::start(options);
    } catch (quill::QuillError const &) {
        impl_->emergency->stop();
        return halo_error(HaloError::already_started);
    } catch (...) {
        impl_->emergency->stop();
        return halo_error(HaloError::internal_error);
    }

    if (!impl_->config.default_sinks.empty() &&
        impl_->config.default_level != Level::info) {
        // No implicit root logger exists in phase 1; the level is carried by
        // explicit LoggerDesc instances.
    }

    impl_->state = Impl::State::started;
    impl_->running->store(true, std::memory_order_release);
    return Status::success();
}

Status Runtime::shutdown(std::chrono::milliseconds timeout) {
    if (!impl_) return Status::success();

    std::vector<std::shared_ptr<LoggerControl>> controls;
    std::vector<std::shared_ptr<Binding>> old_bindings;
    std::vector<std::shared_ptr<CallbackSink>> callback_sinks;

    {
        std::lock_guard<std::mutex> lock{impl_->mutex};
        if (impl_->state == Impl::State::stopped) return Status::success();
        if (impl_->state == Impl::State::created) {
            impl_->state = Impl::State::stopped;
            g_runtime_active.store(false);
            return Status::success();
        }
        if (impl_->state == Impl::State::stopping) return halo_error(HaloError::disabled);

        impl_->state = Impl::State::stopping;
        impl_->running->store(false, std::memory_order_release);

        for (auto &slot : impl_->logger_slots) {
            if (!slot.used || !slot.object) continue;
            auto control = slot.object;
            control->active.store(false, std::memory_order_release);
            control->threshold.store(static_cast<std::uint8_t>(Level::off), std::memory_order_release);
            auto old = control->exchange_binding(nullptr);
            if (old && old->logger != nullptr) old_bindings.push_back(std::move(old));
            controls.push_back(std::move(control));
        }
        for (auto &slot : impl_->sink_slots) {
            if (slot.used && slot.object && slot.object->callback_sink) {
                callback_sinks.push_back(slot.object->callback_sink);
            }
        }
    }

    bool timed_out = false;
    auto const deadline = std::chrono::steady_clock::now() + timeout;

    // Wait for in-flight frontend pins to drop before removing Quill loggers.
    for (auto const &binding : old_bindings) {
        while (binding.use_count() > 1) {
            if (std::chrono::steady_clock::now() >= deadline) {
                timed_out = true;
            }
            std::this_thread::yield();
        }
    }

    for (auto const &binding : old_bindings) {
        if (binding && binding->logger != nullptr) {
            try {
                binding->logger->flush_log();
            } catch (...) {
            }
            try {
                skl::halo::detail::QuillFrontend::remove_logger_blocking(binding->logger);
            } catch (quill::QuillError const &) {
                // Backend may already be stopping or called from a callback;
                // caller misuse is handled by the status path below.
                timed_out = true;
            } catch (...) {
                timed_out = true;
            }
        }
    }

    for (auto const &sink : callback_sinks) {
        auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (!sink->wait_idle(remaining.count() > 0 ? remaining : std::chrono::milliseconds{0})) {
            timed_out = true;
        }
    }

    {
        auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (!impl_->emergency->flush(remaining.count() > 0 ? remaining : std::chrono::milliseconds{0})) {
            timed_out = true;
        }
        impl_->emergency->stop();
    }

    try {
        quill::Backend::stop();
    } catch (...) {
        timed_out = true;
    }

    // Keep sink bindings alive until after Backend::stop() has flushed them.
    old_bindings.clear();

    for (auto const &sink : callback_sinks) {
        auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (!sink->stop(remaining.count() > 0 ? remaining : std::chrono::milliseconds{0})) {
            timed_out = true;
        }
    }

    {
        std::lock_guard<std::mutex> lock{impl_->mutex};
        impl_->clear_locked();
        impl_->state = Impl::State::stopped;
    }
    g_runtime_active.store(false);

    if (timed_out) {
        ++impl_->flush_timeouts;
        return halo_error(HaloError::timeout);
    }
    return Status::success();
}

struct RuntimeImplAccess {
    static Logger make_logger(std::shared_ptr<void> state) noexcept { return Logger{std::move(state)}; }
};

Result<Logger> Runtime::get_logger(LoggerId id) const {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    auto result = Impl::find_slot_locked(
        impl_->logger_slots, KIND_LOGGER, id, [](auto const &) { return true; });
    if (!result) return result.error();
    return RuntimeImplAccess::make_logger(std::static_pointer_cast<void>(result.value()));
}

Result<Logger> Runtime::create_logger(LoggerDesc desc) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    auto created = impl_->create_logger_locked(std::move(desc));
    if (!created) return created.error();
    return RuntimeImplAccess::make_logger(created.value());
}

Result<SinkId> Runtime::create_sink(SinkDesc desc) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    return impl_->create_sink_locked(std::move(desc), false);
}

Status Runtime::reconfigure_logger(LoggerId id, LoggerDesc desc) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    return impl_->reconfigure_logger_locked(id, std::move(desc));
}

Status Runtime::reconfigure_sink(SinkId id, SinkDesc desc) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    return impl_->reconfigure_sink_locked(id, std::move(desc));
}

Result<FilterId> Runtime::create_filter(FilterDesc desc) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    if (desc.name.empty()) return halo_error(HaloError::invalid_argument);

    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);

    for (auto const &slot : impl_->filter_slots) {
        if (slot.used && slot.object && slot.object->desc.name == desc.name) {
            return halo_error(HaloError::conflict);
        }
    }

    auto allocated = Impl::allocate_slot_locked(impl_->filter_slots);
    if (!allocated) return allocated.error();
    auto [index, generation] = allocated.value();

    auto entry = std::make_shared<FilterEntry>();
    entry->id = pack_handle(KIND_FILTER, index, generation);
    entry->desc = std::move(desc);
    if (entry->desc.callback) {
        entry->desc.callback_gate = std::make_shared<CallbackFilterGate>(
            entry->desc.callback, entry->desc.timeout_ms, impl_->filter_timeouts);
    }
    impl_->filter_slots[index].object = entry;

    {
        std::lock_guard<std::mutex> filter_lock{impl_->filter_state->mutex};
        auto next = std::make_shared<std::vector<FilterDesc>>(*impl_->filter_state->filters);
        next->push_back(entry->desc);
        impl_->filter_state->filters = std::move(next);
    }
    return entry->id;
}

Status Runtime::destroy_logger(LoggerId id) {
    if (!impl_) return halo_error(HaloError::not_initialized);

    std::shared_ptr<LoggerControl> control;
    std::shared_ptr<Binding> old;
    {
        std::lock_guard<std::mutex> lock{impl_->mutex};
        if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
        auto parts = unpack_handle(id);
        if (parts.kind != KIND_LOGGER) return halo_error(HaloError::wrong_handle_kind);
        if (parts.index >= impl_->logger_slots.size()) return halo_error(HaloError::invalid_handle);
        auto &slot = impl_->logger_slots[parts.index];
        if (!slot.used) {
            return slot.generation != 0 && slot.generation != parts.generation
                       ? halo_error(HaloError::stale_generation)
                       : halo_error(HaloError::invalid_handle);
        }
        if (slot.generation != parts.generation) return halo_error(HaloError::stale_generation);
        control = slot.object;
        slot.object.reset();
        slot.used = false;
    }

    if (!control) return halo_error(HaloError::invalid_handle);
    control->active.store(false, std::memory_order_release);
    control->threshold.store(static_cast<std::uint8_t>(Level::off), std::memory_order_release);
    old = control->exchange_binding(nullptr);

    if (old && old->logger != nullptr) {
        while (old.use_count() > 1) std::this_thread::yield();
        try {
            old->logger->flush_log();
            skl::halo::detail::QuillFrontend::remove_logger_blocking(old->logger);
        } catch (quill::QuillError const &) {
            return halo_error(HaloError::backend_thread_forbidden);
        } catch (...) {
            return halo_error(HaloError::internal_error);
        }
    }
    return Status::success();
}

Status Runtime::destroy_sink(SinkId id) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);

    auto parts = unpack_handle(id);
    if (parts.kind != KIND_SINK) return halo_error(HaloError::wrong_handle_kind);
    if (parts.index >= impl_->sink_slots.size()) return halo_error(HaloError::invalid_handle);
    auto &slot = impl_->sink_slots[parts.index];
    if (!slot.used) {
        return slot.generation != 0 && slot.generation != parts.generation
                   ? halo_error(HaloError::stale_generation)
                   : halo_error(HaloError::invalid_handle);
    }
    if (slot.generation != parts.generation) return halo_error(HaloError::stale_generation);
    if (!slot.object) return halo_error(HaloError::invalid_handle);

    auto const name = slot.object->desc.name;
    for (auto const &logger_slot : impl_->logger_slots) {
        if (!logger_slot.used || !logger_slot.object) continue;
        auto binding = logger_slot.object->load_binding();
        if (!binding) continue;
        for (auto const &sink : binding->sinks) {
            if (sink.get() == slot.object->sink.get()) {
                return halo_error(HaloError::conflict);
            }
        }
    }

    std::erase(impl_->default_sink_ids, id);
    slot.object.reset();
    slot.used = false;
    (void)name;
    return Status::success();
}

Status Runtime::destroy_filter(FilterId id) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);

    auto parts = unpack_handle(id);
    if (parts.kind != KIND_FILTER) return halo_error(HaloError::wrong_handle_kind);
    if (parts.index >= impl_->filter_slots.size()) return halo_error(HaloError::invalid_handle);
    auto &slot = impl_->filter_slots[parts.index];
    if (!slot.used) {
        return slot.generation != 0 && slot.generation != parts.generation
                   ? halo_error(HaloError::stale_generation)
                   : halo_error(HaloError::invalid_handle);
    }
    if (slot.generation != parts.generation) return halo_error(HaloError::stale_generation);

    std::string name = slot.object->desc.name;
    slot.object.reset();
    slot.used = false;

    std::lock_guard<std::mutex> filter_lock{impl_->filter_state->mutex};
    auto next = std::make_shared<std::vector<FilterDesc>>(*impl_->filter_state->filters);
    std::erase_if(*next, [&](FilterDesc const &desc) { return desc.name == name; });
    impl_->filter_state->filters = std::move(next);
    return Status::success();
}

std::optional<Logger> Runtime::find_logger(std::string_view name) const {
    if (!impl_) return std::nullopt;
    std::lock_guard<std::mutex> lock{impl_->mutex};
    for (auto const &slot : impl_->logger_slots) {
        if (slot.used && slot.object && slot.object->name == name) {
            return Logger{std::static_pointer_cast<void>(slot.object)};
        }
    }
    return std::nullopt;
}

Status Runtime::set_level(LoggerId id, Level level) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    if (level < Level::trace || level > Level::off) return halo_error(HaloError::invalid_argument);

    std::shared_ptr<LoggerControl> control;
    {
        std::lock_guard<std::mutex> lock{impl_->mutex};
        if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
        auto result = Impl::find_slot_locked(
            impl_->logger_slots, KIND_LOGGER, id, [](auto const &) { return true; });
        if (!result) return result.error();
        control = result.value();
    }

    control->threshold.store(static_cast<std::uint8_t>(level), std::memory_order_release);
    auto binding = control->load_binding();
    if (binding && binding->logger != nullptr) {
        binding->logger->set_log_level(to_quill_level(level));
    }
    return Status::success();
}

Result<Level> Runtime::effective_level(LoggerId id) const {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    auto result = Impl::find_slot_locked(
        impl_->logger_slots, KIND_LOGGER, id, [](auto const &) { return true; });
    if (!result) return result.error();
    auto const raw = result.value()->threshold.load(std::memory_order_acquire);
    if (raw > static_cast<std::uint8_t>(Level::off)) return Level::off;
    return static_cast<Level>(raw);
}

Status Runtime::set_owner_quota(std::uint64_t owner, std::uint64_t max_events_per_second, std::uint64_t burst) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    impl_->quota_state->configure(owner, max_events_per_second, burst);
    return Status::success();
}

Status Runtime::invalidate_owner(std::uint64_t owner) {
    if (!impl_) return halo_error(HaloError::not_initialized);
    std::lock_guard<std::mutex> lock{impl_->mutex};
    if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);
    return impl_->invalidate_owner_locked(owner);
}

Status Runtime::flush(FlushScope scope, std::chrono::milliseconds timeout) {
    if (!impl_) return halo_error(HaloError::not_initialized);

    std::vector<std::shared_ptr<LoggerControl>> controls;
    std::vector<std::shared_ptr<CallbackSink>> callbacks;

    {
        std::lock_guard<std::mutex> lock{impl_->mutex};
        if (impl_->state != Impl::State::started) return halo_error(HaloError::not_initialized);

        if (scope.kind == FlushKind::logger) {
            auto result = Impl::find_slot_locked(
                impl_->logger_slots, KIND_LOGGER, scope.logger, [](auto const &) { return true; });
            if (!result) return result.error();
            controls.push_back(result.value());
        } else {
            for (auto const &slot : impl_->logger_slots) {
                if (slot.used && slot.object) controls.push_back(slot.object);
            }
        }

        if (scope.kind == FlushKind::all) {
            for (auto const &slot : impl_->sink_slots) {
                if (slot.used && slot.object && slot.object->callback_sink) {
                    callbacks.push_back(slot.object->callback_sink);
                }
            }
        } else {
            for (auto const &control : controls) {
                auto binding = control->load_binding();
                if (!binding) continue;
                for (auto const &sink : binding->sinks) {
                    for (auto const &slot : impl_->sink_slots) {
                        if (!slot.used || !slot.object || !slot.object->callback_sink) continue;
                        if (slot.object->sink.get() != sink.get()) continue;
                        if (std::find(callbacks.begin(), callbacks.end(), slot.object->callback_sink) ==
                            callbacks.end()) {
                            callbacks.push_back(slot.object->callback_sink);
                        }
                    }
                }
            }
        }
    }

    for (auto const &control : controls) {
        auto binding = control->load_binding();
        if (!binding || binding->logger == nullptr) continue;
        try {
            binding->logger->flush_log();
        } catch (quill::QuillError const &) {
            return halo_error(HaloError::backend_thread_forbidden);
        } catch (...) {
            return halo_error(HaloError::internal_error);
        }
    }

    auto const deadline = std::chrono::steady_clock::now() + timeout;
    for (auto const &sink : callbacks) {
        auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (!sink->wait_idle(remaining.count() > 0 ? remaining : std::chrono::milliseconds{0})) {
            ++impl_->flush_timeouts;
            return halo_error(HaloError::timeout);
        }
    }

    if (scope.kind == FlushKind::all) {
        auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (!impl_->emergency->flush(remaining.count() > 0 ? remaining : std::chrono::milliseconds{0})) {
            ++impl_->flush_timeouts;
            return halo_error(HaloError::timeout);
        }
    }

    return Status::success();
}

StatsSnapshot Runtime::stats() const {
    StatsSnapshot snapshot;
    if (!impl_) return snapshot;

    std::lock_guard<std::mutex> lock{impl_->mutex};
    snapshot.backend_errors = impl_->backend_errors->count.load(std::memory_order_acquire);
    snapshot.flush_timeouts = impl_->flush_timeouts.load(std::memory_order_acquire);
    snapshot.filter_timeouts = impl_->filter_timeouts->load(std::memory_order_acquire);
    snapshot.emergency_written = impl_->emergency->written();
    snapshot.emergency_errors = impl_->emergency->errors();

    for (auto const &slot : impl_->logger_slots) {
        if (!slot.used || !slot.object) continue;
        LoggerStats stats;
        stats.name = slot.object->name;
        stats.accepted = slot.object->metrics->accepted.load(std::memory_order_acquire);
        stats.dropped = slot.object->metrics->dropped.load(std::memory_order_acquire);
        stats.filtered = slot.object->metrics->filtered.load(std::memory_order_acquire);
        stats.quota_dropped = slot.object->metrics->quota_dropped.load(std::memory_order_acquire);
        snapshot.loggers.push_back(std::move(stats));
    }
    for (auto const &slot : impl_->sink_slots) {
        if (!slot.used || !slot.object) continue;
        SinkStats stats;
        stats.name = slot.object->desc.name;
        stats.written = slot.object->metrics->written.load(std::memory_order_acquire);
        stats.dropped = slot.object->metrics->dropped.load(std::memory_order_acquire);
        stats.errors = slot.object->metrics->errors.load(std::memory_order_acquire);
        snapshot.sinks.push_back(std::move(stats));
    }
    return snapshot;
}

}  // namespace skl::halo
