#pragma once

#include "js8modem/receive_events.hpp"
#include "js8modem/config.hpp"
#include <cstdint>
#include <memory>

namespace js8modem {

// Called serially by the API worker. Only checksum-verified messages produce
// RX.DIRECTED. Other directed candidates produce diagnostic events.
class DirectedAssembler {
 public:
  explicit DirectedAssembler(const Config& config = Config{});
  ~DirectedAssembler();
  DirectedAssembler(const DirectedAssembler&) = delete;
  DirectedAssembler& operator=(const DirectedAssembler&) = delete;
  std::vector<ReceiveEvent> accept(const js8core::events::Decoded& decoded,
                                    const nlohmann::json& frame,
                                    std::int64_t observed_ms);
  std::vector<ReceiveEvent> expire(std::int64_t now_ms);
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

std::int64_t utc_milliseconds();
std::string utc_timestamp(std::int64_t milliseconds);

}  // namespace js8modem
