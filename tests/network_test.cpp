#include "js8modem/hardware.hpp"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <string_view>

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--network-rig-helper")
    return js8modem::network_rig_helper();
  // Complete TCP handshakes but never answer a single Hamlib request.
  const int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof(addr);
  if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), len) ||
      getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &len) || listen(listener, 4))
    throw std::runtime_error("loopback setup failed");
  js8modem::Config config;
  config.rig_port = "127.0.0.1:" + std::to_string(ntohs(addr.sin_port));
  config.rig_network_timeout_ms = 500;
  auto rig = js8modem::make_network_rig(config);
  for (int i = 0; i < 2; ++i) {
    const auto start = js8modem::capture_clock_ms();
    try {
      rig->open();
      throw std::runtime_error("unresponsive endpoint opened");
    } catch (const js8modem::RigFailure& e) {
      if (e.code != ETIMEDOUT) throw;
    }
    rig->close();
    const auto elapsed = js8modem::capture_clock_ms() - start;
    if (elapsed < 490 || elapsed > 2500) throw std::runtime_error("network deadline");
    if (waitpid(-1, nullptr, WNOHANG) != -1 || errno != ECHILD)
      throw std::runtime_error("helper was not reaped");
  }
  close(listener);
}
