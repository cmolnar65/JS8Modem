#include "js8modem/api_server.hpp"
#include "rig_health.hpp"
#include "js8modem/tx_text.hpp"
#include "js8modem/receive_events.hpp"
#include "js8modem/directed_assembler.hpp"
#include <js8core/protocol/submode.hpp>
#include <js8core/protocol/varicode.hpp>

#include <arpa/inet.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/random.h>
#include <poll.h>
#include <unistd.h>
#include <atomic>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <condition_variable>
#include <cmath>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>
#include <variant>
#include <array>

namespace js8modem {
namespace {
using json = nlohmann::json;
const std::string& process_instance_id() {
  static const std::string id = [] {
    std::array<unsigned char, 16> bytes{};
    std::size_t done = 0;
    while (done < bytes.size()) {
      const auto n = ::getrandom(bytes.data() + done, bytes.size() - done, 0);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) throw std::runtime_error("Cannot create modem instance identifier");
      done += static_cast<std::size_t>(n);
    }
    constexpr char hex[] = "0123456789abcdef";
    std::string value;
    value.reserve(bytes.size() * 2);
    for (auto b : bytes) { value.push_back(hex[b >> 4]); value.push_back(hex[b & 15]); }
    return value;
  }();
  return id;
}
const std::set<std::string> topics = {"RX.FRAME", "RX.ACTIVITY", "RX.SPOT", "RX.DIRECTED", "RX.INCOMPLETE", "RX.BUFFER",
  "TX.QUEUED", "TX.START", "TX.FRAME", "TX.END", "TX.CANCEL", "TX.ERROR"};

int mode_bit(const std::string& mode) {
  if (mode == "A") return 1;
  if (mode == "B") return 2;
  if (mode == "E") return 4;
  return 0;
}

std::vector<std::string> mode_names(int mask) {
  std::vector<std::string> names;
  if (mask & 1) names.emplace_back("A");
  if (mask & 2) names.emplace_back("B");
  if (mask & 4) names.emplace_back("E");
  return names;
}

int core_mode_mask(int mask) { return (mask & 1) | ((mask & 2) << 0) | ((mask & 4) >> 2 << 2); }

const char* rig_mode_name(js8core::Mode mode) {
  switch (mode) {
    case js8core::Mode::CW: return "CW"; case js8core::Mode::CW_R: return "CW_R";
    case js8core::Mode::USB: return "USB"; case js8core::Mode::LSB: return "LSB";
    case js8core::Mode::FSK: return "FSK"; case js8core::Mode::FSK_R: return "FSK_R";
    case js8core::Mode::DIG_U: return "DIG_U"; case js8core::Mode::DIG_L: return "DIG_L";
    case js8core::Mode::AM: return "AM"; case js8core::Mode::FM: return "FM";
    case js8core::Mode::DIG_FM: return "DIG_FM"; default: return "unknown";
  }
}

void close_fd(int& fd) {
  if (fd >= 0) { ::close(fd); fd = -1; }
}

bool token_matches(const std::string& supplied, const std::string& expected) {
  if (supplied.size() != expected.size()) return false;
  unsigned char difference = 0;
  for (std::size_t i = 0; i < supplied.size(); ++i)
    difference |= static_cast<unsigned char>(supplied[i] ^ expected[i]);
  return difference == 0;
}

json envelope(const std::string& type, const json& id, const json& payload) {
  return {{"version", 1}, {"type", type}, {"id", id}, {"payload", payload}};
}

struct Client {
  int fd = -1;
  bool authenticated = false;
  std::string input, output;
  std::set<std::string> subscriptions;
};
}  // namespace

struct ApiServer::Impl {
  Config config;
  Logger& logger;
  int listener = -1, wake = -1, port = 0;
  std::thread worker;
  std::thread tx_worker;
  std::atomic<bool> active{false}, engine_running{false};
  std::atomic<int> speed_mask{7};
  std::atomic<double> runtime_offset;
  std::function<void(const std::string&)> monitor_sink;
  std::atomic<std::uint64_t> frames{0}, dropped{0}, clients_count{0}, accepted{0};
  std::mutex queue_mutex;
  using Frame = std::variant<js8core::events::Decoded, js8core::events::Js880Decoded>;
  std::deque<std::pair<Frame, std::int64_t>> pending;
  std::deque<std::pair<std::string, json>> pending_events;
  std::mutex tx_mutex;
  std::condition_variable tx_ready;
  struct TxRequest {
    std::string id, text, selected_call;
    int mode = 0;
    double frequency = 0, delay = 0;
    bool force_identify = false, force_data = false;
  };
  std::deque<TxRequest> tx_queue;
  std::set<std::string> tx_ids, cancel_ids;
  bool tx_stopping = false;
  std::string tx_active_id;
  std::string tx_phase;
  std::uint64_t tx_generation = 0;
  const std::string instance_id = process_instance_id();
  js8core::Js8Engine* engine = nullptr;
  RigControlAdapter* rig = nullptr;
  std::shared_ptr<std::atomic<bool>> capture_ready;
  std::shared_ptr<std::atomic<bool>> vox_tx_active;
  std::shared_ptr<std::atomic<std::int64_t>> last_capture;
  DirectedAssembler assembler;
  std::vector<Client> clients;
  std::chrono::steady_clock::time_point started;

