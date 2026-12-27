#include "js8modem/config.hpp"

#include <arpa/inet.h>
#include <charconv>
#include <algorithm>
#include <cmath>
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

std::vector<std::pair<std::uint32_t, std::uint32_t>> parse_monitor_networks(const std::string& value) {
  std::vector<std::pair<std::uint32_t, std::uint32_t>> result;
  std::size_t start = 0;
  while (start <= value.size()) {
    auto end = value.find(',', start);
    auto item = trim(std::string_view(value).substr(start, end == std::string::npos ? value.size() - start : end - start));
    auto slash = item.find('/');
    const std::string ip(item.substr(0, slash));
    in_addr address{};
    if (inet_pton(AF_INET, ip.c_str(), &address) != 1) throw std::runtime_error("Invalid monitor_allow IPv4 address");
    int bits = 32;
    if (slash != item.npos) {
      auto prefix = item.substr(slash + 1);
      auto [p, ec] = std::from_chars(prefix.data(), prefix.data() + prefix.size(), bits);
      if (prefix.empty() || ec != std::errc{} || p != prefix.data() + prefix.size() || bits < 0 || bits > 32)
        throw std::runtime_error("Invalid monitor_allow prefix");
    }
    const std::uint32_t mask = bits == 0 ? 0 : 0xffffffffu << (32 - bits);
    result.emplace_back(ntohl(address.s_addr) & mask, mask);
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return result;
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
    else if (key == "rig_reconnect_max_ms") config.rig_reconnect_max_ms = integer(500, 600000);
    else if (key == "rig_network_timeout_ms") config.rig_network_timeout_ms = integer(500, 60000);
    else if (key == "ptt_settle_ms") config.ptt_settle_ms = integer(0, 5000);
    else if (key == "api_enabled") config.api_enabled = boolean();
    else if (key == "api_bind") config.api_bind = value;
    else if (key == "api_port") config.api_port = integer(1, 65535);
    else if (key == "api_token") config.api_token = value;
    else if (key == "api_max_clients") config.api_max_clients = integer(1, 1024);
    else if (key == "api_max_line_bytes") config.api_max_line_bytes = integer(256, 1048576);
    else if (key == "api_max_output_bytes") config.api_max_output_bytes = integer(1024, 16777216);
    else if (key == "api_pending_frames") config.api_pending_frames = integer(1, 65536);
    else if (key == "monitor_enabled") config.monitor_enabled = boolean();
    else if (key == "monitor_bind") config.monitor_bind = value;
    else if (key == "monitor_port") config.monitor_port = integer(1, 65535);
    else if (key == "monitor_allow") config.monitor_allow = value;
    else if (key == "tx_enabled") config.tx_enabled = boolean();
    else if (key == "tx_ptt_mode") {
      if (value != "hamlib" && value != "vox") fail("tx_ptt_mode must be hamlib or vox");
      config.tx_ptt_mode = value;
    }
    else if (key == "vox_lead_ms") config.vox_lead_ms = integer(0, 5000);
    else if (key == "vox_frequency_hz") {
      std::uint64_t frequency = 0;
      const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), frequency);
      if (value.empty() || ec != std::errc{} || end != value.data() + value.size()) fail("Invalid vox_frequency_hz");
      config.vox_frequency_hz = frequency;
    }
    else if (key == "tx_queue_limit") config.tx_queue_limit = integer(1, 256);
    else if (key == "station_callsign") config.station_callsign = value;
    else if (key == "station_grid") config.station_grid = value;
    else if (key == "tx_audio_frequency_hz") {
      try { std::size_t used = 0; config.tx_audio_frequency_hz = std::stod(std::string(value), &used);
        if (used != value.size() || !std::isfinite(config.tx_audio_frequency_hz) || config.tx_audio_frequency_hz < 100.0 || config.tx_audio_frequency_hz > 4000.0) fail("tx_audio_frequency_hz must be 100 through 4000 Hz");
      } catch (const std::exception&) { fail("Invalid tx_audio_frequency_hz"); }
    } else if (key == "tx_delay_s") {
      try { std::size_t used = 0; config.tx_delay_s = std::stod(std::string(value), &used);
        if (used != value.size() || !std::isfinite(config.tx_delay_s) || config.tx_delay_s < 0.0 || config.tx_delay_s > 30.0) fail("tx_delay_s must be 0 through 30 seconds");
      } catch (const std::exception&) { fail("Invalid tx_delay_s"); }
    } else if (key == "mode_speeds") {
      if (value.empty()) fail("mode_speeds must contain A, B or E");
      std::unordered_set<std::string> speeds;
      std::size_t start = 0;
      while (start <= value.size()) {
        const auto end = value.find(',', start);
        const auto speed = trim(value.substr(start, end == value.npos ? value.size() - start : end - start));
        if ((speed != "A" && speed != "B" && speed != "E") || !speeds.emplace(speed).second) fail("mode_speeds must be a comma-separated list of unique A, B and E values");
        if (end == value.npos) break;
        start = end + 1;
      }
      config.mode_speeds = value;
    }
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
  in_addr monitor_address{};
  if (inet_pton(AF_INET, config.monitor_bind.c_str(), &monitor_address) != 1)
    throw std::runtime_error("monitor_bind must be a numeric IPv4 address");
  parse_monitor_networks(config.monitor_allow);
  if ((!config.api_bind.empty() || config.api_enabled) &&
      inet_pton(AF_INET, config.api_bind.c_str(), &address) != 1)
    throw std::runtime_error("Set api_bind to a numeric IPv4 address when the API is enabled");
  if (config.api_enabled && config.api_port == 0)
    throw std::runtime_error("Set api_port when the API is enabled");
  if (config.api_enabled && (ntohl(address.s_addr) >> 24) != 127 && config.api_token.size() < 16)
    throw std::runtime_error("Non-loopback API binding requires an api_token of at least 16 characters");
  if (!config.api_token.empty() && config.api_token.size() < 16)
    throw std::runtime_error("api_token must be empty or at least 16 characters");
  if (config.tx_ptt_mode == "vox" && config.rig_enabled)
    throw std::runtime_error("VOX mode requires rig_enabled=false; mixed CAT and VOX is not supported");
  if (config.tx_enabled) {
    if (!config.api_enabled) throw std::runtime_error("tx_enabled requires api_enabled");
    if (!config.audio_enabled || (config.tx_ptt_mode == "hamlib" && !config.rig_enabled))
      throw std::runtime_error("tx_enabled requires audio and, for Hamlib mode, rig hardware");
    if (config.station_callsign.empty() || config.station_grid.empty()) throw std::runtime_error("tx_enabled requires station_callsign and station_grid");
    if (config.station_callsign.size() > 10 || (config.station_grid.size() != 4 && config.station_grid.size() != 6 && config.station_grid.size() != 8 && config.station_grid.size() != 10))
      throw std::runtime_error("Invalid station identity for transmission");
    bool has_letter = false, has_digit = false;
    for (const char ch : config.station_callsign) {
      if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) has_letter = true;
      else if (ch >= '0' && ch <= '9') has_digit = true;
      else if (ch != '/') throw std::runtime_error("Invalid station_callsign");
    }
    if (!has_letter || !has_digit) throw std::runtime_error("Invalid station_callsign");
    const auto& grid = config.station_grid;
    auto letter = [](char ch, char last) { return (ch >= 'A' && ch <= last) || (ch >= 'a' && ch <= static_cast<char>(last + ('a' - 'A'))); };
    bool valid_grid = letter(grid[0], 'R') && letter(grid[1], 'R') && grid[2] >= '0' && grid[2] <= '9' && grid[3] >= '0' && grid[3] <= '9';
    if (grid.size() >= 6) valid_grid = valid_grid && letter(grid[4], 'X') && letter(grid[5], 'X');
    if (grid.size() >= 8) valid_grid = valid_grid && grid[6] >= '0' && grid[6] <= '9' && grid[7] >= '0' && grid[7] <= '9';
    if (grid.size() >= 10) valid_grid = valid_grid && letter(grid[8], 'X') && letter(grid[9], 'X');
    if (!valid_grid) throw std::runtime_error("Invalid station_grid; expected a 4-, 6-, 8- or 10-character Maidenhead locator");
  }
  return config;
}
}  // namespace js8modem
