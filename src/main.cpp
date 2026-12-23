#include "js8modem/config.hpp"
#include "js8modem/log.hpp"
#include <js8core/engine.hpp>

#include <chrono>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <thread>

namespace {
volatile std::sig_atomic_t stopping = 0;
void request_stop(int) { stopping = 1; }

void help() {
  std::cout << "Usage\n  js8modem [--config PATH] [--check-config]\n"
               "  js8modem --help\n\n"
               "Default configuration /etc/js8modem/js8modem.conf\n"
               "--check-config  Validate configuration and exit without starting the engine.\n";
}

js8modem::LogLevel convert_level(js8core::LogLevel level) {
  switch (level) {
    case js8core::LogLevel::Trace:
    case js8core::LogLevel::Debug: return js8modem::LogLevel::Debug;
    case js8core::LogLevel::Info: return js8modem::LogLevel::Info;
    case js8core::LogLevel::Warn: return js8modem::LogLevel::Warn;
    case js8core::LogLevel::Error: return js8modem::LogLevel::Error;
  }
  return js8modem::LogLevel::Info;
}
}  // namespace

int main(int argc, char** argv) {
  std::filesystem::path config_path = "/etc/js8modem/js8modem.conf";
  bool check_only = false;
  bool have_config = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--help" || arg == "-h") { help(); return 0; }
    if (arg == "--check-config") { check_only = true; continue; }
    if (arg == "--config" && i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--")) {
      config_path = argv[++i];
      have_config = true;
      continue;
    }
    std::cerr << "Invalid argument: " << arg << "\nUse --help for usage.\n";
    return 2;
  }

  try {
    const auto config = js8modem::load_config(config_path);
    if (check_only) {
      std::cout << "Configuration valid: " << config_path.string() << '\n';
      return 0;
    }
    js8modem::Logger logger(config.log_level);
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    js8core::EngineConfig engine_config;
    engine_config.sample_rate_hz = config.sample_rate_hz;
    js8core::EngineCallbacks callbacks;
    callbacks.on_log = [&logger](js8core::LogLevel level, std::string_view message) {
      logger.write(convert_level(level), message);
    };
    callbacks.on_error = [&logger](std::string_view message) {
      logger.write(js8modem::LogLevel::Error, message);
    };
    // No platform adapters are supplied in Phase 1.
    auto engine = js8core::make_engine(engine_config, std::move(callbacks), {});
    engine->set_tx_ready(false);
    if (!engine->start()) {
      logger.write(js8modem::LogLevel::Error, "Could not start JS8Core");
      return 1;
    }
    logger.write(js8modem::LogLevel::Info, "JS8Modem started with JS8Core; no audio or rig adapters, TX disabled");
    while (!stopping) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    engine->stop();
    logger.write(js8modem::LogLevel::Info, "JS8Modem stopped");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "js8modem: " << error.what() << '\n';
    return 1;
  }
}
