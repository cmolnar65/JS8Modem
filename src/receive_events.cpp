#include "js8modem/receive_events.hpp"

#include <chrono>
#include <algorithm>
#include <stdexcept>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace js8modem {
namespace vc = js8core::protocol::varicode;
using json = nlohmann::json;

bool valid_station_callsign(const std::string& call) {
  if (call.empty() || call.size() > 10 || call.front() == '/' || call.back() == '/' ||
      call.find("//") != std::string::npos) return false;
  bool letter = false, digit = false;
  for (char ch : call) {
    if (ch >= 'A' && ch <= 'Z') letter = true;
    else if (ch >= '0' && ch <= '9') digit = true;
    else if (ch != '/') return false;
  }
  return letter && digit && vc::is_valid_callsign(call, nullptr);
}

bool valid_group_destination(const std::string& call) {
  if (call.size() < 2 || call.front() != '@') return false;
  // Preserve JS8Core's built-in group names, including region slash forms.
  if (vc::is_group_allowed(call)) return true;
  if (call[1] == '/' || call.back() == '/' || call.find("//") != std::string::npos) return false;
  for (std::size_t i = 1; i < call.size(); ++i) {
    const char ch = call[i];
    if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '/'))
      return false;
  }
  return vc::is_valid_callsign(call, nullptr);
}

std::string utc_now() {
  const auto now = std::chrono::system_clock::now();
  const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
  const auto seconds = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
  gmtime_r(&seconds, &utc);
  std::ostringstream out;
  out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3)
      << std::setfill('0') << millis << 'Z';
  return out.str();
}

