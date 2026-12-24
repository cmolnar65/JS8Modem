#include "js8modem/hardware.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;
namespace {
struct Simulation {
  std::mutex mutex;
  js8core::RigState state{true, 14078000, 14078000, js8core::Mode::USB, js8core::Split::Off, false};
  int opens = 0, reads = 0;
  bool fail_open = true, fail_read = false, delay_key_confirmation = false;
  std::vector<bool> keys;
};
class FakeRig final : public js8modem::RigDevice {
 public:
  explicit FakeRig(Simulation& sim) : sim_(sim) {}
  void open() override {
    std::lock_guard lock(sim_.mutex);
    ++sim_.opens;
    if (std::exchange(sim_.fail_open, false)) throw std::runtime_error("simulated open failure");
  }
  void close() noexcept override {}
  js8core::RigState read() override {
    std::lock_guard lock(sim_.mutex);
    ++sim_.reads;
    if (std::exchange(sim_.fail_read, false)) throw std::runtime_error("simulated disconnect");
    return sim_.state;
  }
  void set_frequency(js8core::FrequencyHz frequency) override {
    std::lock_guard lock(sim_.mutex);
    sim_.state.rx_frequency = sim_.state.tx_frequency = frequency;
  }
  void set_mode(js8core::Mode mode) override {
    std::lock_guard lock(sim_.mutex);
    sim_.state.mode = mode;
  }
  void set_ptt(bool on) override {
    std::lock_guard lock(sim_.mutex);
    if (!on || !sim_.delay_key_confirmation) sim_.state.ptt = on;
    sim_.keys.push_back(on);
  }
 private:
  Simulation& sim_;
};

template<class Predicate> void await(Predicate predicate) {
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  while (!predicate()) {
    if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("Simulation timed out");
    std::this_thread::sleep_for(2ms);
  }
}
}  // namespace

int main() {
  Simulation sim;
  js8modem::Logger logger(js8modem::LogLevel::Error);
  auto ready = std::make_shared<std::atomic<bool>>(true);
  auto rig = js8modem::make_rig_control(std::make_unique<FakeRig>(sim), 20, 30, logger, ready);
  std::mutex state_mutex;
  js8core::RigState latest;
  auto snapshot = [&] { std::lock_guard lock(state_mutex); return latest; };
  rig->start([&](const auto& state) { std::lock_guard lock(state_mutex); latest = state; }, {});
  await([&] { return snapshot().online; });
  {
    std::lock_guard lock(sim.mutex);
    if (sim.opens != 2) throw std::runtime_error("Initial reconnect failed");
  }
  {
    std::lock_guard lock(sim.mutex);
    sim.state.rx_frequency = sim.state.tx_frequency = 14080000;
  }
  await([&] { return snapshot().rx_frequency == 14080000; });
  auto desired = snapshot();
  desired.rx_frequency = 7078000;
  desired.mode = js8core::Mode::DIG_U;
  desired.ptt = true;
  rig->apply(desired, 1);
  await([&] { auto s = snapshot(); return s.ptt && s.rx_frequency == 7078000 && s.mode == js8core::Mode::DIG_U; });
  {
    std::lock_guard lock(sim.mutex);
    sim.fail_read = true;
  }
  await([&] { std::lock_guard lock(sim.mutex); return sim.opens >= 3 && !sim.state.ptt; });
  await([&] { auto s = snapshot(); return s.online && !s.ptt; });
  desired = snapshot();
  desired.ptt = true;
  rig->apply(desired, 2);
  await([&] { return snapshot().ptt; });
  ready->store(false);
  await([&] { std::lock_guard lock(sim.mutex); return !sim.state.ptt; });
  ready->store(true);
  await([&] { return snapshot().online; });
  desired = snapshot();
  desired.ptt = true;
  rig->apply(desired, 3);
  await([&] { return snapshot().ptt; });
  desired = snapshot();
  desired.ptt = false;
  rig->apply(desired, 4);
  await([&] { return !snapshot().ptt; });
  {
    std::lock_guard lock(sim.mutex);
    sim.delay_key_confirmation = true;
  }
  desired.ptt = true;
  rig->apply(desired, 5);
  await([&] { std::lock_guard lock(sim.mutex); return sim.keys.size() == 7; });
  {
    std::lock_guard lock(sim.mutex);
    sim.state.ptt = true;
  }
  std::this_thread::sleep_for(100ms);
  if (snapshot().ptt) throw std::runtime_error("Delayed confirmation bypassed settle interval");
  await([&] { return snapshot().ptt; });
  rig->stop();
  {
    std::lock_guard lock(sim.mutex);
    if (sim.state.ptt || sim.keys != std::vector<bool>{true, false, true, false, true, false, true, false})
      throw std::runtime_error("PTT was not safely released");
  }
  // An unavailable capture device must not freeze status polling or allow a
  // cancelled request to key the rig when audio later becomes available.
  Simulation waiting;
  waiting.fail_open = false;
  auto capture = std::make_shared<std::atomic<bool>>(false);
  auto rig2 = js8modem::make_rig_control(std::make_unique<FakeRig>(waiting), 20, 30, logger, capture, 0);
  std::mutex second_mutex;
  js8core::RigState second;
  auto second_snapshot = [&] { std::lock_guard lock(second_mutex); return second; };
  rig2->start([&](const auto& state) { std::lock_guard lock(second_mutex); second = state; }, {});
  await([&] { return second_snapshot().online; });
  auto key = second_snapshot(); key.ptt = true;
  rig2->apply(key, 1);
  int reads_before;
  { std::lock_guard lock(waiting.mutex); reads_before = waiting.reads; }
  await([&] { std::lock_guard lock(waiting.mutex); return waiting.reads >= reads_before + 2; });
  auto unkey = key; unkey.ptt = false;
  rig2->apply(unkey, 2);
  std::this_thread::sleep_for(100ms);
  capture->store(true);
  std::this_thread::sleep_for(100ms);
  { std::lock_guard lock(waiting.mutex); if (!waiting.keys.empty()) throw std::runtime_error("Cancelled PTT keyed the rig"); }
  capture->store(false);
  rig2->apply(key, 3);
  std::this_thread::sleep_for(100ms);
  { std::lock_guard lock(waiting.mutex); if (!waiting.keys.empty()) throw std::runtime_error("PTT keyed without capture"); }
  capture->store(true);
  await([&] { return second_snapshot().ptt; });
  rig2->stop();
}
