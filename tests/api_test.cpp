#include "js8modem/api_server.hpp"
#include "js8modem/directed_assembler.hpp"
#include "js8modem/receive_events.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

using json = nlohmann::json;
namespace vc = js8core::protocol::varicode;

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

struct Socket {
  int fd = -1;
  explicit Socket(int port) {
    fd = socket(AF_INET, SOCK_STREAM, 0);
    require(fd >= 0, "socket");
    // Directed completions now include a two-second decoder-settling period.
    timeval timeout{6, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    require(connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "connect");
  }
  ~Socket() { if (fd >= 0) close(fd); }
  void raw(const std::string& s) {
    std::size_t sent = 0;
    while (sent < s.size()) {
      auto n = send(fd, s.data() + sent, s.size() - sent, MSG_NOSIGNAL);
      require(n > 0, "send");
      sent += static_cast<std::size_t>(n);
    }
  }
  void send_request(const std::string& type, json payload = json::object()) {
    raw(json{{"version", 1}, {"type", type}, {"id", "test"}, {"payload", payload}}.dump() + "\n");
  }
  json read() {
    std::string line;
    char ch;
    while (recv(fd, &ch, 1, 0) == 1) {
      if (ch == '\n') return json::parse(line);
      line += ch;
    }
    throw std::runtime_error("response timeout or closed");
  }
};

int main() {
  try {
    int count = 0;
    auto data = vc::pack_data_message("HELLO WORLD", &count);
    js8core::events::Decoded f;
    f.data = data; f.type = 3; f.utc = 123015; f.snr = -12; f.frequency = 1350; f.mode = 0;
    auto events = js8modem::receive_events(f, "2026-12-23T12:30:15.000Z");
    require(events.size() == 2 && events[0].first == "RX.FRAME", "data events");
    const auto& frame = events[0].second;
    require(frame["packed"] == data && frame["classification"] == "data" &&
            frame["first"] == true && frame["last"] == true &&
            frame["message_integrity"] == "not_checked", "frame fields");

    auto frames = vc::build_message_frames("KO4YAW", "DM79", "", "KF5HCR MSG HELLO WORLD", false, false, 0);
    require(!frames.empty(), "directed fixture");
    bool directed = false;
    for (auto& [packed, bits] : frames) {
      f.data = packed; f.type = bits;
      auto e = js8modem::receive_events(f, "fixture");
      if (e[0].second["classification"] == "directed") {
        require(e[0].second["source"] == "KO4YAW" && e[0].second["destination"] == "KF5HCR" &&
                !e[0].second["command_id"].is_null(), "directed fields");
        require(e.size() == 3 && e[2].first == "RX.SPOT", "directed spot");
        directed = true;
      }
    }
    require(directed, "directed classification");
    auto heartbeat = vc::pack_heartbeat_message("HB DM79", "KO4YAW", &count);
    require(!heartbeat.empty(), "heartbeat fixture");
    f.data = heartbeat; f.type = 3;
    auto hb = js8modem::receive_events(f, "fixture");
    require(hb[0].second["classification"] == "heartbeat" &&
            hb[0].second["source"] == "KO4YAW" && hb[0].second["grid"] == "DM79" &&
            hb.size() == 3, "heartbeat fields");
    auto compound = vc::pack_compound_message("`KO4YAW/P DM79", &count);
    require(!compound.empty(), "compound fixture");
    f.data = compound; f.type = 3;
    auto cmp = js8modem::receive_events(f, "fixture");
    require(cmp[0].second["classification"] == "compound" &&
            cmp[0].second["callsign"] == "KO4YAW/P" && cmp[0].second["grid"] == "DM79" &&
            cmp.size() == 2, "compound fields");
    auto cd = vc::pack_compound_message("`KF5HCR/P MSG", &count);
    require(!cd.empty(), "compound directed fixture");
    f.data = cd; f.type = 3;
    auto cdir = js8modem::receive_events(f, "fixture");
    require(cdir[0].second["classification"] == "compound_directed" &&
            cdir[0].second["destination"] == "KF5HCR/P" &&
            !cdir[0].second["command_id"].is_null(), "compound directed fields");
    auto fast = vc::pack_fast_data_message("HELLO", &count);
    f.data = fast; f.type = 4;
    require(js8modem::receive_events(f, "fixture")[0].second["classification"] == "fast_data", "fast data");
    js8core::events::Js880Decoded wide;
    wide.payload = {0, 255}; wide.is_final = false; wide.is_160 = true;
    auto wide_events = js8modem::receive_events(wide, "fixture");
    require(wide_events[0].second["payload_hex"] == "00ff" &&
            wide_events[0].second["is_final"] == false, "wide payload");

    js8modem::Config config;
    config.tx_enabled = true;
    config.api_bind = "127.0.0.1";
    config.api_port = 0;
    config.api_token = "test-token-123456789";
    js8modem::Logger logger(js8modem::LogLevel::Error);
    js8modem::ApiServer server(config, logger);
    std::mutex monitor_mutex;
    std::string monitor_message;
    server.set_monitor_sink([&](const std::string& event) {
      if (event.starts_with("TX.MESSAGE ")) {
        std::lock_guard lock(monitor_mutex);
        monitor_message = event;
      }
    });
    server.start();
    Socket a(server.bound_port()), b(server.bound_port());
    a.send_request("MODEM.GET_STATUS");
    require(a.read()["payload"]["code"] == "authentication_required", "auth required");
    a.send_request("AUTH", {{"token", "wrong"}});
    require(a.read()["type"] == "ERROR", "wrong token");
    for (auto* c : {&a, &b}) {
      c->send_request("AUTH", {{"token", config.api_token}});
      require(c->read()["payload"]["authenticated"] == true, "auth");
      c->send_request("SUBSCRIBE", {{"events", {"RX.FRAME"}}});
      require(c->read()["type"] == "RESPONSE", "subscribe");
    }
    a.send_request("TX.SEND", {{"request_id", "bad-character"}, {"text", "WD5EED MSG HELLO\nWORLD"}});
    require(a.read()["payload"]["code"] == "unsupported_character", "TX rejects unsupported text before queue");
    a.send_request("TX.SEND", {{"request_id", "bad-selected"}, {"text", "HELLO"}, {"selected_call", "WD5EED\t"}});
    require(a.read()["payload"]["code"] == "unsupported_character", "TX rejects unsupported selected call");
    a.send_request("TX.SEND", {{"request_id", "normalized"}, {"text", "WD5EED MSG Merry Christmas! 73, Chris KO4YAW"}});
    require(a.read()["payload"]["accepted"] == true, "normalized TX accepted");
    {
      std::lock_guard lock(monitor_mutex);
      require(monitor_message.find("WD5EED MSG MERRY CHRISTMAS! 73, CHRIS KO4YAW") != std::string::npos,
              "queued monitor text normalized");
    }
    a.raw("{bad json}\n");
    require(a.read()["payload"]["code"] == "invalid_json", "invalid JSON");
    a.raw("{\"version\":2,\"type\":\"PING\",\"id\":42}\n");
    auto error = a.read();
    require(error["id"] == 42 && error["payload"]["code"] == "unsupported_version", "version");
    a.send_request("SUBSCRIBE", {{"events", {"RX.UNKNOWN"}}});
    require(a.read()["payload"]["code"] == "unknown_event", "unknown subscription");
    a.send_request("MODEM.GET_CAPABILITIES");
    auto caps = a.read()["payload"];
    require(caps["directed_assembly"] == true && std::find(caps["requests"].begin(),
            caps["requests"].end(), "RIG.GET_HEALTH") != caps["requests"].end(), "capabilities");
    a.send_request("RIG.GET_HEALTH");
    auto health = a.read()["payload"];
    require(health.at("connection_state") == "disabled" && health.at("ptt").is_null() &&
            health.at("ptt_confirmed") == false && health.at("connection_attempts") == 0, "offline health");
    f.data = data; f.type = 3;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    server.publish(f);
    require(a.read()["payload"]["packed"] == data && b.read()["payload"]["packed"] == data, "fanout");
    a.send_request("UNSUBSCRIBE", {{"events", {"RX.FRAME"}}});
    require(a.read()["payload"]["events"].empty(), "unsubscribe");
    a.send_request("MODEM.GET_STATUS");
    auto status = a.read()["payload"];
    require(status["decoded_frames"] == 1 && status["clients"] == 2, "status");
    a.send_request("SUBSCRIBE", {{"events", {"RX.BUFFER", "RX.DIRECTED", "RX.INCOMPLETE"}}});
    require(a.read()["type"] == "RESPONSE", "assembly subscription");
    const auto messages = vc::build_message_frames("KO4YAW", "DM79", "",
        "KF5HCR MSG LOOPBACK ASSEMBLY", false, false, 0);
    const auto now = js8modem::utc_milliseconds();
    const auto current_slot = now - now % 15000;
    for (std::size_t i = 0; i < messages.size(); ++i) {
      const auto slot = current_slot - static_cast<long long>(messages.size() - 1 - i) * 15000;
      const auto seconds = static_cast<std::time_t>((slot + 14000) / 1000);
      std::tm tm{};
      gmtime_r(&seconds, &tm);
      js8core::events::Decoded d;
      d.data = messages[i].first; d.type = messages[i].second;
      d.utc = tm.tm_hour * 10000 + tm.tm_min * 100 + tm.tm_sec;
      d.mode = 0; d.frequency = 1600;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      auto published = std::chrono::steady_clock::now();
      server.publish(d);
      auto event = a.read();
      if (i + 1 == messages.size()) {
        require(event["type"] == "RX.DIRECTED" &&
                event["payload"]["text"] == "LOOPBACK ASSEMBLY" &&
                event["payload"]["integrity"]["verified"] == true, "directed API event");
        require(std::chrono::steady_clock::now() - published >= std::chrono::milliseconds(1800),
                "directed API event waits for decoder settling");
      } else require(event["type"] == "RX.BUFFER", "buffer API event");
    }
    server.stop();
    require(!server.running(), "stop");
    return 0;
  } catch (const std::exception& error) {
    fprintf(stderr, "%s\n", error.what());
    return 1;
  }
}