  Impl(const Config& c, Logger& l) : config(c), logger(l), runtime_offset(c.tx_audio_frequency_hz), assembler(c) {}

  void queue_event(std::string type, json payload) noexcept {
    try {
      if (monitor_sink) monitor_sink(type + " " + payload.dump());
      std::lock_guard lock(queue_mutex);
      if (pending_events.size() >= static_cast<std::size_t>(config.api_pending_frames)) return;
      pending_events.emplace_back(std::move(type), std::move(payload));
      notify();
    } catch (...) {}
  }

  void tx_run() noexcept {
    std::optional<TxRequest> current;
    bool started_tx = false;
    std::size_t frame_index = 0;
    std::vector<std::pair<std::string, int>> built_frames;
    std::chrono::steady_clock::time_point next_frame{};
    int period_seconds = 0;
    for (;;) {
      if (!current) {
        std::unique_lock lock(tx_mutex);
        tx_ready.wait(lock, [this] { return tx_stopping || !tx_queue.empty(); });
        if (tx_stopping && tx_queue.empty()) break;
        current = std::move(tx_queue.front());
        tx_queue.pop_front();
        tx_active_id = current->id;
        tx_phase = "starting";
        ++tx_generation;
        lock.unlock();
        started_tx = false; frame_index = 0; built_frames.clear();
        try {
          if (!engine || !engine_running.load()) throw std::runtime_error("engine_not_running");
          const auto mycall = normalize_tx_text(config.station_callsign);
          const auto grid = normalize_tx_text(config.station_grid.substr(0, std::min<std::size_t>(6, config.station_grid.size())));
          built_frames = build_tx_frames(mycall, grid, current->selected_call,
              current->text, current->force_identify, current->force_data, current->mode);
          if (built_frames.empty()) throw std::runtime_error("message_cannot_be_encoded");
          const auto smode = current->mode == 0 ? js8core::protocol::SubmodeId::A :
              current->mode == 1 ? js8core::protocol::SubmodeId::B : js8core::protocol::SubmodeId::E;
          const auto descriptor = js8core::protocol::find(smode);
          if (!descriptor) throw std::runtime_error("unsupported_mode");
          period_seconds = descriptor->tx_seconds;
          js8core::TxMessageRequest tx;
          tx.text = current->text; tx.my_call = mycall;
          tx.my_grid = grid;
          tx.selected_call = current->selected_call; tx.submode = current->mode;
          tx.audio_frequency_hz = current->frequency; tx.tx_delay_s = current->delay;
          tx.force_identify = current->force_identify; tx.force_data = current->force_data;
          if (config.tx_ptt_mode == "vox") {
            {
              std::lock_guard state_lock(tx_mutex);
              // Let the ordinary cancellation path handle requests cancelled
              // while their frames were being prepared, before emitting audio.
              if (tx_stopping || cancel_ids.contains(current->id)) continue;
            }
            if (!vox_capture_fresh(capture_ready, last_capture) || !vox_tx_active)
              throw std::runtime_error("audio_capture_not_ready");
            vox_tx_active->store(true);
            if (!vox_capture_fresh(capture_ready, last_capture)) throw std::runtime_error("audio_capture_not_ready");
          }
          if (!engine->transmit_message(tx)) throw std::runtime_error("core_rejected_transmission");
          {
            std::lock_guard state_lock(tx_mutex);
            if (tx_phase != "cancelling" && !tx_stopping) tx_phase = "waiting";
            ++tx_generation;
          }
        } catch (const std::exception& e) {
          if (config.tx_ptt_mode == "vox" && vox_tx_active) vox_tx_active->store(false);
          { std::lock_guard state_lock(tx_mutex); tx_phase = "stopping"; ++tx_generation; }
          queue_event("TX.ERROR", {{"request_id", current->id}, {"reason", e.what()}});
          std::lock_guard lock(tx_mutex); tx_ids.erase(current->id); cancel_ids.erase(current->id);
          tx_active_id.clear(); tx_phase.clear(); ++tx_generation;
          current.reset();
        }
        continue;
      }
      bool cancel = false, shutdown = false;
      {
        std::lock_guard lock(tx_mutex);
        cancel = cancel_ids.contains(current->id);
        shutdown = tx_stopping;
      }
      if ((cancel || shutdown) && engine) {
        engine->stop_transmit();
        if (config.tx_ptt_mode == "vox" && vox_tx_active) vox_tx_active->store(false);
        queue_event("TX.CANCEL", {{"request_id", current->id}, {"reason", shutdown ? "shutdown" : "requested"}});
        std::lock_guard lock(tx_mutex); tx_ids.erase(current->id); cancel_ids.erase(current->id);
        tx_active_id.clear(); tx_phase.clear(); ++tx_generation;
        current.reset();
        continue;
      }
      if (engine && engine->is_transmitting_audio()) {
        const auto now = std::chrono::steady_clock::now();
        if (!started_tx) {
          started_tx = true;
          {
            std::lock_guard state_lock(tx_mutex);
            if (tx_phase != "cancelling" && !tx_stopping) { tx_phase = "transmitting"; ++tx_generation; }
          }
          next_frame = now;
          queue_event("TX.START", {{"request_id", current->id}, {"started_at", utc_now()},
              {"frame_count", built_frames.size()}, {"remote_delivery", "unknown"}});
        }
        if (frame_index < built_frames.size() && now >= next_frame) {
          const auto& frame = built_frames[frame_index];
          queue_event("TX.FRAME", {{"request_id", current->id}, {"index", frame_index},
              {"count", built_frames.size()}, {"packed", frame.first}, {"flags", frame.second},
              {"mode", current->mode == 0 ? "A" : current->mode == 1 ? "B" : "E"}});
          ++frame_index;
          next_frame = now + std::chrono::seconds(period_seconds);
        }
      }
      if (engine && !engine->is_transmitting()) {
        if (config.tx_ptt_mode == "vox" && vox_tx_active) vox_tx_active->store(false);
        { std::lock_guard state_lock(tx_mutex); if (tx_phase != "cancelling") tx_phase = "stopping"; ++tx_generation; }
        if (started_tx) queue_event("TX.END", {{"request_id", current->id}, {"ended_at", utc_now()},
            {"frames_started", frame_index}, {"frame_count", built_frames.size()},
            {"status", "modem_complete"}, {"remote_delivery", "unknown"}});
        else queue_event("TX.ERROR", {{"request_id", current->id}, {"reason", "transmission_ended_before_audio_start"}});
        std::lock_guard lock(tx_mutex); tx_ids.erase(current->id); cancel_ids.erase(current->id);
        tx_active_id.clear(); tx_phase.clear(); ++tx_generation;
        current.reset();
        continue;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

  void notify() noexcept {
    const std::uint64_t one = 1;
    if (wake < 0) return;
    ssize_t result;
    do { result = ::write(wake, &one, sizeof(one)); } while (result < 0 && errno == EINTR);
    // A full eventfd is already readable. The poll timeout also wakes the worker.
  }

  void enqueue(Client& c, const json& message) {
    if (c.fd < 0) return;
    auto line = message.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
    if (c.output.size() + line.size() > static_cast<std::size_t>(config.api_max_output_bytes)) { close_fd(c.fd); return; }
    c.output += line;
  }

  void request(Client& c, const std::string& line) {
    json id = nullptr;
    auto error = [&](const char* code, const char* message) {
      enqueue(c, envelope("ERROR", id, {{"code", code}, {"message", message}}));
    };
    try {
      auto req = json::parse(line);
      if (!req.is_object()) { error("invalid_request", "Expected a JSON object"); return; }
      if (req.contains("id")) {
        if (!req["id"].is_null() && !req["id"].is_string() && !req["id"].is_number_integer()) {
          error("invalid_request", "id must be a string, integer or null"); return;
        }
        id = req["id"];
      }
      if (!req.contains("version") || req["version"] != 1) {
        error("unsupported_version", "Supported version is 1"); return;
      }
      if (!req.contains("type") || !req["type"].is_string()) {
        error("invalid_request", "Missing request type"); return;
      }
      const auto type = req["type"].get<std::string>();
      const auto payload = req.value("payload", json::object());
      if (!payload.is_object()) { error("invalid_request", "payload must be an object"); return; }
      if (type == "AUTH") {
        if (!payload.contains("token") || !payload["token"].is_string() ||
            !token_matches(payload["token"].get<std::string>(), config.api_token)) {
          logger.write(LogLevel::Warn, "API authentication failed");
          error("authentication_failed", "Invalid credentials"); return;
        }
        c.authenticated = true;
        logger.write(LogLevel::Info, "API client authenticated");
        enqueue(c, envelope("RESPONSE", id, {{"authenticated", true}})); return;
      }
      if (!c.authenticated) { error("authentication_required", "Authenticate first"); return; }
      logger.write(LogLevel::Debug, "API request " + type);
      if (type == "PING") {
        enqueue(c, envelope("RESPONSE", id, {{"pong", true}}));
      } else if (type == "MODEM.GET_CAPABILITIES") {
        enqueue(c, envelope("RESPONSE", id, {
          {"api_versions", {1}}, {"events", topics},
          {"requests", {"AUTH", "PING", "SUBSCRIBE", "UNSUBSCRIBE", "MODEM.GET_CAPABILITIES", "MODEM.GET_STATUS",
            "TX.SEND", "TX.CANCEL", "TX.GET_STATUS", "RIG.GET_HEALTH", "RIG.GET_STATUS", "RIG.GET_FREQ", "RIG.SET_FREQ",
            "MODE.GET_SPEED", "MODE.SET_SPEED", "MODEM.GET_OFFSET", "MODEM.SET_OFFSET",
            "STATION.GET_CALLSIGN", "STATION.GET_GRID"}},
          {"directed_assembly", true}, {"transmission", config.tx_enabled}, {"tx_ptt_mode", config.tx_ptt_mode},
          {"mode_speeds", mode_names(speed_mask.load())}
        }));
      } else if (type == "MODEM.GET_STATUS") {
        const auto uptime = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - started).count();
        enqueue(c, envelope("RESPONSE", id, {
          {"api_running", active.load()}, {"engine_running", engine_running.load()},
          {"audio_enabled", config.audio_enabled}, {"rig_enabled", config.rig_enabled},
          {"uptime_seconds", uptime}, {"clients", clients_count.load()},
          {"connections_accepted", accepted.load()}, {"decoded_frames", frames.load()},
          {"dropped_frames", dropped.load()}
          ,{"tx_enabled", config.tx_enabled}, {"tx_ptt_mode", config.tx_ptt_mode}, {"tx_queued", [this] { std::lock_guard lock(tx_mutex); return tx_queue.size(); }()},
          {"mode_speeds", mode_names(speed_mask.load())}, {"tx_audio_frequency_hz", config.tx_audio_frequency_hz}
        }));
      } else if (type == "TX.GET_STATUS") {
        json status;
        {
          std::lock_guard lock(tx_mutex);
          json queued = json::array();
          for (const auto& tx : tx_queue) queued.push_back(tx.id);
          const bool running = engine_running.load();
          const bool available = running && engine && !tx_stopping;
          const bool core_tx = available && engine->is_transmitting();
          const bool idle = available && tx_active_id.empty() && tx_queue.empty() && !core_tx;
          const std::string state = !available ? "unavailable" :
              !tx_active_id.empty() ? tx_phase : core_tx ? "untracked" : !tx_queue.empty() ? "queued" : "idle";
          json active_tx = nullptr;
          if (!tx_active_id.empty()) active_tx = {{"request_id", tx_active_id}, {"phase", tx_phase}};
          status = {{"instance_id", instance_id}, {"generation", tx_generation},
                    {"state", state}, {"idle", idle}, {"engine_running", running},
                    {"core_transmitting", available ? json(core_tx) : json(nullptr)},
                    {"tx_enabled", config.tx_enabled}, {"stopping", tx_stopping},
                    {"active", active_tx}, {"queued_request_ids", std::move(queued)},
                    {"tx_ptt_mode", config.tx_ptt_mode}};
          if (config.tx_ptt_mode == "vox") {
            status["physical_ptt"] = nullptr;
            status["configured_frequency_hz"] = config.vox_frequency_hz ? json(config.vox_frequency_hz) : json(nullptr);
            status["capture_ready"] = vox_capture_fresh(capture_ready, last_capture);
          }
        }
        enqueue(c, envelope("RESPONSE", id, status));
      } else if (type == "RIG.GET_HEALTH") {
        enqueue(c, envelope("RESPONSE", id, rig_health(rig)));
      } else if (type == "RIG.GET_STATUS" || type == "RIG.GET_FREQ") {
        const auto state = rig ? rig->snapshot() : js8core::RigState{};
        if (config.tx_ptt_mode == "vox") {
          json result = {{"online", false}, {"ptt", nullptr}, {"ptt_source", "unavailable"},
                         {"frequency_source", config.vox_frequency_hz ? "configured" : "unavailable"},
                         {"configured_frequency_hz", config.vox_frequency_hz ? json(config.vox_frequency_hz) : json(nullptr)}};
          if (type == "RIG.GET_FREQ") result["frequency_hz"] = nullptr;
          else { result["rx_frequency_hz"] = nullptr; result["tx_frequency_hz"] = nullptr; result["mode"] = "unknown"; }
          enqueue(c, envelope("RESPONSE", id, result));
        } else if (type == "RIG.GET_FREQ") enqueue(c, envelope("RESPONSE", id,
            {{"online", state.online}, {"frequency_hz", state.online ? json(state.rx_frequency) : json(nullptr)}}));
        else enqueue(c, envelope("RESPONSE", id, {{"online", state.online},
          {"rx_frequency_hz", state.online ? json(state.rx_frequency) : json(nullptr)},
          {"tx_frequency_hz", state.online ? json(state.tx_frequency) : json(nullptr)},
          {"mode", rig_mode_name(state.mode)}, {"ptt", state.ptt}}));
      } else if (type == "RIG.SET_FREQ") {
        if (!payload.contains("frequency_hz") || !payload["frequency_hz"].is_number_unsigned() && !payload["frequency_hz"].is_number_integer()) { error("invalid_request", "frequency_hz must be a positive integer"); return; }
        const auto frequency = payload["frequency_hz"].get<std::uint64_t>();
        if (frequency == 0 || !rig || !rig->set_frequency(frequency)) { error("rig_unavailable", "Rig is offline or frequency is invalid"); return; }
        logger.write(LogLevel::Debug, "Rig frequency change accepted: " + std::to_string(frequency) + " Hz");
        enqueue(c, envelope("RESPONSE", id, {{"accepted", true}, {"frequency_hz", frequency}}));
      } else if (type == "MODE.GET_SPEED") {
        enqueue(c, envelope("RESPONSE", id, {{"speeds", mode_names(speed_mask.load())}}));
      } else if (type == "MODE.SET_SPEED") {
        if (!payload.contains("speeds") || !payload["speeds"].is_array()) { error("invalid_request", "speeds must be an array"); return; }
        int mask = 0;
        for (const auto& speed : payload["speeds"]) {
          if (!speed.is_string()) { error("invalid_request", "speed names must be strings"); return; }
          mask |= mode_bit(speed.get<std::string>());
        }
        if (!mask) { error("invalid_request", "speeds must contain A, B or E"); return; }
        speed_mask.store(mask); if (engine) engine->set_submodes(core_mode_mask(mask));
        logger.write(LogLevel::Debug, "JS8 speed selection changed");
        enqueue(c, envelope("RESPONSE", id, {{"speeds", mode_names(mask)}}));
      } else if (type == "MODEM.GET_OFFSET") {
        enqueue(c, envelope("RESPONSE", id, {{"audio_frequency_hz", config.tx_audio_frequency_hz}}));
      } else if (type == "MODEM.SET_OFFSET") {
        if (!payload.contains("audio_frequency_hz") || !payload["audio_frequency_hz"].is_number()) { error("invalid_request", "audio_frequency_hz must be numeric"); return; }
        const auto value = payload["audio_frequency_hz"].get<double>();
        if (!std::isfinite(value) || value < 100.0 || value > 4000.0) { error("invalid_request", "audio_frequency_hz must be 100 through 4000 Hz"); return; }
        config.tx_audio_frequency_hz = value;
        runtime_offset.store(value);
        logger.write(LogLevel::Debug, "TX audio offset changed to " + std::to_string(value) + " Hz");
        enqueue(c, envelope("RESPONSE", id, {{"audio_frequency_hz", value}, {"persistent", false}}));
      } else if (type == "STATION.GET_CALLSIGN") {
        enqueue(c, envelope("RESPONSE", id, {{"callsign", config.station_callsign}}));
      } else if (type == "STATION.GET_GRID") {
        enqueue(c, envelope("RESPONSE", id, {{"grid", config.station_grid}}));
      } else if (type == "TX.SEND") {
        if (!config.tx_enabled) { error("transmission_disabled", "TX is disabled in configuration"); return; }
        if (!payload.contains("request_id") || !payload["request_id"].is_string() || payload["request_id"].get<std::string>().empty() || payload["request_id"].get<std::string>().size() > 128 || !payload.contains("text") || !payload["text"].is_string() || payload["text"].get<std::string>().empty() || payload["text"].get<std::string>().size() > static_cast<std::size_t>(config.assembly_max_text_bytes)) { error("invalid_request", "request_id and non-empty text within assembly_max_text_bytes are required"); return; }
        TxRequest tx; tx.id = payload["request_id"].get<std::string>(); tx.text = payload["text"].get<std::string>();
        const auto mode = payload.value("mode", std::string("A")); tx.mode = mode == "A" ? 0 : mode == "B" ? 1 : mode == "E" ? 2 : -1;
        if (tx.mode < 0 || !(speed_mask.load() & (1 << tx.mode))) { error("unsupported_mode", "Requested mode is not enabled"); return; }
        tx.selected_call = payload.value("selected_call", std::string());
        try {
          tx.text = normalize_tx_text(tx.text);
          tx.selected_call = normalize_tx_text(tx.selected_call);
        } catch (const std::invalid_argument&) {
          error("unsupported_character", "TX text and selected_call must contain only supported printable ASCII characters"); return;
        }
        tx.frequency = payload.value("audio_frequency_hz", config.tx_audio_frequency_hz);
        tx.delay = payload.value("tx_delay_s", config.tx_delay_s);
        tx.force_identify = payload.value("force_identify", false); tx.force_data = payload.value("force_data", false);
        if (!std::isfinite(tx.frequency) || tx.frequency < 100.0 || tx.frequency > 4000.0 || !std::isfinite(tx.delay) || tx.delay < 0 || tx.delay > 30) { error("invalid_request", "TX frequency or delay is outside its allowed range"); return; }
        {
          std::lock_guard lock(tx_mutex);
          if (tx_ids.contains(tx.id)) { error("duplicate_request_id", "request_id is already queued or active"); return; }
          if (tx_queue.size() >= static_cast<std::size_t>(config.tx_queue_limit)) { error("tx_queue_full", "Transmission queue is full"); return; }
          tx_ids.insert(tx.id); tx_queue.push_back(tx); ++tx_generation;
        }
        std::size_t position = 0;
        { std::lock_guard lock(tx_mutex); position = tx_queue.size(); }
        try {
          if (monitor_sink) monitor_sink("TX.MESSAGE " + json{{"request_id", tx.id}, {"text", tx.text}}.dump());
        } catch (...) {}
        queue_event("TX.QUEUED", {{"request_id", tx.id}, {"position", position}}); tx_ready.notify_one();
        enqueue(c, envelope("RESPONSE", id, {{"accepted", true}, {"request_id", tx.id}, {"status", "queued"}}));
      } else if (type == "TX.CANCEL") {
        if (!payload.contains("request_id") || !payload["request_id"].is_string()) { error("invalid_request", "request_id is required"); return; }
        const auto request_id = payload["request_id"].get<std::string>();
        bool found = false, was_queued = false;
        {
          std::lock_guard lock(tx_mutex);
          for (auto it = tx_queue.begin(); it != tx_queue.end(); ++it) if (it->id == request_id) {
            tx_queue.erase(it); tx_ids.erase(request_id); ++tx_generation; found = true; was_queued = true; break;
          }
          if (!found && tx_ids.contains(request_id)) {
            cancel_ids.insert(request_id);
            if (tx_active_id == request_id) tx_phase = "cancelling";
            ++tx_generation; found = true;
          }
        }
        if (!found) { error("unknown_request_id", "No queued or active transmission has this request_id"); return; }
        if (was_queued) queue_event("TX.CANCEL", {{"request_id", request_id}, {"reason", "requested_before_start"}});
        tx_ready.notify_one();
        enqueue(c, envelope("RESPONSE", id, {{"accepted", true}, {"request_id", request_id}}));
      } else if (type == "SUBSCRIBE" || type == "UNSUBSCRIBE") {
        if (!payload.contains("events") || !payload["events"].is_array()) {
          error("invalid_request", "events must be an array"); return;
        }
        std::set<std::string> selected;
        for (const auto& item : payload["events"]) {
          if (!item.is_string() || !topics.contains(item.get<std::string>())) {
            error("unknown_event", "Unsupported event name"); return;
          }
          selected.insert(item.get<std::string>());
        }
        for (const auto& name : selected) {
          if (type == "SUBSCRIBE") c.subscriptions.insert(name);
          else c.subscriptions.erase(name);
        }
        enqueue(c, envelope("RESPONSE", id, {{"events", c.subscriptions}}));
      } else {
        error("unknown_request", "Unsupported request type");
      }
    } catch (const json::exception&) {
      error("invalid_json", "Invalid JSON or field type");
    }
  }

  void read_client(Client& c) {
    char buffer[8192];
    const auto n = ::recv(c.fd, buffer, sizeof(buffer), 0);
    if (n == 0) { close_fd(c.fd); return; }
    if (n < 0) {
      if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) close_fd(c.fd);
      return;
    }
    c.input.append(buffer, static_cast<std::size_t>(n));
    while (c.fd >= 0) {
      const auto pos = c.input.find('\n');
      if (pos == std::string::npos) {
        if (c.input.size() > static_cast<std::size_t>(config.api_max_line_bytes)) close_fd(c.fd);
        break;
      }
      if (pos > static_cast<std::size_t>(config.api_max_line_bytes)) { close_fd(c.fd); break; }
      auto line = c.input.substr(0, pos);
      c.input.erase(0, pos + 1);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!line.empty()) request(c, line);
    }
  }