std::vector<ReceiveEvent> receive_events(const js8core::events::Decoded& f,
                                         const std::string& observed_at) {
  std::string kind = "unknown", content, source, destination, command, grid, callsign;
  json command_id = nullptr, subtype = nullptr, extra = nullptr, bits3 = nullptr;
  json parts = json::array();
  json reported_snr_db = nullptr;
  auto save_snr = [&](const std::string& value) {
    if (value.size() != 3 || (value[0] != '-' && value[0] != '+') ||
        value[1] < '0' || value[1] > '9' || value[2] < '0' || value[2] > '9') return;
    const int number = (value[1] - '0') * 10 + value[2] - '0';
    const int report = value[0] == '-' ? -number : number;
    if (report < -30 || report > 32) return;
    reported_snr_db = report;
    content = value;
  };
  std::uint8_t type = 0, bits = 0;
  std::uint16_t number = 0;
  bool alt = false;
  try {
    // Use the same unpacking order as JS8Core and JS8Net.
    if (f.type & 4) {
      kind = "fast_data";
      content = vc::unpack_fast_data_message(f.data);
    } else if (auto data = vc::unpack_data_message(f.data); !data.empty()) {
      kind = "data";
      content = std::move(data);
    } else if (auto hb = vc::unpack_heartbeat_message(f.data, &type, &alt, &bits); hb.size() >= 2) {
      kind = "heartbeat";
      source = hb[0];
      if (hb.size() > 2) grid = hb.back();
      parts = hb;
      subtype = alt ? "alternate" : "normal";
      bits3 = bits;
    } else if (auto cmp = vc::unpack_compound_message(f.data, &type, &number, &bits); !cmp.empty()) {
      kind = type == 2 ? "compound_directed" : "compound";
      parts = cmp;
      subtype = type;
      extra = number;
      bits3 = bits;
      callsign = cmp[0];
      // The upstream compound unpacker includes an empty placeholder.
      std::vector<std::string> fields;
      for (const auto& part : cmp) if (!part.empty()) fields.push_back(part);
      if (kind == "compound_directed") {
        destination = callsign;
        if (fields.size() >= 2) command = fields[1];
        // JS8Core encodes compound commands above the base grid range.
        constexpr unsigned user_grid_start = 180 * 180 + 10;
        if (number >= user_grid_start && number < 32767) {
          std::uint8_t argument = 0;
          command_id = vc::unpack_cmd(static_cast<std::uint8_t>(number - user_grid_start), &argument);
          if (argument && (vc::lstrip(command) == "SNR" || vc::lstrip(command) == "HEARTBEAT SNR") && fields.size() >= 3)
            save_snr(fields[2]);
        }
      } else {
        if (fields.size() >= 2) grid = vc::rstrip(fields[1]);
        if (!grid.empty() && grid.front() == ' ') grid.erase(0, 1);
        // A compound frame can be part of a larger message.
      }
    } else if (auto dir = vc::unpack_directed_message(f.data, &type); dir.size() >= 3) {
      kind = "directed";
      source = dir[0];
      destination = dir[1];
      auto valid_address = [](const std::string& call) {
        return call == "<....>" || valid_station_callsign(call) || valid_group_destination(call);
      };
      if (!valid_address(source) || !valid_address(destination))
        throw std::invalid_argument("Invalid directed callsign");
      command = dir[2];
      parts = dir;
      if (dir.size() >= 4 && (vc::lstrip(command) == "SNR" || vc::lstrip(command) == "HEARTBEAT SNR"))
        save_snr(dir[3]);
      subtype = type;
      std::uint8_t remainder = 0;
      command_id = static_cast<unsigned>(vc::unpack72bits(f.data, &remainder) & 31u);
    }
  } catch (const std::exception&) {
    // Malformed packed values must not stop the API worker.
    kind = "unknown";
    content.clear(); source.clear(); destination.clear(); command.clear(); grid.clear(); callsign.clear();
    command_id = nullptr; subtype = nullptr; extra = nullptr; bits3 = nullptr;
    parts = json::array();
    reported_snr_db = nullptr;
  }
  json metadata = {
    {"observed_at", observed_at}, {"core_utc", f.utc}, {"snr_db", f.snr},
    {"offset_hz", std::isfinite(f.frequency) ? json(f.frequency) : json(nullptr)},
    {"dt_seconds", std::isfinite(f.xdt) ? json(f.xdt) : json(nullptr)},
    {"mode", f.mode},
    {"mode_name", f.mode == 0 ? "A" : f.mode == 1 ? "B" : f.mode == 4 ? "E" : "unknown"}
  };
  json frame = metadata;
  frame.update({
    {"packed", f.data}, {"type_bits", f.type}, {"classification", kind},
    {"first", (f.type & 1) != 0}, {"last", (f.type & 2) != 0},
    {"fast_data", (f.type & 4) != 0}, {"source", source}, {"destination", destination},
    {"command", command}, {"command_id", command_id}, {"grid", grid}, {"callsign", callsign},
    {"content", content}, {"reported_snr_db", reported_snr_db}, {"parts", parts}, {"subtype", subtype},
    {"extra", extra}, {"bits3", bits3}, {"message_integrity", "not_checked"},
    {"quality", std::isfinite(f.quality) ? json(f.quality) : json(nullptr)}
  });
  std::vector<ReceiveEvent> events;
  events.emplace_back("RX.FRAME", std::move(frame));
  events.emplace_back("RX.ACTIVITY", metadata);
  if (valid_station_callsign(source)) {
    metadata["callsign"] = source;
    metadata["classification"] = kind;
    events.emplace_back("RX.SPOT", std::move(metadata));
  }
  return events;
}
std::vector<ReceiveEvent> receive_events(const js8core::events::Js880Decoded& f,
                                         const std::string& observed_at) {
  constexpr char digits[] = "0123456789abcdef";
  std::string hex;
  hex.reserve(f.payload.size() * 2);
  for (auto byte : f.payload) {
    hex += digits[byte >> 4];
    hex += digits[byte & 15];
  }
  json metadata = {
    {"observed_at", observed_at},
    {"offset_hz", std::isfinite(f.frequency_hz) ? json(f.frequency_hz) : json(nullptr)},
    {"snr_db", std::isfinite(f.snr_db) ? json(f.snr_db) : json(nullptr)},
    {"mode", f.is_160 ? "JS8-160" : "JS8-80"}
  };
  json frame = metadata;
  frame.update({{"classification", "js8_80_payload"}, {"payload_hex", hex},
                {"is_final", f.is_final}, {"first", nullptr}, {"last", nullptr},
                {"message_integrity", "not_checked"}});
  return {{"RX.FRAME", std::move(frame)}, {"RX.ACTIVITY", std::move(metadata)}};
}

}  // namespace js8modem
