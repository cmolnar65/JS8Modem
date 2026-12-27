#include "js8modem/directed_assembler.hpp"
#include "js8modem/tx_text.hpp"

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
  if (!frames.empty()) {
    const auto observed = start + static_cast<std::int64_t>(frames.size() - 1) * period * 1000 + (period - 1) * 1000;
    auto events = a.expire(observed + 2000);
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

std::uint16_t kermit(const std::string& text) {
  std::uint16_t crc = 0;
  for (unsigned char c : text) {
    crc ^= c;
    for (int i = 0; i < 8; ++i) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
  }
  return crc;
}

std::string data_text(const Frames& frames) {
  std::string result;
  for (auto& [data, flags] : frames)
    result += flags & 4 ? vc::unpack_fast_data_message(data) : vc::unpack_data_message(data);
  return result;
}

int main() {
  try {
    // Packed JS8Core fixtures shared with the BBS adapter replay. They are
    // synthetic, so no recorded station audio or receiver clock is required.
    const Frames query{{"VlQm5+GGOqq0", 1}, {"Yo9-SRB+7s++", 2}};
    for (int mode : {0, 1, 4}) {
      DirectedAssembler a;
      auto events = run(a, query, midnight, mode);
      auto* result = find(events, "RX.DIRECTED");
      require(result && result->at("source") == "N6GRG" && result->at("destination") == "@ALLCALL" &&
              result->at("command_id") == 13 && result->at("text") == "W1ABC?" &&
              result->at("integrity").at("checksum_bits") == 16, "verified ALLCALL QUERY CALL");
    }
    {
      DirectedAssembler a;
      run(a, {query.front()});
      auto events = a.expire(midnight + 120000);
      auto* lost = find(events, "RX.INCOMPLETE");
      require(lost && lost->at("reason") == "timeout" && lost->at("assembly_detail") == "header_only" &&
              !find(events, "RX.DIRECTED"), "missing ALLCALL target stays incomplete");
    }
    {
      DirectedAssembler a;
      int used = 0;
      auto events = run(a, {query.front(), {vc::pack_data_message("W1ABC? AAA", &used), 2}});
      auto* bad = find(events, "RX.INCOMPLETE");
      require(bad && bad->at("assembly_detail") == "bad_crc" && !find(events, "RX.DIRECTED"),
              "wrong QUERY CALL checksum never completes");
    }
    {
      DirectedAssembler a;
      auto events = run(a, {{"VlQm5+GGOqm0", 3}});
      auto* bare = find(events, "RX.INCOMPLETE");
      require(bare && bare->at("assembly_detail") == "bare_query_msgs" &&
              bare->at("command_id") == 12 && !find(events, "RX.DIRECTED"), "header-only mailbox discovery");
    }
    for (auto [packed, body] : std::vector<std::pair<std::string, std::string>>{
            {"wyD8isATb6V+", "-10 (27M)"}, {"gw2lEqY92k0I", "MSG ID 123 +2"}}) {
      DirectedAssembler a;
      auto events = run(a, {{"Vk6DY-zh0Ni0", 1}, {packed, 2}});
      auto* yes = find(events, "RX.INCOMPLETE");
      require(yes && yes->at("text") == body && yes->at("assembly_detail") == "complete_without_crc" &&
              yes->at("command_id") == 27 && !find(events, "RX.DIRECTED"), "complete YES without CRC");
    }
    // Exercise the same normalized inputs and frame builder as the TX worker.
    const std::string mixed = "WD5EED MSG Merry Christmas! 73, Chris KO4YAW";
    const std::string upper = "WD5EED MSG MERRY CHRISTMAS! 73, CHRIS KO4YAW";
    require(normalize_tx_text(mixed) == upper, "uppercase normalization");
    for (const auto& bad : {std::string("HELLO\nWORLD"), std::string("HELLO\tWORLD"),
                            std::string("HELLO \xc3\xa9"), std::string("HELLO\x7f")}) {
      bool rejected = false;
      try { (void)normalize_tx_text(bad); } catch (const std::invalid_argument&) { rejected = true; }
      require(rejected, "unsupported input must be rejected");
    }
    for (int submode : {0, 1, 2}) {
      const int mode = submode == 2 ? 4 : submode;
      auto normalized = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text(mixed), false, false, submode);
      auto uppercase = build_tx_frames("KO4YAW", "DM79", "", upper, false, false, submode);
      require(normalized == uppercase, "mixed and uppercase frames differ");
      if (submode == 0) require(normalized.size() == 4, "production example frame count");
      require(build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("ko4yaw: " + mixed), false, false, submode) == normalized,
              "explicit sender prefix");
      const auto decoded_body = data_text(normalized);
      const auto body = std::string("MERRY CHRISTMAS! 73, CHRIS KO4YAW");
      require(decoded_body == body + " DMD", "decoded mixed case checksum and punctuation");
      require(vc::unpack16bits(decoded_body.substr(decoded_body.size() - 3)) == kermit(body),
              "independent CRC-16/KERMIT over decoded body");
      DirectedAssembler assembler;
      auto received = run(assembler, normalized, midnight, mode);
      auto result = find(received, "RX.DIRECTED");
      require(result && (*result)["text"] == body && (*result)["integrity"]["verified"] == true,
              "decoded and reassembled directed message");
      auto selected = build_tx_frames("KO4YAW", "DM79", normalize_tx_text("wd5eed"),
          normalize_tx_text("msg Merry Christmas! 73, Chris KO4YAW"), false, false, submode);
      require(selected == uppercase, "selected callsign");
      for (const auto& calls : std::vector<std::pair<std::string, std::string>>{
          {"EA8/KO4YAW", "WD5EED"}, {"KO4YAW", "WD5EED/4"}, {"EA8/KO4YAW", "WD5EED/4"}}) {
        auto compound = build_tx_frames(calls.first, "DM79", "", calls.second + " MSG " + body, false, false, submode);
        DirectedAssembler a;
        auto events = run(a, compound, midnight, mode);
        auto directed = find(events, "RX.DIRECTED");
        require(directed && (*directed)["text"] == body && (*directed)["integrity"]["verified"] == true,
                "compound reassembly");
      }
      auto msgto = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("WD5EED MSG TO: test, punctuation!"), false, false, submode);
      auto data = data_text(msgto);
      require(data.size() > 4 && vc::unpack16bits(data.substr(data.size()-3)) == kermit(data.substr(0, data.size()-4)), "MSG TO checksum");
      auto aprs = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("@APRSIS MSG TO: test, punctuation!"), false, false, submode);
      require(data_text(aprs) == "TEST, PUNCTUATION!", "APRSIS checksum exception");
      auto aprs_msg = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("@APRSIS MSG hello!"), false, false, submode);
      require(data_text(aprs_msg) == "HELLO!", "APRSIS MSG checksum exception");
      auto query = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("WD5EED QUERY MSGS hello!"), false, false, submode);
      auto query_data = data_text(query);
      require(query_data.size() > 4 && vc::unpack16bits(query_data.substr(query_data.size()-3)) == kermit(query_data.substr(0, query_data.size()-4)), "QUERY MSGS checksum");
      auto bare = build_tx_frames("KO4YAW", "DM79", "", "WD5EED QUERY MSGS?", false, false, submode);
      require(data_text(bare).empty(), "bare query has no checksum data");
      auto snr = build_tx_frames("KO4YAW", "DM79", "", "WD5EED SNR?", false, false, submode);
      require(data_text(snr).empty(), "checksumless SNR request");
      auto identify = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("Hello, world!"), true, false, submode);
      require(data_text(identify) == "KO4YAW: HELLO, WORLD!", "force identify");
      auto forced = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("Hello, world!"), true, true, submode);
      require(data_text(forced) == "HELLO, WORLD!", "force data precedence");
      auto forced_selected = build_tx_frames("KO4YAW", "DM79", "WD5EED", "HELLO, WORLD!", false, true, submode);
      require(data_text(forced_selected) == "HELLO, WORLD!", "force data ignores selected call");
      auto spaced = build_tx_frames("KO4YAW", "DM79", "", normalize_tx_text("WD5EED MSG   Hi  there!"), false, false, submode);
      require(data_text(spaced).starts_with("HI  THERE! "), "buffered whitespace");
    }
    {
      bool rejected = false;
      try { (void)build_tx_frames("KO4YAW", "DM79", "", "KO4YAW: TEST", false, true, 0); }
      catch (const std::runtime_error&) { rejected = true; }
      require(rejected, "force data must not silently strip own callsign");
    }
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
      require(events.empty(), "heartbeat response waits for settling");
      events = a.expire(midnight + 16000);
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
    for (int mode : {0, 1, 4}) {
      const int period = mode == 0 ? 15 : mode == 1 ? 10 : 30;
      auto message = vc::build_message_frames("KO4YAW", "DM79", "",
          "KF5HCR MSG THIS IS A LONGER MESSAGE FOR TESTING", false, false,
          mode == 4 ? 2 : mode);
      DirectedAssembler a;
      const auto last_slot = midnight + (message.size() - 1) * period * 1000LL;
      const auto observed = last_slot + (period - 1) * 1000LL;
      for (std::size_t i = 0; i < message.size(); ++i) {
        auto slot = midnight + i * period * 1000LL;
        auto events = feed(a, decoded(message[i], slot, mode), slot + (period - 1) * 1000LL);
        require(!find(events, "RX.DIRECTED"), "final result waits for settling");
      }
      require(a.expire(observed + 1999).empty(), "settling deadline not reached");
      auto final = decoded(message.back(), last_slot, mode);
      int n = 0;
      auto other = final;
      other.data = vc::pack_data_message("OTHER DATA", &n);
      auto events = feed(a, other, observed + 1999);
      require(reason(events, "ambiguous_slot") && !find(events, "RX.DIRECTED"), "final conflict invalidates pending");
      require(!find(a.expire(observed + 2000), "RX.DIRECTED"), "conflicted candidate never completes");
      auto repeated = feed(a, final, observed + 2100);
      require(reason(repeated, "ambiguous_slot"), "ambiguous slot stays poisoned");
    }
    {
      auto ack = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR ACK", false, false, 0);
      require(ack.size() == 1, "single-frame ACK fixture");
      DirectedAssembler a;
      auto d = decoded(ack.front(), midnight);
      require(!reason(feed(a, d, midnight + 14000), "integrity_not_available"), "single frame settles");
      auto other = d;
      int n = 0;
      other.data = vc::pack_data_message("OTHER DATA", &n);
      require(reason(feed(a, other, midnight + 15000), "ambiguous_slot"), "single frame conflict");
      require(!reason(a.expire(midnight + 16000), "integrity_not_available"), "conflicted ACK not complete");
    }
    {
      DirectedAssembler a;
      feed(a, first, midnight + 14000);
      // A new transmission at the same frequency supersedes the old one.
      const auto new_start = midnight + 15000;
      feed(a, decoded(frames[0], new_start), midnight + 29000);
      auto conflict = first;
      conflict.data = frames[1].first;
      require(reason(feed(a, conflict, midnight + 29100), "ambiguous_slot"), "late old-slot conflict");
      std::vector<ReceiveEvent> events;
      for (std::size_t i = 1; i < frames.size(); ++i) {
        auto slot = new_start + i * 15000LL;
        events = feed(a, decoded(frames[i], slot), slot + 14000);
      }
      auto done = new_start + (frames.size() - 1) * 15000LL + 16000;
      require(find(a.expire(done), "RX.DIRECTED"), "old conflict preserves newer candidate");
    }
    {
      DirectedAssembler a;
      auto events = run(a, frames);
      require(find(events, "RX.DIRECTED"), "unambiguous candidate completes after settling");
    }
    {
      DirectedAssembler a;
      for (std::size_t i = 0; i < frames.size(); ++i) {
        auto slot = midnight + i * 15000LL;
        feed(a, decoded(frames[i], slot), slot + 14000);
      }
      auto last_observed = midnight + (frames.size() - 1) * 15000LL + 14000;
      auto conflict = first;
      conflict.data = frames[1].first;
      auto events = feed(a, conflict, last_observed + 100);
      require(reason(events, "ambiguous_slot"), "late earlier-slot conflict invalidates pending");
      require(!find(a.expire(last_observed + 2000), "RX.DIRECTED"), "earlier conflict prevents completion");
    }
    {
      DirectedAssembler a;
      auto ack = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR ACK", false, false, 0);
      auto d = decoded(ack.front(), midnight);
      feed(a, d, midnight + 14000);
      require(feed(a, d, midnight + 14500).empty(), "single-frame duplicate does not repeat completion");
      require(a.expire(midnight + 15999).empty(), "single-frame remains pending until boundary");
      require(reason(a.expire(midnight + 16000), "integrity_not_available"), "single-frame settles at boundary");
      require(a.expire(midnight + 17000).empty(), "completion emitted once");
    }
    {
      Config config;
      config.assembly_max_buffers = 1;
      DirectedAssembler a(config);
      auto ack = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR ACK", false, false, 0);
      feed(a, decoded(ack.front(), midnight, 0, 1300), midnight + 14000);
      auto events = feed(a, decoded(ack.front(), midnight, 0, 1400), midnight + 14100);
      require(reason(events, "buffer_limit"), "pending candidate limit is bounded");
      require(reason(a.expire(midnight + 16100), "integrity_not_available"), "remaining pending candidate completes");
    }
    {
      DirectedAssembler a;
      feed(a, decoded(frames[0], midnight, 0, 1300), midnight + 14000);
      feed(a, decoded(frames[0], midnight, 0, 1310), midnight + 14000);
      auto events = feed(a, decoded(frames[1], midnight + 15000, 0, 1305), midnight + 29000);
      require(reason(events, "ambiguous_frequency") && !find(events, "RX.DIRECTED"),
              "overlapping tolerance windows reject ambiguous association");
    }
    {
      DirectedAssembler a;
      feed(a, decoded(frames[0], midnight, 0, 1300), midnight + 14000);
      require(feed(a, decoded(frames[0], midnight, 0, 1305), midnight + 14100).empty(),
              "nearby identical decode is deduplicated");
      auto conflict = decoded(frames[1], midnight, 0, 1310);
      require(reason(feed(a, conflict, midnight + 14200), "ambiguous_slot"),
              "conflict overlapping retained duplicate invalidates candidate");
      auto events = feed(a, decoded(frames[1], midnight + 15000), midnight + 29000);
      require(!find(events, "RX.DIRECTED"), "overlapping duplicate conflict prevents completion");
    }
    {
      DirectedAssembler a;
      auto ack = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR ACK", false, false, 0);
      auto d = decoded(ack.front(), midnight);
      feed(a, d, midnight + 14000);
      require(reason(a.expire(midnight + 16000), "integrity_not_available"), "deadline publishes candidate");
      auto other = d;
      int n = 0;
      other.data = vc::pack_data_message("OTHER DATA", &n);
      require(reason(feed(a, other, midnight + 16001), "ambiguous_slot"), "later conflict still diagnosed");
    }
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
      events = a.expire(midnight + 31000);
      require(reason(events, "missing_checksum"), "missing checksum");
    }
    {
      DirectedAssembler a;
      feed(a, first, midnight + 14000);
      int n = 0;
      auto bad = vc::pack_data_message("HELLO BAD AAA", &n);
      auto events = feed(a, decoded({bad, 2}, midnight + 15000), midnight + 29000);
      events = a.expire(midnight + 31000);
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
