#pragma once
#include <string_view>

namespace js8modem {
// JS8Core reports these per-transmission failures through its general error
// callback. Other errors retain the existing fatal handling.
inline bool is_recoverable_tx_error(std::string_view message) {
  return message == "TX aborted: PTT missed two frame start deadlines" ||
         message == "TX aborted: PTT readiness lost during frame";
}
}  // namespace js8modem
