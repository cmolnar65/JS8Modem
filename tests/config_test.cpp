#include "js8modem/config.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const auto path = std::filesystem::path(argv[1]) / "config-test-input.conf";
  auto write = [&](const std::string& text) {
    std::ofstream out(path);
    out << text;
    if (!out) throw std::runtime_error("Cannot write test configuration");
  };
  try {
    write("# comment\n sample_rate_hz = 44100\nlog_level=debug\n");
    auto config = js8modem::load_config(path);
    if (config.sample_rate_hz != 44100 || config.log_level != js8modem::LogLevel::Debug)
      throw std::runtime_error("Incorrect parsed settings");
    write("");
    config = js8modem::load_config(path);
    if (config.sample_rate_hz != 48000 || config.log_level != js8modem::LogLevel::Info)
      throw std::runtime_error("Incorrect defaults");
    for (const auto* invalid : {"sample_rate_hz=123", "sample_rate_hz=48000junk",
                                 "log_level=trace", "unknown=value", "missing equals",
                                 "log_level=info\nlog_level=debug",
                                 "sample_rate_hz=12000\nsample_rate_hz=24000",
                                 "audio_enabled=true", "rig_enabled=true", "rig_poll_ms=0",
                                 "rig_reconnect_max_ms=499", "rig_network_timeout_ms=60001",
                                 "audio_enabled=yes", "reconnect_ms=1", "api_port=0", "api_bind=localhost",
                                 "api_enabled=true\napi_bind=0.0.0.0\napi_port=18082", "api_enabled=true", "api_token=short"}) {
      write(invalid);
      bool rejected = false;
      try { (void)js8modem::load_config(path); }
      catch (const std::runtime_error&) { rejected = true; }
      if (!rejected) throw std::runtime_error("Invalid configuration accepted");
    }
    write("api_enabled=true\napi_bind=192.0.2.10\napi_port=19000\napi_token=test-token-123456789\n"
          "rig_option.serial_parity=None\nassembly_frequency_tolerance_hz=3\napi_max_clients=4\n");
    config = js8modem::load_config(path);
    if (config.api_bind != "192.0.2.10" || config.api_port != 19000 ||
        config.rig_options.at("serial_parity") != "None" ||
        config.assembly_frequency_tolerance_hz != 3 || config.api_max_clients != 4)
      throw std::runtime_error("Network and hardware options not parsed");
    write("audio_enabled=true\naudio_input_device=radio_in\naudio_output_device=radio_out\n"
          "rig_enabled=true\nrig_model=2\nrig_port=127.0.0.1:4532\nrig_poll_ms=500\nreconnect_ms=1000\n");
    config = js8modem::load_config(path);
    if (!config.audio_enabled || !config.rig_enabled || config.rig_port != "127.0.0.1:4532" ||
        config.audio_input_device != "radio_in" || config.rig_poll_ms != 500)
      throw std::runtime_error("Hardware settings not parsed");
    std::filesystem::remove(path);
    bool rejected = false;
    try { (void)js8modem::load_config(path); }
    catch (const std::runtime_error&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Missing configuration accepted");
  } catch (const std::exception& error) {
    std::filesystem::remove(path);
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
