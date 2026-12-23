#include "js8modem/config.hpp"

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>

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
  bool have_rate = false;
  bool have_level = false;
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
    if (key == "sample_rate_hz") {
      if (have_rate) fail("Duplicate sample_rate_hz");
      have_rate = true;
      int rate = 0;
      const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), rate);
      if (ec != std::errc{} || end != value.data() + value.size() ||
          (rate != 12000 && rate != 24000 && rate != 44100 && rate != 48000))
        fail("sample_rate_hz must be 12000, 24000, 44100 or 48000");
      config.sample_rate_hz = rate;
    } else if (key == "log_level") {
      if (have_level) fail("Duplicate log_level");
      have_level = true;
      if (value == "debug") config.log_level = LogLevel::Debug;
      else if (value == "info") config.log_level = LogLevel::Info;
      else if (value == "warn") config.log_level = LogLevel::Warn;
      else if (value == "error") config.log_level = LogLevel::Error;
      else fail("log_level must be debug, info, warn or error");
    } else {
      fail("Unknown configuration key");
    }
  }
  if (input.bad()) throw std::runtime_error("Cannot read configuration: " + path.string());
  return config;
}
}  // namespace js8modem