  void broadcast(const std::vector<ReceiveEvent>& events) {
    for (const auto& [type, payload] : events) broadcast_one(type, payload);
  }

  void broadcast_one(const std::string& type, const json& payload) {
    if (type.starts_with("TX.")) {
      const auto request_id = payload.value("request_id", std::string());
      const auto level = type == "TX.ERROR" ? LogLevel::Warn : type == "TX.FRAME" ? LogLevel::Debug : LogLevel::Info;
      logger.write(level, type + (request_id.empty() ? "" : " request_id=" + request_id));
    } else {
      logger.write(LogLevel::Debug, "Receive event " + type);
    }
    const auto message = envelope(type, nullptr, payload);
    for (auto& c : clients)
      if (c.authenticated && c.subscriptions.contains(type)) enqueue(c, message);
  }

  void distribute() {
    decltype(pending) batch;
    decltype(pending_events) events;
    {
      std::lock_guard lock(queue_mutex);
      batch.swap(pending);
      events.swap(pending_events);
    }
    for (const auto& [type, payload] : events) {
      broadcast_one(type, payload);
    }
    for (const auto& [frame, observed] : batch) {
      std::visit([&](const auto& f) {
        if constexpr (std::is_same_v<std::decay_t<decltype(f)>, js8core::events::Decoded>) {
          logger.write(LogLevel::Debug, "Decoded JS8 frame mode=" + std::to_string(f.mode) +
              " snr_db=" + std::to_string(f.snr) + " offset_hz=" + std::to_string(f.frequency));
        } else {
          logger.write(LogLevel::Debug, "Decoded JS8-80/160 frame");
        }
        auto events = receive_events(f, utc_timestamp(observed));
        broadcast(events);
        if constexpr (std::is_same_v<std::decay_t<decltype(f)>, js8core::events::Decoded>) {
          broadcast(assembler.accept(f, events.front().second, observed));
        }
      }, frame);
    }
    broadcast(assembler.expire(utc_milliseconds()));
  }

