#include "js8modem/config.hpp"
#include "js8modem/log.hpp"
#include "js8modem/hardware.hpp"
#include "js8modem/api_server.hpp"
#include "js8modem/core_error.hpp"
#include "js8modem/browser_monitor.hpp"
#include <js8core/engine.hpp>

#include <atomic>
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
               "  js8modem --help | --list-audio | --list-rigs\n\n"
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
  if (argc == 2 && std::string_view(argv[1]) == "--network-rig-helper")
    return js8modem::network_rig_helper();
  std::filesystem::path config_path = "/etc/js8modem/js8modem.conf";
  bool check_only = false;

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--help" || arg == "-h") { help(); return 0; }
    if (arg == "--list-audio" || arg == "--list-rigs") {
      try {
        const auto entries = arg == "--list-audio" ? js8modem::list_alsa_devices()
                                                  : js8modem::list_hamlib_models();
        for (const auto& entry : entries) std::cout << entry << '\n';
        return 0;
      } catch (const std::exception& error) {
        std::cerr << "js8modem: " << error.what() << '\n';
        return 1;
      }
    }
    if (arg == "--check-config") { check_only = true; continue; }
    if (arg == "--config" && i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--")) {
      config_path = argv[++i];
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
    engine_config.tx_output_rate_hz = config.sample_rate_hz;
    engine_config.submodes = 0;
    if (config.mode_speeds.find('A') != std::string::npos) engine_config.submodes |= 1;
    if (config.mode_speeds.find('B') != std::string::npos) engine_config.submodes |= 2;
    if (config.mode_speeds.find('E') != std::string::npos) engine_config.submodes |= 4;
    auto capture_ready = std::make_shared<std::atomic<bool>>(false);
    auto vox_tx_active = std::make_shared<std::atomic<bool>>(false);
    auto last_capture = std::make_shared<std::atomic<std::int64_t>>(0);
    std::unique_ptr<js8core::AudioInput> input;
    std::unique_ptr<js8core::AudioOutput> output;
    std::unique_ptr<js8modem::RigControlAdapter> rig;
    if (config.audio_enabled) {
      input = js8modem::make_alsa_input(config, logger, capture_ready,
          config.tx_ptt_mode == "vox" ? last_capture : nullptr);
      if (config.rig_enabled) output = js8modem::make_alsa_output(config, logger);
      else if (config.tx_enabled && config.tx_ptt_mode == "vox")
        output = js8modem::make_alsa_output(config, logger, capture_ready, vox_tx_active, last_capture);
    }
    if (config.rig_enabled) {
      auto device = config.rig_model == 2 ? js8modem::make_network_rig(config)
                                          : js8modem::make_hamlib_device(config);
      rig = js8modem::make_rig_control(std::move(device),
                                      config.rig_poll_ms, config.reconnect_ms, logger, capture_ready,
                                      config.ptt_settle_ms, config.rig_reconnect_max_ms);
    }
    std::unique_ptr<js8modem::ApiServer> api;
    if (config.api_enabled) {
      api = std::make_unique<js8modem::ApiServer>(config, logger);
    }
    std::unique_ptr<js8modem::BrowserMonitor> monitor;
    if (config.monitor_enabled) monitor = std::make_unique<js8modem::BrowserMonitor>(config, rig.get(), api.get());
    std::atomic<bool> failed{false};
    js8core::EngineCallbacks callbacks;
    callbacks.on_event = [&api, &monitor](const js8core::events::Variant& event) {
      if (monitor) monitor->publish(event);
      if (!api) return;
      if (const auto* frame = std::get_if<js8core::events::Decoded>(&event)) api->publish(*frame);
      else if (const auto* frame = std::get_if<js8core::events::Js880Decoded>(&event)) api->publish(*frame);
    };
    callbacks.on_log = [&logger](js8core::LogLevel level, std::string_view message) {
      logger.write(convert_level(level), message);
    };
    callbacks.on_error = [&logger, &failed](std::string_view message) {
      if (!js8modem::is_recoverable_tx_error(message)) failed.store(true);
      logger.write(js8modem::LogLevel::Error, message);
    };
    js8core::EngineDependencies dependencies;
    dependencies.audio_in = input.get();
    dependencies.audio_out = output.get();
    dependencies.rig = rig.get();
    auto engine = js8core::make_engine(engine_config, std::move(callbacks), dependencies);
    if (config.tx_ptt_mode == "vox" && output) {
      engine->set_vox_lead_ms(config.vox_lead_ms);
      // This permits audio generation; it is not radio PTT feedback.
      engine->set_tx_ready(true);
    } else if (!output || !rig) engine->set_tx_ready(false);
    if (!engine->start()) {
      logger.write(js8modem::LogLevel::Error, "Could not start JS8Core");
      return 1;
    }
    if (monitor) {
      monitor->start();
      logger.set_sink([&monitor](const std::string& line) { monitor->log(line); });
      if (api) api->set_monitor_sink([&monitor](const std::string& line) { monitor->tx_event(line); });
      logger.write(js8modem::LogLevel::Info, "Browser monitor listening on " + config.monitor_bind + ":" + std::to_string(config.monitor_port));
    }
    if (api) {
      api->set_runtime(engine.get(), rig.get(), capture_ready, vox_tx_active, last_capture);
      api->start();
      api->set_engine_running(true);
    }
    logger.write(js8modem::LogLevel::Info, "JS8Modem started");
    while (!stopping && !failed.load() && (!api || api->running())) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (api) {
      if (!api->running()) failed.store(true);
      api->set_engine_running(false);
      api->stop();
    }
    engine->stop();
    logger.write(js8modem::LogLevel::Info, "JS8Modem stopped");
    logger.set_sink({});
    if (monitor) monitor->stop();
    return failed.load() ? 1 : 0;
  } catch (const std::exception& error) {
    std::cerr << "js8modem: " << error.what() << '\n';
    return 1;
  }
}
