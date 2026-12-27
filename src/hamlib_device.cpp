#include "js8modem/hardware.hpp"

#include <hamlib/rig.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace js8modem {
namespace {
void check(int result, const char* operation, bool idle_read = false) {
  if (result != RIG_OK)
    throw RigFailure(operation, result, idle_read && (result == -RIG_BUSBUSY || result == -RIG_ETIMEOUT));
}

js8core::Mode from_mode(rmode_t mode) {
  using M = js8core::Mode;
  switch (mode) {
    case RIG_MODE_CW: return M::CW;
    case RIG_MODE_CWR: return M::CW_R;
    case RIG_MODE_USB: return M::USB;
    case RIG_MODE_LSB: return M::LSB;
    case RIG_MODE_RTTY: return M::FSK;
    case RIG_MODE_RTTYR: return M::FSK_R;
    case RIG_MODE_PKTUSB: return M::DIG_U;
    case RIG_MODE_PKTLSB: return M::DIG_L;
    case RIG_MODE_AM: return M::AM;
    case RIG_MODE_FM: return M::FM;
    case RIG_MODE_PKTFM: return M::DIG_FM;
    default: return M::Unk;
  }
}

rmode_t to_mode(js8core::Mode mode) {
  using M = js8core::Mode;
  switch (mode) {
    case M::CW: return RIG_MODE_CW;
    case M::CW_R: return RIG_MODE_CWR;
    case M::USB: return RIG_MODE_USB;
    case M::LSB: return RIG_MODE_LSB;
    case M::FSK: return RIG_MODE_RTTY;
    case M::FSK_R: return RIG_MODE_RTTYR;
    case M::DIG_U: return RIG_MODE_PKTUSB;
    case M::DIG_L: return RIG_MODE_PKTLSB;
    case M::AM: return RIG_MODE_AM;
    case M::FM: return RIG_MODE_FM;
    case M::DIG_FM: return RIG_MODE_PKTFM;
    default: throw std::runtime_error("Unsupported rig mode");
  }
}

class HamlibDevice final : public RigDevice {
 public:
  explicit HamlibDevice(Config config) : config_(std::move(config)) {}
  ~HamlibDevice() override { close(); }

  void open() override {
    close();
    close_error_ = 0;
    rig_ = rig_init(static_cast<rig_model_t>(config_.rig_model));
    if (!rig_) throw std::runtime_error("rig_init failed");
    try {
      const auto path = rig_token_lookup(rig_, "rig_pathname");
      if (path == RIG_CONF_END) throw std::runtime_error("Rig has no pathname setting");
      check(rig_set_conf(rig_, path, config_.rig_port.c_str()), "set rig path");
      if (config_.rig_baud) {
        const auto baud = rig_token_lookup(rig_, "serial_speed");
        if (baud == RIG_CONF_END) throw std::runtime_error("Rig has no serial speed setting");
        check(rig_set_conf(rig_, baud, std::to_string(config_.rig_baud).c_str()), "set baud");
      }
      for (const auto& [name, value] : config_.rig_options) {
        const auto token = rig_token_lookup(rig_, name.c_str());
        if (token == RIG_CONF_END) throw std::runtime_error("Unknown Hamlib option: " + name);
        check(rig_set_conf(rig_, token, value.c_str()), ("set Hamlib option " + name).c_str());
      }
      check(rig_open(rig_), "open rig");
      opened_ = true;
    } catch (...) {
      close();
      throw;
    }
  }

  void close() noexcept override {
    if (!rig_) return;
    if (opened_) close_error_ = rig_close(rig_);
    const int cleanup = rig_cleanup(rig_);
    if (!close_error_) close_error_ = cleanup;
    rig_ = nullptr;
    opened_ = false;
  }

  int close_error() const noexcept override { return close_error_; }

  bool read_ptt() override {
    ptt_t ptt = RIG_PTT_OFF;
    // Hamlib 4.6 shares the cache timeout across fields. Restore it even on
    // error, so checking PTT never changes frequency or mode caching.
    const int previous = rig_get_cache_timeout_ms(rig_, HAMLIB_CACHE_PTT);
    if (previous < 0) throw RigFailure("get PTT cache timeout", previous);
    check(rig_set_cache_timeout_ms(rig_, HAMLIB_CACHE_PTT, 0), "disable PTT cache");
    const int result = rig_get_ptt(rig_, RIG_VFO_CURR, &ptt);
    check(rig_set_cache_timeout_ms(rig_, HAMLIB_CACHE_PTT, previous), "restore PTT cache");
    check(result, "read PTT");
    return ptt != RIG_PTT_OFF;
  }

  js8core::RigState read() override {
    freq_t frequency = 0;
    rmode_t mode = RIG_MODE_NONE;
    pbwidth_t width = 0;
    check(rig_get_freq(rig_, RIG_VFO_CURR, &frequency), "read frequency", true);
    check(rig_get_mode(rig_, RIG_VFO_CURR, &mode, &width), "read mode", true);
    if (!std::isfinite(frequency) || frequency <= 0 ||
        frequency > static_cast<double>(std::numeric_limits<js8core::FrequencyHz>::max()) / 2)
      throw std::runtime_error("Invalid rig frequency");
    js8core::RigState state;
    state.online = true;
    state.rx_frequency = state.tx_frequency = static_cast<js8core::FrequencyHz>(frequency);
    state.mode = from_mode(mode);
    state.ptt = read_ptt();
    return state;
  }

  void set_frequency(js8core::FrequencyHz frequency) override {
    check(rig_set_freq(rig_, RIG_VFO_CURR, static_cast<freq_t>(frequency)), "set frequency");
  }
  void set_mode(js8core::Mode mode) override {
    check(rig_set_mode(rig_, RIG_VFO_CURR, to_mode(mode), RIG_PASSBAND_NOCHANGE), "set mode");
  }
  void set_ptt(bool on) override {
    check(rig_set_ptt(rig_, RIG_VFO_CURR, on ? RIG_PTT_ON : RIG_PTT_OFF), "set PTT");
  }

 private:
  Config config_;
  RIG* rig_ = nullptr;
  int close_error_ = 0;
  bool opened_ = false;
};

int collect_model(const rig_caps* caps, rig_ptr_t data) {
  if (caps && data) {
    auto& models = *static_cast<std::vector<std::string>*>(data);
    models.push_back(std::to_string(caps->rig_model) + " " +
        (caps->mfg_name ? caps->mfg_name : "") + " " + (caps->model_name ? caps->model_name : ""));
  }
  return 1;
}
}  // namespace

std::unique_ptr<RigDevice> make_hamlib_device(const Config& config) {
  return std::make_unique<HamlibDevice>(config);
}

std::vector<std::string> list_hamlib_models() {
  std::vector<std::string> models;
  rig_load_all_backends();
  check(rig_list_foreach(collect_model, &models), "list rigs");
  std::sort(models.begin(), models.end());
  return models;
}
}  // namespace js8modem
