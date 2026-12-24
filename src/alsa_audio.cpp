#include "js8modem/hardware.hpp"

#include <alsa/asoundlib.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

namespace js8modem {
namespace {
using namespace std::chrono_literals;

class Pcm {
 public:
  ~Pcm() { close(); }
  void open(const std::string& name, snd_pcm_stream_t stream, int rate, unsigned latency_us) {
    close();
    int rc = snd_pcm_open(&handle_, name.c_str(), stream, SND_PCM_NONBLOCK);
    if (rc < 0) { handle_ = nullptr; fail(rc); }
    rc = snd_pcm_set_params(handle_, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED,
                            1, rate, 0, latency_us);
    if (rc < 0) { close(); fail(rc); }
  }
  void close() noexcept {
    if (handle_) {
      snd_pcm_drop(handle_);
      snd_pcm_close(handle_);
      handle_ = nullptr;
    }
  }
  static void fail(int code) { throw std::runtime_error(snd_strerror(code)); }
  snd_pcm_t* get() const { return handle_; }
  std::chrono::nanoseconds delay(int rate) const {
    snd_pcm_sframes_t frames = 0;
    if (snd_pcm_delay(handle_, &frames) < 0 || frames < 0) frames = 0;
    return std::chrono::nanoseconds(static_cast<long long>(frames) * 1000000000LL / rate);
  }
 private:
  snd_pcm_t* handle_ = nullptr;
};

std::size_t buffer_frames(const js8core::AudioStreamParams& params) {
  if (params.format.channels != 1 || params.format.sample_type != js8core::SampleType::Int16 ||
      params.format.sample_rate <= 0)
    throw std::runtime_error("ALSA requires mono signed 16-bit PCM");
  return params.frames_per_buffer ? std::clamp<std::size_t>(params.frames_per_buffer, 64, 8192)
                                  : static_cast<std::size_t>(params.format.sample_rate / 50);
}

class AlsaInput final : public js8core::AudioInput {
 public:
  AlsaInput(Config config, Logger& logger, std::shared_ptr<std::atomic<bool>> ready,
            std::shared_ptr<std::atomic<std::int64_t>> last_capture)
      : config_(std::move(config)), logger_(logger), ready_(std::move(ready)),
        last_capture_(std::move(last_capture)) {}
  ~AlsaInput() override { stop(); }
  bool start(const js8core::AudioStreamParams& params, js8core::AudioInputHandler frames,
             js8core::AudioErrorHandler error) override {
    stop();
    const auto count = buffer_frames(params);
    running_.store(true);
    worker_ = std::thread([this, params, count, frames = std::move(frames), error = std::move(error)] {
      try { run(params, count, frames); }
      catch (const std::exception& e) {
        running_.store(false);
        if (error) error(e.what());
      }
    });
    return true;
  }
  void stop() override {
    running_.store(false);
    if (ready_) ready_->store(false);
    if (last_capture_) last_capture_->store(0);
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
  }
 private:
  void run(const js8core::AudioStreamParams& params, std::size_t count,
           const js8core::AudioInputHandler& frames) {
    std::vector<std::int16_t> samples(count);
    const int rate = params.format.sample_rate;
    Pcm pcm;
    while (running_.load()) {
      try {
        pcm.open(config_.audio_input_device, SND_PCM_STREAM_CAPTURE, rate, config_.audio_latency_us);
        // Nonblocking capture can remain PREPARED indefinitely after an
        // initial EAGAIN. Start it explicitly before waiting for samples.
        const int start_rc = snd_pcm_start(pcm.get());
        if (start_rc < 0) Pcm::fail(start_rc);
        logger_.write(LogLevel::Info, "ALSA capture connected and started");
        bool first_buffer = true;
        while (running_.load()) {
          const auto n = snd_pcm_readi(pcm.get(), samples.data(), count);
          if (n == -EAGAIN || n == -EINTR || n == 0) {
            const int ready = snd_pcm_wait(pcm.get(), 50);
            if (ready < 0 && ready != -EINTR) Pcm::fail(ready);
            continue;
          }
          if (n < 0) Pcm::fail(static_cast<int>(n));
          auto data = std::span<const std::int16_t>(samples.data(), static_cast<std::size_t>(n));
          const auto duration = std::chrono::nanoseconds(n * 1000000000LL / rate);
          js8core::AudioInputBuffer buffer{
              std::as_bytes(data), params.format, js8core::SteadyClock::now() - pcm.delay(rate) - duration};
          if (last_capture_) last_capture_->store(capture_clock_ms());
          if (ready_) ready_->store(true);
          if (first_buffer) {
            logger_.write(LogLevel::Info, "ALSA capture receiving audio buffers");
            first_buffer = false;
          }
          frames(buffer);
        }
      } catch (const std::exception& e) {
        if (ready_) ready_->store(false);
        if (last_capture_) last_capture_->store(0);
        logger_.write(LogLevel::Warn, std::string("ALSA capture unavailable: ") + e.what());
      }
      if (ready_) ready_->store(false);
      if (last_capture_) last_capture_->store(0);
      pcm.close();
      if (running_.load()) {
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(config_.reconnect_ms),
                       [this] { return !running_.load(); });
      }
    }
  }
  Config config_;
  Logger& logger_;
  std::shared_ptr<std::atomic<bool>> ready_;
  std::shared_ptr<std::atomic<std::int64_t>> last_capture_;
  std::atomic<bool> running_{false};
  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread worker_;
};

class AlsaOutput final : public js8core::AudioOutput {
 public:
  AlsaOutput(Config config, Logger& logger, std::shared_ptr<std::atomic<bool>> capture_ready,
             std::shared_ptr<std::atomic<bool>> vox_tx_active,
             std::shared_ptr<std::atomic<std::int64_t>> last_capture)
      : config_(std::move(config)), logger_(logger), capture_ready_(std::move(capture_ready)),
        vox_tx_active_(std::move(vox_tx_active)), last_capture_(std::move(last_capture)) {}
  ~AlsaOutput() override { stop(); }
  bool start(const js8core::AudioStreamParams& params, js8core::AudioOutputFill fill,
             js8core::AudioErrorHandler error) override {
    stop();
    try {
      const auto count = buffer_frames(params);
      pcm_.open(config_.audio_output_device, SND_PCM_STREAM_PLAYBACK, params.format.sample_rate, config_.audio_latency_us);
      running_.store(true);
      worker_ = std::thread([this, params, count, fill = std::move(fill), error] {
        try { run(params, count, fill); }
        catch (const std::exception& e) {
          running_.store(false);
          if (error) error(std::string("ALSA playback failed: ") + e.what());
        }
      });
      return true;
    } catch (const std::exception& e) {
      running_.store(false);
      pcm_.close();
      if (error) error(std::string("ALSA playback unavailable: ") + e.what());
      return false;
    }
  }
  void stop() override {
    running_.store(false);
    if (worker_.joinable()) worker_.join();
    pcm_.close();
  }
 private:
  void run(const js8core::AudioStreamParams& params, std::size_t count,
           const js8core::AudioOutputFill& fill) {
    std::vector<std::int16_t> samples(count);
    auto require_capture = [&] {
      if (vox_tx_active_ && vox_tx_active_->load() && !vox_capture_fresh(capture_ready_, last_capture_))
        throw std::runtime_error("VOX capture unavailable during transmission");
    };
    while (running_.load()) {
      require_capture();
      js8core::AudioOutputBuffer buffer{std::as_writable_bytes(std::span(samples)), params.format,
                                       js8core::SteadyClock::now() + pcm_.delay(params.format.sample_rate)};
      if (fill(buffer) != buffer.data.size()) throw std::runtime_error("Incomplete audio buffer");
      std::size_t sent = 0;
      while (running_.load() && sent < count) {
        require_capture();
        const auto n = snd_pcm_writei(pcm_.get(), samples.data() + sent, count - sent);
        if (n == -EAGAIN || n == -EINTR || n == 0) {
          const int ready = snd_pcm_wait(pcm_.get(), 50);
          if (ready < 0 && ready != -EINTR) Pcm::fail(ready);
        } else if (n < 0) Pcm::fail(static_cast<int>(n));
        else sent += static_cast<std::size_t>(n);
      }
    }
  }
  Config config_;
  Logger& logger_;
  std::shared_ptr<std::atomic<bool>> capture_ready_;
  std::shared_ptr<std::atomic<bool>> vox_tx_active_;
  std::shared_ptr<std::atomic<std::int64_t>> last_capture_;
  Pcm pcm_;
  std::atomic<bool> running_{false};
  std::thread worker_;
};
}  // namespace

