#include "js8modem/hardware.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace js8modem {
namespace {
class RigControl final : public RigControlAdapter {
 public:
  RigControl(std::unique_ptr<RigDevice> device, int poll, int retry, Logger& logger,
             std::shared_ptr<std::atomic<bool>> ready, int ptt_settle_ms, int max_retry_ms)
      : device_(std::move(device)), poll_(poll), retry_(retry), max_retry_(std::max(retry, max_retry_ms)), logger_(logger),
        ready_(std::move(ready)), ptt_settle_ms_(ptt_settle_ms) {}
  ~RigControl() override { stop(); }

  bool start(js8core::RigStateHandler state, js8core::RigErrorHandler) override {
    stop();
    state_handler_ = std::move(state);
    {
      std::lock_guard lock(mutex_);
      stopping_ = false;
      online_ = false;
      status_requested_ = false;
      overflow_ = false;
      commands_.clear();
    }
    worker_ = std::thread([this] { run(); });
    return true;
  }

  void stop() override {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
      commands_.clear();
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
  }

  void apply(const js8core::RigState& desired, unsigned) override {
    {
      std::lock_guard lock(mutex_);
      if (stopping_ || !online_) {
        if (desired.ptt) logger_.write(LogLevel::Warn, "PTT request dropped: rig is offline");
        return;
      }
      if (commands_.size() >= 32) {
        commands_.clear();
        overflow_ = true;
      } else {
        commands_.push_back({desired,
            desired.rx_frequency && desired.rx_frequency != published_.rx_frequency,
            desired.mode != js8core::Mode::Unk && desired.mode != published_.mode});
      }
    }
    wake_.notify_one();
  }

  void request_status(unsigned) override {
    { std::lock_guard lock(mutex_); status_requested_ = true; }
    wake_.notify_one();
  }

  RigHealth health() const override {
    std::lock_guard lock(mutex_);
    return health_;
  }

  js8core::RigState snapshot() const override {
    std::lock_guard lock(mutex_);
    return published_;
  }

  bool set_frequency(js8core::FrequencyHz frequency) override {
    js8core::RigState desired;
    {
      std::lock_guard lock(mutex_);
      if (stopping_ || !online_ || frequency == 0) return false;
      desired = published_;
    }
    desired.rx_frequency = frequency;
    apply(desired, 0);
    return true;
  }

  bool set_mode(js8core::Mode mode) override {
    js8core::RigState desired;
    {
      std::lock_guard lock(mutex_);
      if (stopping_ || !online_ || mode == js8core::Mode::Unk) return false;
      desired = published_;
    }
    desired.mode = mode;
    apply(desired, 0);
    return true;
  }

 private:
  void publish(js8core::RigState state) {
    {
      std::lock_guard lock(mutex_);
      online_ = state.online;
      published_ = state;
      health_.online = online_;
      health_.ptt = state.ptt;
      health_.ptt_confirmed = online_ && !awaiting_ptt_confirmation_;
      health_.release_pending = !online_ && key_may_be_on_;
      if (!online_) {
        commands_.clear();
        health_.state = "offline";
      } else {
        health_.state = "connected";
        health_.last_poll = capture_clock_ms();
        if (health_.last_poll - health_.connected_at >= 60000) health_.failures = 0;
      }
    }
    if (state_handler_) state_handler_(state);
  }

  void record_error(const std::exception& error, bool transient = false) {
    const auto* rig_error = dynamic_cast<const RigFailure*>(&error);
    const int code = rig_error ? rig_error->code : 0;
    const auto now = capture_clock_ms();
    const auto elapsed = now - started_;
    {
      std::lock_guard lock(mutex_);
      health_.last_error = error.what();
      health_.error_code = code;
      health_.error_duration_ms = elapsed;
      health_.last_failure = now;
      if (transient) ++health_.transient_reads;
    }
    logger_.write(LogLevel::Warn, std::string(transient ? "Retrying idle read: " : "Rig unavailable: ") +
        error.what() + " code=" + std::to_string(code) + " elapsed_ms=" + std::to_string(elapsed));
  }

