#pragma once

#include "js8modem/config.hpp"
#include <mutex>
#include <functional>
#include <string>
#include <string_view>

namespace js8modem {

class Logger {
 public:
  explicit Logger(LogLevel minimum) : minimum_(minimum) {}
  void write(LogLevel level, std::string_view message);
  void set_sink(std::function<void(const std::string&)> sink);
 private:
  LogLevel minimum_;
  std::mutex mutex_;
  std::function<void(const std::string&)> sink_;
};

}  // namespace js8modem
