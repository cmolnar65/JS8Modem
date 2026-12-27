#include "js8modem/directed_assembler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace js8modem {
namespace {
using json = nlohmann::json;
namespace vc = js8core::protocol::varicode;
// Decoder passes can publish conflicting results separately. This is a bounded
// grace period, not a guarantee that no later decode will contradict a result.
constexpr std::int64_t settle_ms = 2000;

int period_seconds(int mode) {
  switch (mode) {
    case 0: return 15;
    case 1: return 10;
    case 4: return 30;
    default: return 0;
  }
}

// JS8Core's utc is HHMMSS at decode scheduling. Associate it with the
// nearest UTC day and the containing mode slot, including midnight rollover.
std::optional<std::int64_t> slot_time(int utc, int period, std::int64_t observed, std::int64_t retention_ms) {
  const int h = utc / 10000, m = (utc / 100) % 100, s = utc % 100;
  if (!period || utc < 0 || h > 23 || m > 59 || s > 59) return {};
  constexpr std::int64_t day = 86400000;
  auto midnight = observed - ((observed % day + day) % day);
  auto time = midnight + (h * 3600 + m * 60 + s) * 1000LL;
  if (time - observed > day / 2) time -= day;
  if (observed - time > day / 2) time += day;
  if (std::llabs(time - observed) > retention_ms) return {};
  return time - ((time % (period * 1000LL) + period * 1000LL) % (period * 1000LL));
}

bool station(const std::string& call) {
  return valid_station_callsign(call);
}
bool destination_ok(const std::string& call) {
  return station(call) || valid_group_destination(call);
}
bool placeholder(const std::string& call) { return call == "<....>"; }

struct Buffer {
  int mode = 0, period = 0;
  double frequency = 0;
  std::int64_t first_slot = 0, last_slot = 0, last_observed = 0;
  std::string source, destination, command, text;
  json command_id = nullptr, reported_snr_db = nullptr;
  std::string command_argument;
  std::vector<std::string> identities;
  std::vector<json> frames;
  std::vector<std::pair<std::int64_t, double>> slots;
  bool header = false, first = false;
};
struct Seen {
  int mode;
  double frequency;
  std::int64_t slot, observed;
  std::string packed;
  int bits;
  bool ambiguous = false;
};

struct Pending {
  Buffer buffer;
  std::int64_t ready_at;
};

bool contains_slot(const Buffer& b, int mode, std::int64_t slot, double frequency,
                   double tolerance) {
  if (b.mode != mode) return false;
  return std::any_of(b.slots.begin(), b.slots.end(), [&](const auto& item) {
    return item.first == slot && std::abs(item.second - frequency) <= tolerance;
  });
}

json describe(const Buffer& b) {
  return {{"source", b.source}, {"destination", b.destination}, {"command", b.command},
          {"command_id", b.command_id}, {"reported_snr_db", b.reported_snr_db},
          {"text", b.command_argument.empty() ? b.text : b.command_argument + (b.text.empty() ? "" : " " + b.text)}, {"mode", b.mode},
          {"offset_hz", b.frequency}, {"first_slot_utc", utc_timestamp(b.first_slot)},
          {"last_slot_utc", utc_timestamp(b.last_slot)}, {"frame_count", b.frames.size()},
          {"frames", b.frames}};
}
ReceiveEvent incomplete(const Buffer& b, const std::string& reason, bool complete = false) {
  auto data = describe(b);
  data.update({{"reason", reason}, {"structurally_complete", complete},
               {"integrity", {{"status", "unverified"}, {"verified", false}}}});
  // Keep the v1 reason and integrity contract. A complete YES has no
  // message checksum, while a lost QUERY CALL continuation is unusable.
  if (b.destination == "@ALLCALL" || b.command_id == 27) {
    if (!complete) data["assembly_detail"] = b.text.empty() ? "header_only" : "partial_body";
    else if (reason == "integrity_not_available") data["assembly_detail"] = "complete_without_crc";
    else if (reason == "checksum_mismatch") data["assembly_detail"] = "bad_crc";
    else if (reason == "missing_checksum") data["assembly_detail"] = "missing_crc";
  }
  return {"RX.INCOMPLETE", std::move(data)};
}
ReceiveEvent progress(const Buffer& b) {
  return {"RX.BUFFER", {{"source", b.source}, {"destination", b.destination},
    {"command", b.command}, {"mode", b.mode}, {"offset_hz", b.frequency},
    {"first_slot_utc", utc_timestamp(b.first_slot)}, {"last_slot_utc", utc_timestamp(b.last_slot)},
    {"frame_count", b.frames.size()}, {"has_header", b.header}}};
}

void resolve_identities(Buffer& b) {
  while (!b.identities.empty() && placeholder(b.source)) {
    b.source = b.identities.front(); b.identities.erase(b.identities.begin());
  }
  while (!b.identities.empty() && placeholder(b.destination)) {
    b.destination = b.identities.front(); b.identities.erase(b.identities.begin());
  }
}

ReceiveEvent finish(Buffer& b) {
  if (!b.first || !station(b.source) || !destination_ok(b.destination) || !b.identities.empty())
    return incomplete(b, "unresolved_callsign");
  // Preserve the legacy reason while identifying the observed bare form.
  // A final directed header with no data frames is distinct from received
  // payload with a missing or invalid checksum, but is not integrity-verified.
  const auto command = vc::lstrip(vc::rstrip(b.command));
  const bool header_final = !b.frames.empty() &&
      (b.frames.back().value("classification", std::string{}) == "directed" ||
       b.frames.back().value("classification", std::string{}) == "compound_directed") &&
      b.frames.back().value("last", false);
  const bool no_data = std::none_of(b.frames.begin(), b.frames.end(), [](const json& frame) {
    const auto kind = frame.value("classification", std::string{});
    return kind == "data" || kind == "fast_data";
  });
  if (b.command_id == 12 && (command == "QUERY MSGS" || command == "QUERY MSGS?") &&
      header_final && no_data && b.text.empty() && b.command_argument.empty()) {
    auto result = incomplete(b, "missing_checksum", true);
    result.second["command_form"] = "bare_query_msgs";
    if (b.destination == "@ALLCALL") result.second["assembly_detail"] = "bare_query_msgs";
    return result;
  }
  const int checksum_bits = vc::is_command_checksummed(b.command);
  if (checksum_bits != 16 && checksum_bits != 32) {
    auto result = incomplete(b, "integrity_not_available", true);
    if (checksum_bits == 0) result.second["command_form"] = "checksumless_command";
    return result;
  }
  auto text = vc::lstrip(vc::rstrip(b.text));
  const std::size_t width = checksum_bits == 16 ? 3 : 6;
  if (text.size() <= width || text[text.size() - width - 1] != ' ')
    return incomplete(b, "missing_checksum", true);
  const auto checksum = text.substr(text.size() - width);
  const auto body = text.substr(0, text.size() - width - 1);
  const bool valid = checksum_bits == 16 ? vc::checksum16_valid(checksum, body)
                                         : vc::checksum32_valid(checksum, body);
  if (!valid) return incomplete(b, "checksum_mismatch", true);
  auto result = describe(b);
  result["text"] = body;
  result["integrity"] = {{"status", "verified"}, {"verified", true},
                          {"checksum_bits", checksum_bits}, {"checksum", checksum}};
  result["structurally_complete"] = true;
  return {"RX.DIRECTED", std::move(result)};
}
}  // namespace