  void release() {
    {
      std::lock_guard lock(mutex_);
      health_.ptt_confirmed = false;
      health_.release_pending = true;
    }
    key_may_be_on_ = true;
    awaiting_ptt_confirmation_ = false;
    started_ = capture_clock_ms();
    device_->set_ptt(false);
    started_ = capture_clock_ms();
    if (device_->read_ptt()) throw std::runtime_error("PTT remains on");
    key_may_be_on_ = false;
  }

  void unkey_and_close() {
    if (opened_ && key_may_be_on_) {
      try {
        release();
      } catch (const std::exception& e) {
        record_error(e);
        logger_.write(LogLevel::Error, std::string("Could not confirm PTT off: ") + e.what());
      } catch (...) {
        logger_.write(LogLevel::Error, "Could not confirm PTT off");
      }
    }
    opened_ = false;
    const auto start = capture_clock_ms();
    device_->close();
    const int code = device_->close_error();
    {
      std::lock_guard lock(mutex_);
      health_.release_pending = key_may_be_on_;
      if (code) ++health_.cleanup_errors;
    }
    if (code) logger_.write(LogLevel::Error, "Rig close/cleanup failed code=" + std::to_string(code) +
        " elapsed_ms=" + std::to_string(capture_clock_ms() - start));
  }

  void confirm_ptt(js8core::RigState& state) {
    if (!awaiting_ptt_confirmation_ || !state.ptt) return;
    logger_.write(LogLevel::Info, "PTT on confirmed by Hamlib; settling");
    if (ptt_settle_ms_ > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(ptt_settle_ms_));
    if (ready_ && !ready_->load()) throw std::runtime_error("Audio capture lost while keyed");
    started_ = capture_clock_ms();
    state = device_->read();
    if (state.ptt) {
      awaiting_ptt_confirmation_ = false;
      logger_.write(LogLevel::Info, "PTT ready after settle interval");
    }
  }

