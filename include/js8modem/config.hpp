#pragma once

#include <filesystem>
#include <string>

namespace js8modem {

enum class LogLevel { Debug, Info, Warn, Error };

struct Config {
  int sample_rate_hz = 48000;
  LogLevel log_level = LogLevel::Info;
};

// Throws std::runtime_error for unreadable or invalid configuration.
Config load_config(const std::filesystem::path& path);
const char* log_level_name(LogLevel level);

}  // namespace js8modem
