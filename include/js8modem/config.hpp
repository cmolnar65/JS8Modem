#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>
#include <cstdint>
#include <utility>

namespace js8modem {

enum class LogLevel { Debug, Info, Warn, Error };

struct Config {
  int sample_rate_hz = 48000;
  LogLevel log_level = LogLevel::Info;
  bool audio_enabled = false;
  int audio_latency_us = 100000;
  std::string audio_input_device;
  std::string audio_output_device;
  bool rig_enabled = false;
  int rig_model = 2;
  std::string rig_port;
  int rig_baud = 0;
  std::map<std::string, std::string> rig_options;
  int rig_poll_ms = 1000;
  int reconnect_ms = 5000;
  int rig_reconnect_max_ms = 120000;
  int rig_network_timeout_ms = 10000;
  int ptt_settle_ms = 250;
  bool api_enabled = false;
  std::string api_bind;
  int api_port = 0;
  std::string api_token;
  int api_max_clients = 32;
  int api_max_line_bytes = 65536;
  int api_max_output_bytes = 262144;
  int api_pending_frames = 1024;
  bool monitor_enabled = false;
  std::string monitor_bind = "127.0.0.1";
  int monitor_port = 18083;
  std::string monitor_allow = "127.0.0.1/32";
  bool tx_enabled = false;
  std::string tx_ptt_mode = "hamlib";
  int vox_lead_ms = 300;
  std::uint64_t vox_frequency_hz = 0;
  int tx_queue_limit = 16;
  std::string station_callsign;
  std::string station_grid;
  double tx_audio_frequency_hz = 1500.0;
  double tx_delay_s = 0.0;
  std::string mode_speeds = "A,B,E";
  int assembly_frequency_tolerance_hz = 5;
  int assembly_timeout_grace_ms = 5000;
  int assembly_max_buffers = 128;
  int assembly_max_frames = 128;
  int assembly_max_text_bytes = 4096;
  int assembly_seen_frames = 2048;
  int assembly_retention_ms = 120000;
};

Config load_config(const std::filesystem::path& path);
std::vector<std::pair<std::uint32_t, std::uint32_t>> parse_monitor_networks(const std::string& value);
const char* log_level_name(LogLevel level);

}  // namespace js8modem
