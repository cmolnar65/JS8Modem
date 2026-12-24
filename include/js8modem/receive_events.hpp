#pragma once

#include <js8core/engine.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace js8modem {

// Converts a decoded frame without assembling or validating a message.
using ReceiveEvent = std::pair<std::string, nlohmann::json>;
std::vector<ReceiveEvent> receive_events(const js8core::events::Decoded& frame,
                                         const std::string& observed_at);
std::vector<ReceiveEvent> receive_events(const js8core::events::Js880Decoded& frame,
                                         const std::string& observed_at);
bool valid_station_callsign(const std::string& call);
bool valid_group_destination(const std::string& call);
std::string utc_now();

}  // namespace js8modem
