#include "js8modem/hardware.hpp"

#include <stdexcept>

int main() {
  js8modem::Config config;
  config.rig_model = 1;  // Hamlib's in-process dummy model.
  config.rig_options["ptt_type"] = "RIG";  // Require real dummy readback instead of the write cache.
  config.rig_port = "/dev/null";
  auto device = js8modem::make_hamlib_device(config);
  device->open();
  device->set_frequency(14078000);
  device->set_mode(js8core::Mode::USB);
  device->set_ptt(true);
  try {
    const auto keyed = device->read();
    if (!keyed.online || keyed.rx_frequency != 14078000 ||
        keyed.mode != js8core::Mode::USB || !keyed.ptt)
      throw std::runtime_error("Hamlib dummy state mismatch");
  } catch (...) {
    device->set_ptt(false);
    throw;
  }
  device->set_ptt(false);
  if (device->read().ptt) throw std::runtime_error("Hamlib dummy PTT remained on");
  device->close();
}
