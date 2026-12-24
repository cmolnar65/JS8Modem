#pragma once
#include "js8modem/config.hpp"
#include "js8modem/hardware.hpp"
#include <js8core/engine.hpp>
#include <memory>
#include <string>

namespace js8modem {
class ApiServer;
class BrowserMonitor {
 public:
  BrowserMonitor(const Config&, RigControlAdapter*, ApiServer*);
  ~BrowserMonitor();
  BrowserMonitor(const BrowserMonitor&) = delete;
  BrowserMonitor& operator=(const BrowserMonitor&) = delete;
  void start();
  void stop();
  void publish(const js8core::events::Variant&) noexcept;
  void log(const std::string&) noexcept;
  void tx_event(const std::string&) noexcept;
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