  void run() noexcept {
    try {
      while (active.load()) {
        distribute();
        const auto count = clients.size();
        std::vector<pollfd> fds{{listener, POLLIN, 0}, {wake, POLLIN, 0}};
        for (const auto& c : clients)
          fds.push_back({c.fd, static_cast<short>(POLLIN | (c.output.empty() ? 0 : POLLOUT)), 0});
        const int result = ::poll(fds.data(), fds.size(), 100);
        if (result < 0) {
          if (errno == EINTR) continue;
          throw std::runtime_error("API poll failed");
        }
        if (fds[1].revents & POLLIN) {
          std::uint64_t value;
          while (::read(wake, &value, sizeof(value)) > 0) {}
        }
        for (std::size_t i = 0; i < count; ++i) {
          auto& c = clients[i];
          const auto revents = fds[i + 2].revents;
          if (revents & (POLLERR | POLLHUP | POLLNVAL)) { close_fd(c.fd); continue; }
          if (revents & POLLIN) read_client(c);
          if (c.fd >= 0 && (revents & POLLOUT) && !c.output.empty()) {
            const auto n = ::send(c.fd, c.output.data(), c.output.size(), MSG_NOSIGNAL);
            if (n > 0) c.output.erase(0, static_cast<std::size_t>(n));
            else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) close_fd(c.fd);
          }
        }
        for (auto it = clients.begin(); it != clients.end();) {
          if (it->fd < 0) it = clients.erase(it);
          else ++it;
        }
        if (fds[0].revents & POLLIN) {
          for (int i = 0; i < 32; ++i) {
            const int fd = ::accept4(listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (fd < 0) break;
            if (clients.size() >= static_cast<std::size_t>(config.api_max_clients)) { ::close(fd); continue; }
            Client c;
            c.fd = fd;
            c.authenticated = config.api_token.empty();
            clients.push_back(std::move(c));
            ++accepted;
            logger.write(LogLevel::Debug, "API client connected");
          }
        }
        clients_count.store(clients.size());
      }
    } catch (const std::exception& error) {
      logger.write(LogLevel::Error, error.what());
    } catch (...) {
      logger.write(LogLevel::Error, "API worker failed");
    }
    active.store(false);
    for (auto& c : clients) close_fd(c.fd);
    clients.clear();
    clients_count.store(0);
  }
};

