#include "js8modem/hardware.hpp"

#include <nlohmann/json.hpp>
#include <cerrno>
#include <csignal>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace js8modem {
namespace {
using json = nlohmann::json;
constexpr int channel = STDIN_FILENO;

json receive_packet(int fd) {
  char buffer[65536];
  const auto size = recv(fd, buffer, sizeof(buffer), MSG_TRUNC);
  if (size <= 0 || size > static_cast<ssize_t>(sizeof(buffer)))
    throw std::runtime_error("Rig helper disconnected or packet oversized");
  return json::parse(buffer, buffer + size);
}

void send_packet(int fd, const json& message) {
  const auto bytes = message.dump();
  if (send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL | MSG_DONTWAIT) !=
      static_cast<ssize_t>(bytes.size()))
    throw std::runtime_error("Rig helper send failed");
}

// Hamlib's serial timeout does not bound TCP connect. One persistent child
// owns the network handle. Reap it before any replacement can issue commands.
class NetworkRig final : public RigDevice {
 public:
  explicit NetworkRig(const Config& config) : timeout_(config.rig_network_timeout_ms),
      settings_({{"port", config.rig_port}, {"baud", config.rig_baud}, {"options", config.rig_options}}) {}
  ~NetworkRig() override { close(); }

  void open() override {
    close();
    close_error_ = 0;
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
      throw RigFailure("rig socketpair", errno);
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
      err = posix_spawn_file_actions_adddup2(&actions, pair[1], channel);
      if (!err) err = posix_spawn_file_actions_addclosefrom_np(&actions, 3);
      char executable[] = "/proc/self/exe", flag[] = "--network-rig-helper";
      char* args[] = {executable, flag, nullptr};
      pid_t child;
      if (!err) err = posix_spawn(&child, executable, &actions, nullptr, args, environ);
      if (!err) pid_ = child;
      posix_spawn_file_actions_destroy(&actions);
    }
    ::close(pair[1]);
    if (err) {
      ::close(pair[0]);
      throw RigFailure("spawn rig helper", err);
    }
    fd_ = pair[0];
    call("open", settings_);
  }

  void close() noexcept override {
    if (fd_ == -1) return;
    try { close_error_ = call("close").get<int>(); }
    catch (const RigFailure& e) { close_error_ = e.code; }
    catch (...) { close_error_ = EIO; }
    reap();
  }
  int close_error() const noexcept override { return close_error_; }
  void set_ptt(bool on) override { call("set PTT", on); }
  void set_frequency(js8core::FrequencyHz hz) override { call("set frequency", hz); }
  void set_mode(js8core::Mode mode) override { call("set mode", mode); }
  bool read_ptt() override { return call("read PTT").get<bool>(); }
  js8core::RigState read() override {
    const auto data = call("read rig");
    js8core::RigState state;
    state.online = true;
    state.rx_frequency = state.tx_frequency = data.at("hz");
    state.mode = data.at("mode").get<js8core::Mode>();
    state.ptt = data.at("ptt");
    return state;
  }

 private:
  void reap() noexcept {
    if (fd_ == -1) return;
    ::close(fd_);
    fd_ = -1;
    kill(pid_, SIGKILL);
    while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
    pid_ = -1;
  }

  json call(const char* op, const json& arg = nullptr) {
    if (fd_ < 0) throw RigFailure(op, ENOTCONN);
    json response;
    try {
      send_packet(fd_, {{"op", op}, {"arg", arg}});
      const auto deadline = capture_clock_ms() + timeout_;
      pollfd p{fd_, POLLIN, 0};
      for (;;) {
        const auto remaining = deadline - capture_clock_ms();
        const int result = remaining > 0 ? poll(&p, 1, static_cast<int>(remaining)) : 0;
        if (result > 0) break;
        if (result < 0 && errno == EINTR) continue;
        throw RigFailure(op, result == 0 ? ETIMEDOUT : errno);
      }
      response = receive_packet(fd_);
    } catch (...) {
      reap();
      throw;
    }
    if (response.contains("error"))
      throw RigFailure(response.at("error"), response.at("code"), response.at("transient"));
    return response.at("result");
  }

  int timeout_;
  json settings_;
  pid_t pid_ = -1;
  int fd_ = -1, close_error_ = 0;
};
}  // namespace

std::unique_ptr<RigDevice> make_network_rig(const Config& config) {
  return std::make_unique<NetworkRig>(config);
}

int network_rig_helper() {
  // systemd sends these to the entire service. The parent owns safe unkey
  // and shutdown. Parent death closes the private socket.
  std::signal(SIGTERM, SIG_IGN);
  std::signal(SIGINT, SIG_IGN);
  std::unique_ptr<RigDevice> device;
  bool keyed = false;
  try {
    for (;;) {
      const auto request = receive_packet(channel);
      const auto& op = request.at("op");
      const auto& arg = request.at("arg");
      json result;
      try {
        if (op == "open" && !device) {
          Config config;
          config.rig_model = 2;
          config.rig_port = arg.at("port").get<std::string>();
          config.rig_baud = arg.at("baud");
          arg.at("options").get_to(config.rig_options);
          device = make_hamlib_device(config);
          device->open();
        } else if (!device) return 1;
        else if (op == "close") {
          device->close();
          send_packet(channel, {{"result", device->close_error()}});
          return 0;
        } else if (op == "read rig") {
          const auto state = device->read();
          result = {{"hz", state.rx_frequency}, {"mode", state.mode}, {"ptt", state.ptt}};
        } else if (op == "read PTT") result = device->read_ptt();
        else if (op == "set frequency") device->set_frequency(arg.get<js8core::FrequencyHz>());
        else if (op == "set mode") device->set_mode(arg.get<js8core::Mode>());
        else if (op == "set PTT") {
          if (arg.get<bool>()) keyed = true;
          device->set_ptt(arg.get<bool>());
          keyed = arg.get<bool>();
        } else return 1;
        send_packet(channel, {{"result", result}});
      } catch (const RigFailure& e) {
        send_packet(channel, {{"error", e.what()}, {"code", e.code}, {"transient", e.transient}});
      } catch (const std::exception& e) {
        send_packet(channel, {{"error", e.what()}, {"code", 0}, {"transient", false}});
      }
    }
  } catch (...) {
    if (device && keyed) {
      try { device->set_ptt(false); } catch (...) {}
    }
    return 1;
  }
}
}  // namespace js8modem