  void run() {
    bool connected = false;
    js8core::RigState last{};
    std::optional<Command> pending_key;
    auto next_poll = std::chrono::steady_clock::now();
    for (;;) {
      {
        std::lock_guard lock(mutex_);
        if (stopping_) break;
      }
      try {
        if (!connected) {
          started_ = capture_clock_ms();
          {
            std::lock_guard lock(mutex_);
            ++health_.attempts;
            health_.state = "connecting";
            health_.last_attempt = started_;
            health_.retry_at = 0;
          }
          device_->open();
          opened_ = true;
          // Never replay a key-up after a disconnect.
          if (key_may_be_on_) release();
          started_ = capture_clock_ms();
          last = device_->read();
          last.online = true;
          connected = true;
          {
            std::lock_guard lock(mutex_);
            ++health_.connections;
            health_.connected_at = capture_clock_ms();
          }
          next_poll = std::chrono::steady_clock::now() + std::chrono::milliseconds(poll_);
          publish(last);
          logger_.write(LogLevel::Info, "Rig connected");
        }
        std::deque<Command> commands;
        bool overflow, status;
        {
          std::unique_lock lock(mutex_);
          wake_.wait_for(lock, std::chrono::milliseconds(std::min(poll_, 50)), [this] {
            return stopping_ || status_requested_ || overflow_ || !commands_.empty();
          });
          if (stopping_) break;
          overflow = std::exchange(overflow_, false);
          status = std::exchange(status_requested_, false);
          commands.swap(commands_);
        }
        if (overflow) throw std::runtime_error("Rig command queue overflow");
        if (pending_key && std::any_of(commands.begin(), commands.end(),
                                       [](const Command& command) { return !command.state.ptt; })) {
          pending_key.reset();
          logger_.write(LogLevel::Warn, "PTT request cancelled while waiting for audio capture");
        }
        if (pending_key && (!ready_ || ready_->load())) {
          commands.push_front(*pending_key);
          pending_key.reset();
          logger_.write(LogLevel::Info, "Audio capture ready for PTT");
        }
        if (key_may_be_on_ && ready_ && !ready_->load())
          throw std::runtime_error("Audio capture lost while keyed");
        for (const auto& command : commands) {
          const auto& desired = command.state;
          {
            std::lock_guard lock(mutex_);
            if (stopping_) break;
          }
          if (!desired.ptt && pending_key) {
            pending_key.reset();
            logger_.write(LogLevel::Warn, "PTT request cancelled while waiting for audio capture");
          }
          if (desired.ptt && ready_ && !ready_->load()) {
            if (!pending_key) logger_.write(LogLevel::Info, "PTT waiting for first audio capture buffer");
            pending_key = command;
            continue;
          }
          if (!desired.ptt && (last.ptt || key_may_be_on_)) {
            release();
            last.ptt = false;
          }
          started_ = capture_clock_ms();
          if (command.tune && desired.rx_frequency != last.rx_frequency)
            device_->set_frequency(desired.rx_frequency);
          started_ = capture_clock_ms();
          if (command.mode && desired.mode != last.mode)
            device_->set_mode(desired.mode);
          if (desired.ptt && !last.ptt) {
            {
              std::lock_guard lock(mutex_);
              health_.ptt_confirmed = false;
            }
            key_may_be_on_ = true;
            awaiting_ptt_confirmation_ = true;
            logger_.write(LogLevel::Info, "PTT on requested through Hamlib");
            started_ = capture_clock_ms();
            device_->set_ptt(true);
          }
          started_ = capture_clock_ms();
          last = device_->read();
          confirm_ptt(last);
          if (desired.ptt && !last.ptt)
            logger_.write(LogLevel::Warn, "PTT on not yet confirmed by Hamlib");
          if (!desired.ptt && !last.ptt) key_may_be_on_ = false;
          last.online = true;
          publish(last);
        }
        if (commands.empty() && (status || std::chrono::steady_clock::now() >= next_poll)) {
          started_ = capture_clock_ms();
          try {
            last = device_->read();
          } catch (const RigFailure& error) {
            // Only one idle telemetry retry. Never retry a write or a PTT read.
            if (!error.transient || last.ptt || key_may_be_on_ || pending_key) throw;
            publish({});
            record_error(error, true);
            started_ = capture_clock_ms();
            last = device_->read();
          }
          confirm_ptt(last);
          last.online = true;
          publish(last);
        }
        if (status || !commands.empty() || std::chrono::steady_clock::now() >= next_poll)
          next_poll = std::chrono::steady_clock::now() + std::chrono::milliseconds(poll_);
      } catch (const std::exception& e) {
        publish({});
        record_error(e);
        awaiting_ptt_confirmation_ = false;
        pending_key.reset();
        unkey_and_close();
        connected = false;
        std::unique_lock lock(mutex_);
        ++health_.failures;
        int delay = retry_;
        for (std::uint64_t i = 1; i < health_.failures && delay < max_retry_; ++i)
          delay = std::min({max_retry_, delay * 2, delay < 60000 ? 60000 : max_retry_});
        if (key_may_be_on_) delay = std::min(retry_, 500);
        health_.state = key_may_be_on_ ? "release_pending" :
                        health_.failures >= 6 ? "prolonged_outage" : "retry_wait";
        health_.retry_at = capture_clock_ms() + delay;
        wake_.wait_for(lock, std::chrono::milliseconds(delay), [this] { return stopping_; });
      }
    }
    publish({});
    if (opened_) unkey_and_close();
    std::lock_guard lock(mutex_);
    health_.state = "stopped";
    health_.retry_at = 0;
  }

  std::unique_ptr<RigDevice> device_;
  int poll_, retry_, max_retry_;
  RigHealth health_;
  bool opened_ = false;
  std::int64_t started_ = 0;
  Logger& logger_;
  std::shared_ptr<std::atomic<bool>> ready_;
  int ptt_settle_ms_;
  js8core::RigStateHandler state_handler_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::thread worker_;
  struct Command {
    js8core::RigState state;
    bool tune;
    bool mode;
  };
  js8core::RigState published_{};
  std::deque<Command> commands_;
  bool stopping_ = true, online_ = false, status_requested_ = false, overflow_ = false;
  bool awaiting_ptt_confirmation_ = false;
  bool key_may_be_on_ = false;  // Worker-owned, retained across reconnects.
};
}  // namespace

std::unique_ptr<RigControlAdapter> make_rig_control(
    std::unique_ptr<RigDevice> device, int poll_ms, int reconnect_ms, Logger& logger,
    std::shared_ptr<std::atomic<bool>> ready, int ptt_settle_ms, int max_retry_ms) {
  return std::make_unique<RigControl>(std::move(device), poll_ms, reconnect_ms, logger,
                                     std::move(ready), ptt_settle_ms, max_retry_ms);
}
}  // namespace js8modem
