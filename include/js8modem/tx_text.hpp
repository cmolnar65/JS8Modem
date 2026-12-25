#pragma once
#include <string>
#include <utility>
#include <vector>

namespace js8modem {
// ASCII JS8 text is normalized before JS8Core sees either text or addresses.
// Throws invalid_argument for characters the supported encoder cannot represent.
std::string normalize_tx_text(const std::string& text);

// Build the exact frames used by the TX worker and check their decoded data.
std::vector<std::pair<std::string, int>> build_tx_frames(
    const std::string& mycall, const std::string& grid, const std::string& selected,
    const std::string& text, bool identify, bool data, int mode);
}
