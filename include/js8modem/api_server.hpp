#pragma once

#include "js8modem/config.hpp"
#include "js8modem/log.hpp"
#include "js8modem/hardware.hpp"
#include <js8core/engine.hpp>
#include <memory>
#include <functional>
#include <string>

namespace js8modem {

class ApiServer {
 public:
  ApiServer(const Config& config, Logger& logger);
  ~ApiServer();
  ApiServer(const ApiServer&) = delete;
  ApiServer& operator=(const ApiServer&) = delete;
  void start();
  void stop();
  void set_engine_running(bool running);
  void set_runtime(js8core::Js8Engine* engine, RigControlAdapter* rig,
                   std::shared_ptr<std::atomic<bool>> capture_ready = {},
                   std::shared_ptr<std::atomic<bool>> vox_tx_active = {},
                   std::shared_ptr<std::atomic<std::int64_t>> last_capture = {});
  void publish(const js8core::events::Decoded& frame) noexcept;
  void publish(const js8core::events::Js880Decoded& frame) noexcept;
  bool running() const;
  int bound_port() const;
  double tx_offset() const;
  void set_monitor_sink(std::function<void(const std::string&)> sink);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace js8modem
