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
                                 "sample_rate_hz=12000\nsample_rate_hz=24000"}) {
      write(invalid);
      bool rejected = false;
      try { (void)js8modem::load_config(path); }
      catch (const std::runtime_error&) { rejected = true; }
      if (!rejected) throw std::runtime_error("Invalid configuration accepted");
    }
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
