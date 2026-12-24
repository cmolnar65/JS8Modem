#include "js8modem/core_error.hpp"
#include <stdexcept>

int main() {
  using js8modem::is_recoverable_tx_error;
  if (!is_recoverable_tx_error("TX aborted: PTT missed two frame start deadlines") ||
      !is_recoverable_tx_error("TX aborted: PTT readiness lost during frame") ||
      is_recoverable_tx_error("TX output failed") ||
      is_recoverable_tx_error("ALSA playback failed: device lost"))
    throw std::runtime_error("Incorrect JS8Core error classification");
}
