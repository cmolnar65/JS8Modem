#pragma once

#include "js8modem/config.hpp"
#include <mutex>
#include <string_view>

namespace js8modem {

class Logger {
 public:
  explicit Logger(LogLevel minimum) : minimum_(minimum) {}
  void write(LogLevel level, std::string_view message);
 private:
  LogLevel minimum_;
  std::mutex mutex_;
};

}  // namespace js8modem
