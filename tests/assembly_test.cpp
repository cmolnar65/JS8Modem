#include "js8modem/directed_assembler.hpp"

#include <cmath>
#include <ctime>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace js8modem;
namespace vc = js8core::protocol::varicode;
using Frames = std::vector<std::pair<std::string, int>>;
constexpr std::int64_t midnight = 1704067200000LL;

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

js8core::events::Decoded decoded(const std::pair<std::string, int>& frame,
                                std::int64_t slot, int mode = 0, float hz = 1300) {
  const int period = mode == 0 ? 15 : mode == 1 ? 10 : 30;
  const auto seconds = static_cast<std::time_t>((slot + (period - 1) * 1000LL) / 1000);
  std::tm utc{};
  gmtime_r(&seconds, &utc);
  js8core::events::Decoded d;
  d.data = frame.first; d.type = frame.second; d.mode = mode; d.frequency = hz;
  d.utc = utc.tm_hour * 10000 + utc.tm_min * 100 + utc.tm_sec;
  d.snr = -12;
  return d;
}

std::vector<ReceiveEvent> feed(DirectedAssembler& a, const js8core::events::Decoded& d,
                               std::int64_t observed) {
  auto frame = receive_events(d, utc_timestamp(observed)).front().second;
  return a.accept(d, frame, observed);
}

std::vector<ReceiveEvent> run(DirectedAssembler& a, const Frames& frames,
                             std::int64_t start = midnight, int mode = 0, float hz = 1300) {
  const int period = mode == 0 ? 15 : mode == 1 ? 10 : 30;
  std::vector<ReceiveEvent> all;
  for (std::size_t i = 0; i < frames.size(); ++i) {
    auto slot = start + static_cast<std::int64_t>(i) * period * 1000;
    auto events = feed(a, decoded(frames[i], slot, mode, hz), slot + (period - 1) * 1000);
    all.insert(all.end(), events.begin(), events.end());
  }
  return all;
}

const nlohmann::json* find(const std::vector<ReceiveEvent>& events, const std::string& type) {
  for (const auto& event : events) if (event.first == type) return &event.second;
  return nullptr;
}
bool reason(const std::vector<ReceiveEvent>& events, const std::string& value) {
  for (const auto& [type, data] : events)
    if (type == "RX.INCOMPLETE" && data["reason"] == value) return true;
  return false;
}