std::int64_t utc_milliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string utc_timestamp(std::int64_t milliseconds) {
  auto seconds = milliseconds / 1000;
  auto fraction = milliseconds % 1000;
  if (fraction < 0) { fraction += 1000; --seconds; }
  const auto t = static_cast<std::time_t>(seconds);
  std::tm utc{};
  gmtime_r(&t, &utc);
  std::ostringstream out;
  out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3)
      << std::setfill('0') << fraction << 'Z';
  return out.str();
}

struct DirectedAssembler::Impl {
  explicit Impl(const Config& c)
      : frequency_tolerance(c.assembly_frequency_tolerance_hz),
        timeout_grace_ms(c.assembly_timeout_grace_ms),
        max_buffers(c.assembly_max_buffers), max_frames(c.assembly_max_frames),
        max_text(c.assembly_max_text_bytes), max_seen(c.assembly_seen_frames),
        retention_ms(c.assembly_retention_ms) {}
  const double frequency_tolerance;
  const int timeout_grace_ms;
  const std::size_t max_buffers, max_frames, max_text, max_seen;
  const std::int64_t retention_ms;
  std::vector<Buffer> buffers;
  std::vector<Pending> pending;
  std::vector<Seen> seen;
};

DirectedAssembler::DirectedAssembler(const Config& config) : impl_(std::make_unique<Impl>(config)) {}
DirectedAssembler::~DirectedAssembler() = default;