std::unique_ptr<js8core::AudioInput> make_alsa_input(
    const Config& config, Logger& logger, std::shared_ptr<std::atomic<bool>> ready,
    std::shared_ptr<std::atomic<std::int64_t>> last_capture) {
  return std::make_unique<AlsaInput>(config, logger, std::move(ready), std::move(last_capture));
}
std::unique_ptr<js8core::AudioOutput> make_alsa_output(
    const Config& config, Logger& logger, std::shared_ptr<std::atomic<bool>> capture_ready,
    std::shared_ptr<std::atomic<bool>> vox_tx_active, std::shared_ptr<std::atomic<std::int64_t>> last_capture) {
  return std::make_unique<AlsaOutput>(config, logger, std::move(capture_ready), std::move(vox_tx_active), std::move(last_capture));
}
std::vector<std::string> list_alsa_devices() {
  void** hints = nullptr;
  const int rc = snd_device_name_hint(-1, "pcm", &hints);
  if (rc < 0) Pcm::fail(rc);
  std::vector<std::string> devices;
  for (void** hint = hints; hint && *hint; ++hint) {
    char* name = snd_device_name_get_hint(*hint, "NAME");
    char* io = snd_device_name_get_hint(*hint, "IOID");
    if (name) devices.emplace_back(std::string(name) + (io ? " (" + std::string(io) + ")" : " (input/output)"));
    std::free(name);
    std::free(io);
  }
  snd_device_name_free_hint(hints);
  return devices;
}
}  // namespace js8modem
