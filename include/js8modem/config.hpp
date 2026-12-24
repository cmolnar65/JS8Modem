#pragma once

#include <filesystem>
#include <string>

namespace js8modem {

enum class LogLevel { Debug, Info, Warn, Error };

struct Config {
  int sample_rate_hz = 48000;
  LogLevel log_level = LogLevel::Info;
  bool audio_enabled = false;
  std::string audio_input_device;
  std::string audio_output_device;
  bool rig_enabled = false;
  int rig_model = 2;
  std::string rig_port;
  int rig_baud = 0;
  int rig_poll_ms = 1000;
  int reconnect_ms = 5000;
  bool api_enabled = true;
  std::string api_bind = "127.0.0.1";
  int api_port = 18082;
  std::string api_token;
};

Config load_config(const std::filesystem::path& path);
const char* log_level_name(LogLevel level);

}  // namespace js8modem
