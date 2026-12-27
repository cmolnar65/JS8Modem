#pragma once

#include "js8modem/hardware.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>

namespace js8modem {
inline nlohmann::json rig_health(const RigControlAdapter* rig) {
  using json = nlohmann::json;
  const auto h = rig ? rig->health() : RigHealth{};
  const auto now = capture_clock_ms();
  auto age = [now](std::int64_t time) { return time ? json(now - time) : json(nullptr); };
  return {{"connection_state", h.state}, {"online", h.online},
          {"connection_attempts", h.attempts}, {"successful_connections", h.connections},
          {"consecutive_failures", h.failures}, {"cleanup_errors", h.cleanup_errors},
          {"transient_reads", h.transient_reads}, {"last_attempt_age_ms", age(h.last_attempt)},
          {"connection_age_ms", h.online ? age(h.connected_at) : json(nullptr)},
          {"last_successful_poll_age_ms", age(h.last_poll)},
          {"last_error", h.last_error.empty() ? json(nullptr) : json(h.last_error)},
          {"last_error_code", h.error_code}, {"last_error_age_ms", age(h.last_failure)},
          {"last_error_duration_ms", h.error_duration_ms},
          {"next_retry_ms", h.retry_at ? json(std::max<std::int64_t>(0, h.retry_at - now)) : json(nullptr)},
          {"release_pending", h.release_pending}, {"ptt_confirmed", h.ptt_confirmed},
          {"ptt", h.ptt_confirmed ? json(h.ptt) : json(nullptr)}};
}
}  // namespace js8modem
