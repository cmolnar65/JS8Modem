#include "js8modem/config.hpp"

#include <arpa/inet.h>
#include <charconv>
#include <algorithm>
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
    else if (key == "audio_latency_us") config.audio_latency_us = integer(1000, 2000000);
    else if (key == "audio_input_device") config.audio_input_device = value;
    else if (key == "audio_output_device") config.audio_output_device = value;
    else if (key == "rig_enabled") config.rig_enabled = boolean();
    else if (key == "rig_model") config.rig_model = integer(1, 1000000);
    else if (key == "rig_port") config.rig_port = value;
    else if (key == "rig_baud") config.rig_baud = integer(0, 4000000);
    else if (key.starts_with("rig_option.")) {
      const std::string name(key.substr(11));
      if (name.empty() || name == "rig_pathname" || name == "serial_speed" ||
          !std::all_of(name.begin(), name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_';
          }) || value.empty())
        fail("Invalid Hamlib option");
      config.rig_options.emplace(name, value);
    }
    else if (key == "rig_poll_ms") config.rig_poll_ms = integer(100, 60000);
    else if (key == "reconnect_ms") config.reconnect_ms = integer(500, 300000);
    else if (key == "api_enabled") config.api_enabled = boolean();
    else if (key == "api_bind") config.api_bind = value;
    else if (key == "api_port") config.api_port = integer(1, 65535);
    else if (key == "api_token") config.api_token = value;
    else if (key == "api_max_clients") config.api_max_clients = integer(1, 1024);
    else if (key == "api_max_line_bytes") config.api_max_line_bytes = integer(256, 1048576);
    else if (key == "api_max_output_bytes") config.api_max_output_bytes = integer(1024, 16777216);
    else if (key == "api_pending_frames") config.api_pending_frames = integer(1, 65536);
    else if (key == "assembly_frequency_tolerance_hz") config.assembly_frequency_tolerance_hz = integer(0, 50);
    else if (key == "assembly_timeout_grace_ms") config.assembly_timeout_grace_ms = integer(0, 60000);
    else if (key == "assembly_max_buffers") config.assembly_max_buffers = integer(1, 4096);
    else if (key == "assembly_max_frames") config.assembly_max_frames = integer(1, 1024);
    else if (key == "assembly_max_text_bytes") config.assembly_max_text_bytes = integer(1, 65536);
    else if (key == "assembly_seen_frames") config.assembly_seen_frames = integer(1, 65536);
    else if (key == "assembly_retention_ms") config.assembly_retention_ms = integer(65000, 3600000);
    else fail("Unknown configuration key");
  }
  if (input.bad()) throw std::runtime_error("Cannot read configuration: " + path.string());
  if (config.audio_enabled && (config.audio_input_device.empty() || config.audio_output_device.empty()))
    throw std::runtime_error("audio_enabled requires explicit audio_input_device and audio_output_device");
  if (config.rig_enabled && config.rig_port.empty())
    throw std::runtime_error("rig_enabled requires an explicit rig_port");
  in_addr address{};
  if ((!config.api_bind.empty() || config.api_enabled) &&
      inet_pton(AF_INET, config.api_bind.c_str(), &address) != 1)
    throw std::runtime_error("Set api_bind to a numeric IPv4 address when the API is enabled");
  if (config.api_enabled && config.api_port == 0)
    throw std::runtime_error("Set api_port when the API is enabled");
  if (config.api_enabled && (ntohl(address.s_addr) >> 24) != 127 && config.api_token.size() < 16)
    throw std::runtime_error("Non-loopback API binding requires an api_token of at least 16 characters");
  if (!config.api_token.empty() && config.api_token.size() < 16)
    throw std::runtime_error("api_token must be empty or at least 16 characters");
  return config;
}
}  // namespace js8modem