ApiServer::ApiServer(const Config& config, Logger& logger)
    : impl_(std::make_unique<Impl>(config, logger)) {}
ApiServer::~ApiServer() { stop(); }

void ApiServer::start() {
  auto& s = *impl_;
  if (s.active.load()) return;
  if (s.worker.joinable()) s.worker.join();
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<std::uint16_t>(s.config.api_port));
  if (inet_pton(AF_INET, s.config.api_bind.c_str(), &address.sin_addr) != 1 ||
      ((ntohl(address.sin_addr.s_addr) >> 24) != 127 && s.config.api_token.size() < 16))
    throw std::runtime_error("Invalid or unauthenticated API bind address");
  s.listener = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (s.listener < 0) throw std::runtime_error("Cannot create API socket");
  const int reuse = 1;
  (void)::setsockopt(s.listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  if (::bind(s.listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
      ::listen(s.listener, s.config.api_max_clients) < 0) {
    const auto reason = std::string(std::strerror(errno));
    close_fd(s.listener);
    throw std::runtime_error("Cannot bind API socket: " + reason);
  }
  socklen_t size = sizeof(address);
  if (::getsockname(s.listener, reinterpret_cast<sockaddr*>(&address), &size) < 0) {
    close_fd(s.listener);
    throw std::runtime_error("Cannot inspect API socket");
  }
  s.port = ntohs(address.sin_port);
  s.wake = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (s.wake < 0) { close_fd(s.listener); throw std::runtime_error("Cannot create API wake descriptor"); }
  s.started = std::chrono::steady_clock::now();
  s.active.store(true);
  try {
    s.worker = std::thread([&s] { s.run(); });
    if (s.config.tx_enabled) s.tx_worker = std::thread([&s] { s.tx_run(); });
  }
  catch (...) { s.active.store(false); close_fd(s.wake); close_fd(s.listener); throw; }
  s.logger.write(LogLevel::Info, "TCP API listening on " + s.config.api_bind + ":" + std::to_string(s.port));
}

void ApiServer::stop() {
  auto& s = *impl_;
  {
    std::lock_guard lock(s.tx_mutex);
    s.tx_stopping = true;
    if (!s.tx_active_id.empty()) s.tx_phase = "cancelling";
    s.tx_queue.clear();
    s.cancel_ids.insert(s.tx_ids.begin(), s.tx_ids.end());
    ++s.tx_generation;
  }
  s.tx_ready.notify_all();
  if (s.tx_worker.joinable()) s.tx_worker.join();
  s.active.store(false);
  s.notify();
  if (s.worker.joinable()) s.worker.join();
  close_fd(s.listener);
  close_fd(s.wake);
}

void ApiServer::set_engine_running(bool running) {
  std::lock_guard lock(impl_->tx_mutex);
  if (impl_->engine_running.load() != running) { impl_->engine_running.store(running); ++impl_->tx_generation; }
}
void ApiServer::set_runtime(js8core::Js8Engine* engine, RigControlAdapter* rig,
                            std::shared_ptr<std::atomic<bool>> capture_ready,
                            std::shared_ptr<std::atomic<bool>> vox_tx_active,
                            std::shared_ptr<std::atomic<std::int64_t>> last_capture) {
  impl_->engine = engine;
  impl_->rig = rig;
  impl_->capture_ready = std::move(capture_ready);
  impl_->vox_tx_active = std::move(vox_tx_active);
  impl_->last_capture = std::move(last_capture);
  int mask = 0;
  std::size_t start = 0;
  while (start <= impl_->config.mode_speeds.size()) {
    const auto end = impl_->config.mode_speeds.find(',', start);
    const auto token = impl_->config.mode_speeds.substr(start, end == std::string::npos ? std::string::npos : end - start);
    mask |= mode_bit(token);
    if (end == std::string::npos) break;
    start = end + 1;
  }
  if (mask == 0) mask = 7;
  impl_->speed_mask.store(mask);
  if (engine) engine->set_submodes(core_mode_mask(mask));
}
bool ApiServer::running() const { return impl_->active.load(); }
int ApiServer::bound_port() const { return impl_->port; }
double ApiServer::tx_offset() const { return impl_->runtime_offset.load(); }
void ApiServer::set_monitor_sink(std::function<void(const std::string&)> sink) { impl_->monitor_sink = std::move(sink); }

namespace {
template<class State, class Frame>
void publish_frame(State& s, const Frame& frame) noexcept {
  ++s.frames;
  if (!s.active.load()) return;
  try {
    std::unique_lock lock(s.queue_mutex, std::try_to_lock);
    if (!lock.owns_lock() || s.pending.size() >= static_cast<std::size_t>(s.config.api_pending_frames)) { ++s.dropped; return; }
    s.pending.emplace_back(frame, utc_milliseconds());
    lock.unlock();
    s.notify();
  } catch (...) { ++s.dropped; }
}
}  // namespace
void ApiServer::publish(const js8core::events::Decoded& frame) noexcept { publish_frame(*impl_, frame); }
void ApiServer::publish(const js8core::events::Js880Decoded& frame) noexcept { publish_frame(*impl_, frame); }
}  // namespace js8modem
