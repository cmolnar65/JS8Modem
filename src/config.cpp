#include "js8modem/config.hpp"

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace js8modem {
namespace {
std::string_view trim(std::string_view value) {
  constexpr std::string_view whitespace = " \t\r\n";
  const auto first = value.find_first_not_of(whitespace);
  if (first == value.npos) return {};
  return value.substr(first, value.find_last_not_of(whitespace) - first + 1);
}
}  // namespace

const char* log_level_name(LogLevel level) {
  switch (level) {
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warn: return "warn";
    case LogLevel::Error: return "error";
  }
  return "unknown";
}

Config load_config(const std::filesystem::path& path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error("Cannot open configuration: " + path.string());
  Config config;
  std::unordered_set<std::string> seen;
  std::string line;
  std::size_t number = 0;
  while (std::getline(input, line)) {
    ++number;
    auto fail = [&](std::string_view reason) {
      throw std::runtime_error(path.string() + ":" + std::to_string(number) + ": " + std::string(reason));
    };
    auto value = trim(line);
    if (value.empty() || value.front() == '#' || value.front() == ';') continue;
    const auto eq = value.find('=');
    if (eq == value.npos) fail("Expected key=value");
    const auto key = trim(value.substr(0, eq));
    value = trim(value.substr(eq + 1));
    if (!seen.emplace(key).second) fail("Duplicate configuration key");
    auto integer = [&](int low, int high) {
      int result = 0;
      const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), result);
      if (ec != std::errc{} || end != value.data() + value.size() || result < low || result > high)
        fail("Invalid integer for " + std::string(key));
      return result;
    };
    auto boolean = [&] {
      if (value == "true") return true;
      if (value == "false") return false;
      fail("Expected true or false");
      return false;
    };
    if (key == "sample_rate_hz") {
      config.sample_rate_hz = integer(12000, 48000);
      if (config.sample_rate_hz != 12000 && config.sample_rate_hz != 24000 &&
          config.sample_rate_hz != 44100 && config.sample_rate_hz != 48000)
        fail("sample_rate_hz must be 12000, 24000, 44100 or 48000");
    } else if (key == "log_level") {
      if (value == "debug") config.log_level = LogLevel::Debug;
      else if (value == "info") config.log_level = LogLevel::Info;
      else if (value == "warn") config.log_level = LogLevel::Warn;
      else if (value == "error") config.log_level = LogLevel::Error;
      else fail("log_level must be debug, info, warn or error");
    } else if (key == "audio_enabled") config.audio_enabled = boolean();
    else if (key == "audio_input_device") config.audio_input_device = value;
    else if (key == "audio_output_device") config.audio_output_device = value;
    else if (key == "rig_enabled") config.rig_enabled = boolean();
    else if (key == "rig_model") config.rig_model = integer(1, 1000000);
    else if (key == "rig_port") config.rig_port = value;
    else if (key == "rig_baud") config.rig_baud = integer(0, 4000000);
    else if (key == "rig_poll_ms") config.rig_poll_ms = integer(100, 60000);
    else if (key == "reconnect_ms") config.reconnect_ms = integer(500, 300000);
    else fail("Unknown configuration key");
  }
  if (input.bad()) throw std::runtime_error("Cannot read configuration: " + path.string());
  if (config.audio_enabled && (config.audio_input_device.empty() || config.audio_output_device.empty()))
    throw std::runtime_error("audio_enabled requires explicit audio_input_device and audio_output_device");
  if (config.rig_enabled && config.rig_port.empty())
    throw std::runtime_error("rig_enabled requires an explicit rig_port");
  return config;
}
}  // namespace js8modem
