#include "js8modem/api_server.hpp"
#include "js8modem/receive_events.hpp"
#include "js8modem/directed_assembler.hpp"

#include <arpa/inet.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <poll.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>
#include <variant>

namespace js8modem {
namespace {
using json = nlohmann::json;
const std::set<std::string> topics = {"RX.FRAME", "RX.ACTIVITY", "RX.SPOT", "RX.DIRECTED", "RX.INCOMPLETE", "RX.BUFFER"};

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
  std::atomic<bool> active{false}, engine_running{false};
  std::atomic<std::uint64_t> frames{0}, dropped{0}, clients_count{0}, accepted{0};
  std::mutex queue_mutex;
  using Frame = std::variant<js8core::events::Decoded, js8core::events::Js880Decoded>;
  std::deque<std::pair<Frame, std::int64_t>> pending;
  DirectedAssembler assembler;
  std::vector<Client> clients;
  std::chrono::steady_clock::time_point started;

  Impl(const Config& c, Logger& l) : config(c), logger(l), assembler(c) {}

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
          error("authentication_failed", "Invalid credentials"); return;
        }
        c.authenticated = true;
        enqueue(c, envelope("RESPONSE", id, {{"authenticated", true}})); return;
      }
      if (!c.authenticated) { error("authentication_required", "Authenticate first"); return; }
      if (type == "PING") {
        enqueue(c, envelope("RESPONSE", id, {{"pong", true}}));
      } else if (type == "MODEM.GET_CAPABILITIES") {
        enqueue(c, envelope("RESPONSE", id, {
          {"api_versions", {1}}, {"events", topics},
          {"requests", {"AUTH", "PING", "SUBSCRIBE", "UNSUBSCRIBE", "MODEM.GET_CAPABILITIES", "MODEM.GET_STATUS"}},
          {"directed_assembly", true}, {"transmission", false}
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
        }));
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
    for (const auto& [type, payload] : events) {
      const auto message = envelope(type, nullptr, payload);
      for (auto& c : clients)
        if (c.authenticated && c.subscriptions.contains(type)) enqueue(c, message);
    }
  }

  void distribute() {
    decltype(pending) batch;
    {
      std::lock_guard lock(queue_mutex);
      batch.swap(pending);
    }
    for (const auto& [frame, observed] : batch) {
      std::visit([&](const auto& f) {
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
  try { s.worker = std::thread([&s] { s.run(); }); }
  catch (...) { s.active.store(false); close_fd(s.wake); close_fd(s.listener); throw; }
  s.logger.write(LogLevel::Info, "TCP API listening on " + s.config.api_bind + ":" + std::to_string(s.port));
}

void ApiServer::stop() {
  auto& s = *impl_;
  s.active.store(false);
  s.notify();
  if (s.worker.joinable()) s.worker.join();
  close_fd(s.listener);
  close_fd(s.wake);
}

void ApiServer::set_engine_running(bool running) { impl_->engine_running.store(running); }
bool ApiServer::running() const { return impl_->active.load(); }
int ApiServer::bound_port() const { return impl_->port; }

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
