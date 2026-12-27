#pragma once

#include "js8modem/config.hpp"
#include "js8modem/log.hpp"
#include <js8core/audio.hpp>
#include <js8core/rig.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <stdexcept>
#include <vector>

namespace js8modem {

inline std::int64_t capture_clock_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline bool vox_capture_fresh(const std::shared_ptr<std::atomic<bool>>& ready,
                              const std::shared_ptr<std::atomic<std::int64_t>>& last_capture) {
  if (!ready || !last_capture || !ready->load()) return false;
  const auto last = last_capture->load();
  const auto now = capture_clock_ms();
  return last > 0 && now >= last && now - last <= 2000;
}

struct RigFailure : std::runtime_error {
  int code;
  bool transient;
  RigFailure(const std::string& operation, int error, bool recoverable = false)
      : std::runtime_error(operation), code(error), transient(recoverable) {}
};

struct RigHealth {
  std::string state = "disabled", last_error;
  std::uint64_t attempts = 0, connections = 0, failures = 0, cleanup_errors = 0, transient_reads = 0;
  std::int64_t connected_at = 0, last_poll = 0, retry_at = 0, last_attempt = 0, last_failure = 0;
  std::int64_t error_duration_ms = 0;
  int error_code = 0;
  bool online = false, ptt = false, ptt_confirmed = false, release_pending = false;
};

// All device operations are performed by the rig worker.
class RigDevice {
 public:
  virtual ~RigDevice() = default;
  virtual void open() = 0;
  virtual void close() noexcept = 0;
  virtual int close_error() const noexcept { return 0; }
  virtual bool read_ptt() { return read().ptt; }
  virtual js8core::RigState read() = 0;
  virtual void set_frequency(js8core::FrequencyHz frequency) = 0;
  virtual void set_mode(js8core::Mode mode) = 0;
  virtual void set_ptt(bool on) = 0;
};

class RigControlAdapter : public js8core::RigControl {
 public:
  virtual RigHealth health() const = 0;
  virtual js8core::RigState snapshot() const = 0;
  virtual bool set_frequency(js8core::FrequencyHz frequency) = 0;
  virtual bool set_mode(js8core::Mode mode) = 0;
};

std::unique_ptr<RigControlAdapter> make_rig_control(
    std::unique_ptr<RigDevice> device, int poll_ms, int reconnect_ms, Logger& logger,
    std::shared_ptr<std::atomic<bool>> capture_ready = {}, int ptt_settle_ms = 250,
    int max_retry_ms = 120000);
std::unique_ptr<RigDevice> make_network_rig(const Config& config);
int network_rig_helper();
std::unique_ptr<RigDevice> make_hamlib_device(const Config& config);
std::unique_ptr<js8core::AudioInput> make_alsa_input(
    const Config& config, Logger& logger, std::shared_ptr<std::atomic<bool>> capture_ready = {},
    std::shared_ptr<std::atomic<std::int64_t>> last_capture = {});
std::unique_ptr<js8core::AudioOutput> make_alsa_output(
    const Config& config, Logger& logger,
    std::shared_ptr<std::atomic<bool>> capture_ready = {},
    std::shared_ptr<std::atomic<bool>> vox_tx_active = {},
    std::shared_ptr<std::atomic<std::int64_t>> last_capture = {});
std::vector<std::string> list_alsa_devices();
std::vector<std::string> list_hamlib_models();

}  // namespace js8modem