std::vector<ReceiveEvent> DirectedAssembler::expire(std::int64_t now) {
  std::vector<ReceiveEvent> out;
  auto& s = *impl_;
  for (auto it = s.pending.begin(); it != s.pending.end();) {
    if (now >= it->ready_at) {
      out.push_back(finish(it->buffer));
      it = s.pending.erase(it);
    } else ++it;
  }
  for (auto it = s.buffers.begin(); it != s.buffers.end();) {
    // Allow the next complete slot to be decoded before declaring a gap.
    if (now - it->last_observed > (it->period * 2000LL + s.timeout_grace_ms)) {
      if (it->header) out.push_back(incomplete(*it, "timeout"));
      it = s.buffers.erase(it);
    } else ++it;
  }
  std::erase_if(s.seen, [&](const Seen& x) { return now - x.observed > s.retention_ms; });
  return out;
}

std::vector<ReceiveEvent> DirectedAssembler::accept(const js8core::events::Decoded& d,
                                                   const json& f, std::int64_t observed) {
  auto out = expire(observed);
  auto& state = *impl_;
  const auto kind = f.value("classification", std::string{});
  if (kind != "directed" && kind != "compound" && kind != "compound_directed" &&
      kind != "data" && kind != "fast_data") return out;
  const int period = period_seconds(d.mode);
  const auto slot = slot_time(d.utc, period, observed, state.retention_ms);
  const bool first = (d.type & 1) != 0, last = (d.type & 2) != 0;
  auto isolated = [&] {
    Buffer b;
    b.mode = d.mode; b.period = period; b.frequency = d.frequency;
    b.first_slot = b.last_slot = slot.value_or(observed); b.last_observed = observed;
    b.frames.push_back(f);
    return b;
  };
  if (!slot || !std::isfinite(d.frequency)) {
    if (kind == "directed" || kind == "compound_directed")
      out.push_back(incomplete(isolated(), "invalid_timing"));
    return out;
  }

  // Repeated decoder passes may report the same frame. Different payloads
  // in the same slot and frequency window are ambiguous.
  bool duplicate = false, conflict = false, exact_frequency_seen = false;
  std::vector<double> overlapping_frequencies;
  for (const auto& x : state.seen) {
    if (x.mode != d.mode || x.slot != *slot || std::abs(x.frequency - d.frequency) > state.frequency_tolerance) continue;
    overlapping_frequencies.push_back(x.frequency);
    if (x.frequency == d.frequency) exact_frequency_seen = true;
    if (x.ambiguous || x.packed != d.data || x.bits != d.type) conflict = true;
    else duplicate = true;
  }
  if (conflict) {
    auto affected = [&](const Buffer& b) {
      if (contains_slot(b, d.mode, *slot, d.frequency, state.frequency_tolerance)) return true;
      return std::any_of(overlapping_frequencies.begin(), overlapping_frequencies.end(), [&](double hz) {
        return contains_slot(b, d.mode, *slot, hz, state.frequency_tolerance);
      });
    };
    for (auto& x : state.seen)
      if (x.mode == d.mode && x.slot == *slot && std::abs(x.frequency - d.frequency) <= state.frequency_tolerance)
        x.ambiguous = true;
    if (state.seen.size() >= state.max_seen) state.seen.erase(state.seen.begin());
    state.seen.push_back({d.mode, d.frequency, *slot, observed, d.data, d.type, true});
    for (auto it = state.buffers.begin(); it != state.buffers.end();) {
      if (affected(*it)) {
        if (it->header) out.push_back(incomplete(*it, "ambiguous_slot"));
        it = state.buffers.erase(it);
      } else ++it;
    }
    for (auto it = state.pending.begin(); it != state.pending.end();) {
      if (affected(it->buffer)) {
        out.push_back(incomplete(it->buffer, "ambiguous_slot"));
        it = state.pending.erase(it);
      } else ++it;
    }
    auto b = isolated();
    out.push_back(incomplete(b, "ambiguous_slot"));
    return out;
  }
  if (duplicate) {
    // Retain distinct offsets as evidence: a later conflict may overlap a
    // repeated decode even when it lies outside the first offset's window.
    if (!exact_frequency_seen) {
      if (state.seen.size() >= state.max_seen) state.seen.erase(state.seen.begin());
      state.seen.push_back({d.mode, d.frequency, *slot, observed, d.data, d.type});
    }
    return out;
  }
  if (state.seen.size() >= state.max_seen) state.seen.erase(state.seen.begin());
  state.seen.push_back({d.mode, d.frequency, *slot, observed, d.data, d.type});

  std::vector<std::size_t> matches;
  for (std::size_t i = 0; i < state.buffers.size(); ++i)
    if (state.buffers[i].mode == d.mode &&
        std::abs(state.buffers[i].frequency - d.frequency) <= state.frequency_tolerance) matches.push_back(i);
  if (matches.size() > 1) {
    for (auto it = state.buffers.begin(); it != state.buffers.end();) {
      if (it->mode == d.mode && std::abs(it->frequency - d.frequency) <= state.frequency_tolerance) {
        if (it->header) out.push_back(incomplete(*it, "ambiguous_frequency"));
        it = state.buffers.erase(it);
      } else ++it;
    }
    out.push_back(incomplete(isolated(), "ambiguous_frequency"));
    return out;
  }
  std::size_t index = matches.empty() ? state.buffers.size() : matches[0];
  if (index < state.buffers.size()) {
    auto& b = state.buffers[index];
    const auto delta = *slot - b.last_slot;
    if (delta <= 0 || delta != period * 1000LL || first) {
      if (b.header) out.push_back(incomplete(b, delta <= 0 ? "out_of_order" :
                                                first ? "superseded" : "missing_slot"));
      state.buffers.erase(state.buffers.begin() + index);
      index = state.buffers.size();
      if (delta <= 0) return out;
    }
  }
  if (index == state.buffers.size()) {
    if (!first) {
      if (kind == "directed" || kind == "compound_directed") {
        auto b = isolated();
        out.push_back(incomplete(b, "missing_first"));
      }
      return out;
    }
    if (kind == "data" || kind == "fast_data") return out;
    if (state.buffers.size() >= state.max_buffers) {
      if (state.buffers.front().header) out.push_back(incomplete(state.buffers.front(), "buffer_limit"));
      state.buffers.erase(state.buffers.begin());
    }
    state.buffers.push_back(isolated());
    index = state.buffers.size() - 1;
    state.buffers[index].frames.clear();
    state.buffers[index].first = true;
  }
  auto& b = state.buffers[index];
  b.last_slot = *slot; b.last_observed = observed;
  b.frames.push_back(f);
  b.slots.emplace_back(*slot, d.frequency);
  if (kind == "compound") {
    const auto call = f.value("callsign", std::string{});
    if ((!station(call) && !valid_group_destination(call)) || b.identities.size() >= 2) {
      if (b.header) out.push_back(incomplete(b, "invalid_compound"));
      state.buffers.erase(state.buffers.begin() + index); return out;
    }
    if (b.header) {
      b.identities.push_back(call);
      resolve_identities(b);
    } else b.identities.push_back(call);
  } else if (kind == "directed" || kind == "compound_directed") {
    if (b.header) {
      out.push_back(incomplete(b, "conflicting_header"));
      state.buffers.erase(state.buffers.begin() + index); return out;
    }
    b.header = true;
    b.command = f.value("command", std::string{});
    b.command_id = f.at("command_id");
    if (f.contains("reported_snr_db") && f["reported_snr_db"].is_number_integer()) {
      b.reported_snr_db = f["reported_snr_db"];
      b.command_argument = f.value("content", std::string{});
    }
    b.destination = f.value("destination", std::string{});
    if (kind == "compound_directed") b.source = "<....>";
    else b.source = f.value("source", std::string{});
    if (!placeholder(b.source) && !b.identities.empty()) {
      if (b.identities.front() != b.source) {
        out.push_back(incomplete(b, "conflicting_source"));
        state.buffers.erase(state.buffers.begin() + index); return out;
      }
      b.identities.erase(b.identities.begin());
    }
    resolve_identities(b);
    if (b.command.empty() || !b.command_id.is_number_integer() ||
        (!vc::is_command_allowed(b.command) && b.command != ">")) {
      out.push_back(incomplete(b, "unknown_command"));
      state.buffers.erase(state.buffers.begin() + index); return out;
    }
  } else {
    if (!b.header || !b.identities.empty() || placeholder(b.source) || placeholder(b.destination)) {
      if (b.header) out.push_back(incomplete(b, "unresolved_callsign"));
      state.buffers.erase(state.buffers.begin() + index); return out;
    }
    const auto content = f.value("content", std::string{});
    if (content.empty()) {
      out.push_back(incomplete(b, "invalid_data"));
      state.buffers.erase(state.buffers.begin() + index); return out;
    }
    b.text += content;
  }
  if (b.frames.size() > state.max_frames || b.text.size() > state.max_text) {
    if (b.header) out.push_back(incomplete(b, "buffer_limit"));
    state.buffers.erase(state.buffers.begin() + index); return out;
  }
  if (last) {
    if (b.header) {
      if (state.pending.size() >= state.max_buffers) {
        out.push_back(incomplete(state.pending.front().buffer, "buffer_limit"));
        state.pending.erase(state.pending.begin());
      }
      state.pending.push_back({std::move(b), observed + settle_ms});
    }
    state.buffers.erase(state.buffers.begin() + index);
  } else out.push_back(progress(b));
  return out;
}
}  // namespace js8modem
