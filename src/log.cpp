#include "js8modem/log.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>

namespace js8modem {
void Logger::write(LogLevel level, std::string_view message) {
  if (level < minimum_) return;
  const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm utc{};
  gmtime_r(&now, &utc);
  std::lock_guard lock(mutex_);
  std::cerr << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ") << " "
            << log_level_name(level) << " " << message << '\n';
}
}  // namespace js8modem
