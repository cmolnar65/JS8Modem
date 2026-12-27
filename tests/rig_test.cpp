#include "js8modem/hardware.hpp"

#include <atomic>
#include <algorithm>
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
  int opens = 0, reads = 0, failures = 0, temporary = 0, cleanup_code = 0;
  bool stuck = false, opened = false;
  std::vector<std::int64_t> attempts;
  bool fail_open = true, fail_read = false, delay_key_confirmation = false;
  std::vector<bool> keys;
};
class FakeRig final : public js8modem::RigDevice {
 public:
  explicit FakeRig(Simulation& sim) : sim_(sim) {}
  void open() override {
    std::lock_guard lock(sim_.mutex);
    ++sim_.opens;
    sim_.attempts.push_back(js8modem::capture_clock_ms());
    if (sim_.failures > 0) {
      --sim_.failures;
      throw js8modem::RigFailure("open rig", -6);
    }
    if (std::exchange(sim_.fail_open, false)) throw std::runtime_error("simulated open failure");
    sim_.opened = true;
  }
  void close() noexcept override { std::lock_guard lock(sim_.mutex); sim_.opened = false; }
  int close_error() const noexcept override { return sim_.cleanup_code; }
  js8core::RigState read() override {
    std::lock_guard lock(sim_.mutex);
    ++sim_.reads;
    if (sim_.temporary > 0) {
      --sim_.temporary;
      throw js8modem::RigFailure("read mode", -5, true);
    }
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
    if (!sim_.opened) std::terminate();
    if ((!on && !sim_.stuck) || (on && !sim_.delay_key_confirmation)) sim_.state.ptt = on;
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

  Simulation outage;
  outage.fail_open = false;
  outage.failures = 6;
  outage.cleanup_code = -6;
  auto recovering = js8modem::make_rig_control(std::make_unique<FakeRig>(outage), 15, 20,
                                               logger, {}, 0, 80);
  recovering->start({}, {});
  await([&] { return recovering->health().state == "prolonged_outage"; });
  auto health = recovering->health();
  if (health.attempts != 6 || health.cleanup_errors != 6 || health.error_code != -6 ||
      health.online || !health.retry_at) throw std::runtime_error("outage diagnostics");
  recovering->apply(key, 1);
  await([&] { return recovering->health().online; });
  {
    std::lock_guard lock(outage.mutex);
    if (!outage.keys.empty() || outage.opens != 7) throw std::runtime_error("offline key replay");
    for (int i = 1; i <= 6; ++i)
      if (outage.attempts[i] - outage.attempts[i-1] < std::min(80, 20 << (i-1)) - 1)
        throw std::runtime_error("backoff too short");
    outage.temporary = 1;
  }
  await([&] { auto h = recovering->health(); return h.online && h.transient_reads == 1; });
  if (recovering->health().attempts != 7) throw std::runtime_error("transient caused churn");
  recovering->apply(key, 2);
  await([&] { return recovering->snapshot().ptt; });
  {
    std::lock_guard lock(outage.mutex);
    outage.stuck = true;
    outage.failures = 1;
  }
  recovering->apply(unkey, 3);
  await([&] { auto h = recovering->health(); return h.release_pending && h.attempts >= 8; });
  {
    std::lock_guard lock(outage.mutex);
    outage.stuck = false;
  }
  await([&] { auto h = recovering->health(); return h.online && !h.release_pending && !h.ptt; });
  recovering->stop();
  if (recovering->health().state != "stopped") throw std::runtime_error("shutdown diagnostics");
}
