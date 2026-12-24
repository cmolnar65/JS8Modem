#pragma once

#include "js8modem/config.hpp"
#include "js8modem/log.hpp"
#include <js8core/audio.hpp>
#include <js8core/rig.hpp>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace js8modem {

// All device operations are performed by the rig worker.
class RigDevice {
 public:
  virtual ~RigDevice() = default;
  virtual void open() = 0;
  virtual void close() noexcept = 0;
  virtual js8core::RigState read() = 0;
  virtual void set_frequency(js8core::FrequencyHz frequency) = 0;
  virtual void set_mode(js8core::Mode mode) = 0;
  virtual void set_ptt(bool on) = 0;
};

class RigControlAdapter : public js8core::RigControl {
 public:
  virtual js8core::RigState snapshot() const = 0;
  virtual bool set_frequency(js8core::FrequencyHz frequency) = 0;
  virtual bool set_mode(js8core::Mode mode) = 0;
};

std::unique_ptr<RigControlAdapter> make_rig_control(
    std::unique_ptr<RigDevice> device, int poll_ms, int reconnect_ms, Logger& logger,
    std::shared_ptr<std::atomic<bool>> capture_ready = {}, int ptt_settle_ms = 250);
std::unique_ptr<RigDevice> make_hamlib_device(const Config& config);
std::unique_ptr<js8core::AudioInput> make_alsa_input(
    const Config& config, Logger& logger, std::shared_ptr<std::atomic<bool>> capture_ready = {});
std::unique_ptr<js8core::AudioOutput> make_alsa_output(const Config& config, Logger& logger);
std::vector<std::string> list_alsa_devices();
std::vector<std::string> list_hamlib_models();

}  // namespace js8modem
