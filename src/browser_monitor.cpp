#include "js8modem/browser_monitor.hpp"
#include "js8modem/api_server.hpp"
#include "rig_health.hpp"
#include "js8modem/directed_assembler.hpp"
#include "js8modem/receive_events.hpp"
#include "monitor_page.hpp"
#include <arpa/inet.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <variant>

namespace js8modem {
using json = nlohmann::json;
struct BrowserMonitor::Impl {
  Config config;
  RigControlAdapter* rig;
  ApiServer* api;
  DirectedAssembler assembler;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> networks;
  std::mutex mutex;
  using Frame = std::variant<js8core::events::Decoded, js8core::events::Js880Decoded>;
  std::deque<std::pair<Frame, std::int64_t>> frames;
  std::deque<std::string> pending_logs;
  std::deque<std::string> pending_tx;
  js8core::events::Spectrum spectrum;
  std::uint64_t spectrum_sequence = 0, next_traffic = 0, next_log = 0;
  std::deque<json> traffic, logs;
  std::thread worker;
  std::atomic<bool> running{false};
  int listener = -1;
  explicit Impl(const Config& c, RigControlAdapter* r, ApiServer* a)
      : config(c), rig(r), api(a), assembler(c), networks(parse_monitor_networks(c.monitor_allow)) {}
  ~Impl() { stop(); }
  void add(std::deque<json>& out, std::uint64_t& sequence, const std::string& line) {
    if (out.size() >= 300) out.pop_front();
    out.push_back({{"id", ++sequence}, {"line", line}});
  }
  bool allowed(std::uint32_t ip) const {
    for (const auto& [network, mask] : networks) if ((ip & mask) == network) return true;
    return false;
  }
  void drain() {
    std::deque<std::pair<Frame, std::int64_t>> work;
    std::deque<std::string> messages;
    std::deque<std::string> transmissions;
    { std::lock_guard lock(mutex); work.swap(frames); messages.swap(pending_logs); transmissions.swap(pending_tx); }
    for (auto& message : messages) add(logs, next_log, message);
    for (auto& transmission : transmissions) add(traffic, next_traffic, transmission);
    for (auto& [frame, time] : work) {
      std::visit([&](auto& f) {
        auto events = receive_events(f, utc_timestamp(time));
        for (const auto& [type, data] : events) {
          if (type != "RX.FRAME") continue;
          std::string line = data.value("observed_at", std::string{}) + " " + type + " " +
              data.value("source", std::string{}) + " " + data.value("destination", std::string{}) +
              data.value("command", std::string{}) + " " + data.value("content", std::string{});
          line += " [" + data.value("classification", std::string{}) + "]";
          if (data.contains("snr_db") && data["snr_db"].is_number()) line += " SNR " + data["snr_db"].dump() + " dB";
          if (data.contains("offset_hz") && data["offset_hz"].is_number()) line += " @ " + data["offset_hz"].dump() + " Hz";
          add(traffic, next_traffic, line);
          if constexpr (std::is_same_v<std::decay_t<decltype(f)>, js8core::events::Decoded>) {
            for (const auto& [kind, event] : assembler.accept(f, data, time)) {
              if (kind == "RX.DIRECTED" || kind == "RX.INCOMPLETE")
                add(traffic, next_traffic, utc_timestamp(time) + " " + kind + " " +
                    event.value("source", std::string{}) + " " + event.value("destination", std::string{}) +
                    event.value("command", std::string{}) + " " + event.value("text", std::string{}) +
                    (kind == "RX.INCOMPLETE" ? " [unverified: " + event.value("reason", std::string{}) + "]" : " [checksum verified]"));
            }
          }
        }
      }, frame);
    }
    for (const auto& [kind, event] : assembler.expire(utc_milliseconds()))
      add(traffic, next_traffic, kind + " " + event.dump());
  }
  std::string snapshot() {
    drain();
    json spec;
    { std::lock_guard lock(mutex); spec = {{"bins", spectrum.bins}, {"bin_hz", spectrum.bin_hz},
        {"power_db", spectrum.power_db}, {"peak_db", spectrum.peak_db}, {"sequence", spectrum_sequence}}; }
    json frequency = nullptr;
    if (rig) { const auto state = rig->snapshot(); if (state.online) frequency = state.rx_frequency; }
    return json{{"traffic", traffic}, {"logs", logs}, {"spectrum", spec},
                {"rig_health", rig_health(rig)}, {"rig_frequency_hz", frequency}, {"tx_ptt_mode", config.tx_ptt_mode},
                {"configured_frequency_hz", config.tx_ptt_mode == "vox" && config.vox_frequency_hz ? json(config.vox_frequency_hz) : json(nullptr)},
                {"tx_offset_hz", api ? api->tx_offset() : config.tx_audio_frequency_hz}}.dump();
  }
  static void reply(int fd, const char* code, const char* type, const std::string& body) {
    std::string out = std::string("HTTP/1.1 ") + code + "\r\nContent-Type: " + type +
      "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
      "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'\r\n"
      "Connection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    std::size_t sent = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (sent < out.size()) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
      if (left <= 0) break;
      pollfd pfd{fd, POLLOUT, 0};
      if (::poll(&pfd, 1, static_cast<int>(left)) <= 0 || !(pfd.revents & POLLOUT)) break;
      auto n = ::send(fd, out.data() + sent, out.size() - sent, MSG_NOSIGNAL);
      if (n <= 0) break;
      sent += static_cast<std::size_t>(n);
    }
  }
  void serve(int fd, const sockaddr_in& peer) {
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) return;
    if (!allowed(ntohl(peer.sin_addr.s_addr))) { reply(fd, "403 Forbidden", "text/plain", "Forbidden\n"); return; }
    std::string request; char buf[1024];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (request.find("\r\n\r\n") == std::string::npos && request.size() < 8192) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
      if (left <= 0) return;
      pollfd pfd{fd, POLLIN, 0};
      if (::poll(&pfd, 1, static_cast<int>(left)) <= 0 || !(pfd.revents & POLLIN)) return;
      auto n = ::recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) return;
      request.append(buf, static_cast<std::size_t>(n));
    }
    if (request.size() >= 8192 || request.find("\r\n\r\n") == std::string::npos) return;
    auto end = request.find("\r\n");
    const auto first = request.substr(0, end);
    if (first == "GET / HTTP/1.1" || first == "GET / HTTP/1.0") reply(fd, "200 OK", "text/html; charset=utf-8", monitor_page);
    else if (first == "GET /snapshot HTTP/1.1" || first == "GET /snapshot HTTP/1.0") reply(fd, "200 OK", "application/json", snapshot());
    else reply(fd, "404 Not Found", "text/plain", "Not found\n");
  }
  void loop() noexcept {
    while (running.load()) {
      pollfd pfd{listener, POLLIN, 0};
      if (::poll(&pfd, 1, 200) <= 0 || !(pfd.revents & POLLIN)) continue;
      sockaddr_in peer{}; socklen_t len = sizeof(peer);
      int fd = ::accept(listener, reinterpret_cast<sockaddr*>(&peer), &len);
      if (fd >= 0) { try { serve(fd, peer); } catch (...) {} ::close(fd); }
    }
  }
  void start() {
    listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0) throw std::runtime_error("Cannot create browser monitor socket");
    int yes = 1; setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{}; addr.sin_family = AF_INET; addr.sin_port = htons(config.monitor_port);
    if (inet_pton(AF_INET, config.monitor_bind.c_str(), &addr.sin_addr) != 1 ||
        ::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(listener, 16) != 0) {
      ::close(listener); listener = -1; throw std::runtime_error("Cannot bind browser monitor");
    }
    running.store(true);
    try { worker = std::thread([this]{ loop(); }); }
    catch (...) { running.store(false); ::close(listener); listener = -1; throw; }
  }
  void stop() {
    running.store(false);
    if (worker.joinable()) worker.join();
    if (listener >= 0) { ::close(listener); listener = -1; }
  }
};
BrowserMonitor::BrowserMonitor(const Config& c, RigControlAdapter* r, ApiServer* a) : impl_(std::make_unique<Impl>(c, r, a)) {}
BrowserMonitor::~BrowserMonitor() = default;
void BrowserMonitor::start() { impl_->start(); }
void BrowserMonitor::stop() { impl_->stop(); }
void BrowserMonitor::log(const std::string& line) noexcept {
  try { std::unique_lock lock(impl_->mutex, std::try_to_lock); if (!lock) return;
    if (impl_->pending_logs.size() >= 300) impl_->pending_logs.pop_front();
    impl_->pending_logs.push_back(line);
  } catch (...) {}
}
void BrowserMonitor::tx_event(const std::string& line) noexcept {
  try { std::unique_lock lock(impl_->mutex, std::try_to_lock); if (!lock) return;
    if (impl_->pending_tx.size() >= 256) impl_->pending_tx.pop_front();
    impl_->pending_tx.push_back(utc_timestamp(utc_milliseconds()) + " " + line);
  } catch (...) {}
}
void BrowserMonitor::publish(const js8core::events::Variant& event) noexcept {
  try { std::unique_lock lock(impl_->mutex, std::try_to_lock); if (!lock) return;
    if (auto* s = std::get_if<js8core::events::Spectrum>(&event)) { impl_->spectrum = *s; ++impl_->spectrum_sequence; }
    else if (auto* f = std::get_if<js8core::events::Decoded>(&event)) {
      if (impl_->frames.size() >= 256) impl_->frames.pop_front();
      impl_->frames.emplace_back(*f, utc_milliseconds());
    } else if (auto* f = std::get_if<js8core::events::Js880Decoded>(&event)) {
      if (impl_->frames.size() >= 256) impl_->frames.pop_front();
      impl_->frames.emplace_back(*f, utc_milliseconds());
    }
  } catch (...) {}
}
}
