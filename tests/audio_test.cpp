#include "js8modem/hardware.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;
namespace {
template<class Predicate> void await(Predicate predicate) {
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  while (!predicate()) {
    if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("Audio simulation timed out");
    std::this_thread::sleep_for(2ms);
  }
}
}
int main() {
  js8modem::Config config;
  config.audio_input_device = config.audio_output_device = "null";
  config.reconnect_ms = 30;
  js8modem::Logger logger(js8modem::LogLevel::Error);
  js8core::AudioStreamParams params{{48000, 1, js8core::SampleType::Int16}, 960};
  std::atomic<int> captures{0}, plays{0}, errors{0};
  auto capture_ready = std::make_shared<std::atomic<bool>>(false);
  auto input = js8modem::make_alsa_input(config, logger, capture_ready);
  auto output = js8modem::make_alsa_output(config, logger);
  auto error = [&](std::string_view) { ++errors; };
  if (!input->start(params, [&](const auto& b) {
        if (b.data.empty() || b.captured_at > js8core::SteadyClock::now()) ++errors;
        ++captures;
        std::this_thread::sleep_for(1ms);
      }, error)) throw std::runtime_error("Null capture failed");
  if (!output->start(params, [&](auto& b) {
        std::memset(b.data.data(), 0, b.data.size());
        ++plays;
        std::this_thread::sleep_for(1ms);
        return b.data.size();
      }, error)) throw std::runtime_error("Null playback failed");
  await([&] { return captures >= 3 && plays >= 3 && capture_ready->load(); });
  input->stop();
  if (capture_ready->load()) throw std::runtime_error("Capture readiness remained set after stop");
  output->stop();
  if (errors) throw std::runtime_error("Audio callback error");
  config.audio_output_device = "missing_test_pcm";
  output = js8modem::make_alsa_output(config, logger);
  if (output->start(params, [](auto& b) { return b.data.size(); }, error) || errors != 1)
    throw std::runtime_error("Missing playback device was not rejected");
}