int main() {
  try {
    for (int mode : {0, 1, 4}) {
      const int submode = mode == 0 ? 0 : mode == 1 ? 1 : 2;
      for (const auto& calls : std::vector<std::pair<std::string, std::string>>{
          {"KO4YAW", "KF5HCR"}, {"EA8/KO4YAW", "KF5HCR"}, {"KO4YAW", "KF5HCR/4"},
          {"EA8/KO4YAW", "KF5HCR/4"}}) {
        auto frames = vc::build_message_frames(calls.first, "DM79", "",
          calls.second + " MSG HELLO FROM THE TEST STATION", false, false, submode);
        require(frames.size() >= 2, "fixture frames");
        DirectedAssembler a;
        auto events = run(a, frames, midnight, mode);
        auto* result = find(events, "RX.DIRECTED");
        if (!result) {
          for (const auto& [type, data] : events)
            if (type == "RX.INCOMPLETE") std::cerr << data.dump() << '\n';
          throw std::runtime_error("verified result missing");
        }
        require((*result)["source"] == calls.first && (*result)["destination"] == calls.second,
                "callsign resolution");
        require((*result)["text"] == "HELLO FROM THE TEST STATION" &&
                (*result)["integrity"]["verified"] == true &&
                (*result)["integrity"]["checksum_bits"] == 16, "checksum result");
      }
    }

    for (const auto& report : {std::pair{"-13", -13}, std::pair{"+00", 0}, std::pair{"+31", 31}}) {
      auto message = vc::build_message_frames("KO4YAW", "DM79", "",
          std::string("KF5HCR HEARTBEAT SNR ") + report.first, false, false, 0);
      require(message.size() == 1, "heartbeat response fits one frame");
      auto d = decoded(message.front(), midnight);
      auto frame = receive_events(d, utc_timestamp(midnight + 14000)).front().second;
      require(frame["classification"] == "directed" && frame["reported_snr_db"] == report.second &&
              frame["content"] == report.first && frame["snr_db"] == -12, "SNR report preserved separately from receive SNR");
      DirectedAssembler a;
      auto events = a.accept(d, frame, midnight + 14000);
      auto* result = find(events, "RX.INCOMPLETE");
      require(result && (*result)["reported_snr_db"] == report.second &&
              (*result)["text"] == report.first && (*result)["integrity"]["verified"] == false &&
              (*result)["structurally_complete"] == true, "unchecked heartbeat response retains report");
    }
    {
      auto message = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR HEARTBEAT SNR", false, false, 0);
      require(!message.empty(), "heartbeat without report fixture");
      auto d = decoded(message.front(), midnight);
      auto frame = receive_events(d, utc_timestamp(midnight + 14000)).front().second;
      require(frame["reported_snr_db"].is_null() && frame["content"] == "", "missing report remains missing");
    }
    {
      auto message = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR SNR -08", false, false, 0);
      require(!message.empty(), "SNR fixture");
      auto d = decoded(message.front(), midnight);
      auto frame = receive_events(d, utc_timestamp(midnight + 14000)).front().second;
      require(frame["reported_snr_db"] == -8 && frame["content"] == "-08", "SNR response report");
    }

    for (const auto& command : {"MSG TO:", "QUERY", "CMD"}) {
      auto message = vc::build_message_frames("KO4YAW", "DM79", "",
          std::string("KF5HCR ") + command + " HELLO STATION", false, false, 0);
      DirectedAssembler a;
      auto events = run(a, message);
      auto* result = find(events, "RX.DIRECTED");
      require(result && (*result)["text"] == "HELLO STATION", std::string("checksum command ") + command);
    }

    auto frames = vc::build_message_frames("KO4YAW", "DM79", "",
        "KF5HCR MSG THIS IS A LONGER MESSAGE FOR TESTING", false, false, 0);
    require(frames.size() >= 3, "multi-frame fixture");
    auto first = decoded(frames[0], midnight);
    auto second = decoded(frames[1], midnight + 15000);
    {
      DirectedAssembler a;
      feed(a, first, midnight + 14000);
      require(feed(a, first, midnight + 14100).empty(), "duplicate ignored");
      auto gap = feed(a, decoded(frames[2], midnight + 30000), midnight + 44000);
      // A last frame cannot complete a message with a missing middle slot.
      require(!find(gap, "RX.DIRECTED"), "missing slot not verified");
      if (frames.size() > 2) require(reason(gap, "missing_slot"), "gap diagnostic");
    }
    {
      DirectedAssembler a;
      feed(a, decoded(frames[0], midnight + 15000), midnight + 29000);
      feed(a, decoded(frames[1], midnight + 30000), midnight + 44000);
      auto late = decoded(frames[2], midnight);
      auto events = feed(a, late, midnight + 45000);
      require(reason(events, "out_of_order") && !find(events, "RX.DIRECTED"), "late frame");
    }
    {
      DirectedAssembler a;
      feed(a, first, midnight + 14000);
      auto conflict = first; conflict.data = frames[1].first;
      auto events = feed(a, conflict, midnight + 14100);
      require(reason(events, "ambiguous_slot") && !find(events, "RX.DIRECTED"), "slot conflict");
    }
    {
      DirectedAssembler a;
      feed(a, first, midnight + 14000);
      auto events = a.expire(midnight + 50000);
      require(reason(events, "timeout"), "timeout");
    }
    {
      DirectedAssembler a;
      feed(a, second, midnight + 29000);
      auto events = feed(a, first, midnight + 30000);
      require(!find(events, "RX.DIRECTED"), "out of order");
    }
    {
      DirectedAssembler a;
      auto header = frames.front();
      auto events = feed(a, decoded(header, midnight), midnight + 14000);
      int n = 0;
      auto bad = vc::pack_data_message("HELLO", &n);
      events = feed(a, decoded({bad, 2}, midnight + 15000), midnight + 29000);
      require(reason(events, "missing_checksum"), "missing checksum");
    }
    {
      DirectedAssembler a;
      feed(a, first, midnight + 14000);
      int n = 0;
      auto bad = vc::pack_data_message("HELLO BAD AAA", &n);
      auto events = feed(a, decoded({bad, 2}, midnight + 15000), midnight + 29000);
      require(reason(events, "checksum_mismatch"), "bad checksum");
    }
    {
      auto ack = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR ACK", false, false, 0);
      DirectedAssembler a;
      auto events = run(a, ack);
      require(reason(events, "integrity_not_available") && !find(events, "RX.DIRECTED"),
              "unchecked command");
    }
    {
      DirectedAssembler a;
      auto events = run(a, frames, midnight - 15000);
      require(find(events, "RX.DIRECTED") != nullptr, "midnight rollover");
    }
    {
      DirectedAssembler a;
      feed(a, first, midnight + 14000);
      auto other = decoded(frames[1], midnight + 15000, 0, 1400);
      auto events = feed(a, other, midnight + 29000);
      require(!find(events, "RX.DIRECTED"), "frequency isolation");
      events = feed(a, decoded(frames[1], midnight + 15000, 1), midnight + 24000);
      require(!find(events, "RX.DIRECTED"), "mode isolation");
    }
    {
      Config config;
      config.assembly_frequency_tolerance_hz = 0;
      DirectedAssembler a(config);
      feed(a, first, midnight + 14000);
      auto shifted = decoded(frames[1], midnight + 15000, 0, 1301);
      auto events = feed(a, shifted, midnight + 29000);
      require(!find(events, "RX.DIRECTED"), "configured frequency tolerance");
    }
    {
      Config config;
      config.assembly_max_frames = 1;
      DirectedAssembler a(config);
      feed(a, first, midnight + 14000);
      auto events = feed(a, second, midnight + 29000);
      require(reason(events, "buffer_limit"), "configured frame limit");
    }
    {
      int n = 0;
      std::string to, cmd, number;
      bool compound = false;
      auto header = vc::pack_directed_message("KF5HCR/4 MSG", "KO4YAW",
                                              &to, &compound, &cmd, &number, &n);
      require(!header.empty() && compound, "placeholder fixture");
      auto body = std::string("HELLO");
      auto payload = vc::pack_data_message(body + " " + vc::checksum16(body), &n);
      DirectedAssembler a;
      feed(a, decoded({header, 1}, midnight), midnight + 14000);
      auto events = feed(a, decoded({payload, 2}, midnight + 15000), midnight + 29000);
      require(reason(events, "unresolved_callsign") && !find(events, "RX.DIRECTED"),
              "unresolved destination");
    }
    {
      auto malformed = vc::pack72bits((3ULL << 61) | (((1ULL << 28) - 1) << 33), 0);
      auto f = decoded({malformed, 3}, midnight);
      auto events = receive_events(f, "fixture");
      require(events.front().second["classification"] == "unknown", "malformed payload");
    }
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
