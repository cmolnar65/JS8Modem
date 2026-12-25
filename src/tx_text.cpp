#include "js8modem/tx_text.hpp"
#include <js8core/protocol/jsc.hpp>
#include <js8core/protocol/varicode.hpp>
#include <stdexcept>

namespace js8modem {
namespace vc = js8core::protocol::varicode;
namespace jsc = js8core::protocol::jsc;

std::string normalize_tx_text(const std::string& input) {
  std::string text;
  text.reserve(input.size());
  for (unsigned char c : input) {
    if (c < 32 || c > 126) throw std::invalid_argument("unsupported_character");
    text.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : static_cast<char>(c));
  }
  // The compressor can skip unsupported symbols. Require a lossless round trip.
  jsc::Codeword bits;
  std::size_t consumed = 0;
  for (const auto& part : jsc::compress(text)) {
    bits.insert(bits.end(), part.first.begin(), part.first.end());
    consumed += part.second;
  }
  if (consumed != text.size() || jsc::decompress(bits) != text)
    throw std::invalid_argument("unsupported_character");
  return text;
}

std::vector<std::pair<std::string, int>> build_tx_frames(
    const std::string& mycall, const std::string& grid, const std::string& selected,
    const std::string& text, bool identify, bool data, int mode) {
  vc::MessageInfo info;
  auto frames = vc::build_message_frames(mycall, grid, selected, text, identify, data, mode, &info);
  if (frames.empty()) throw std::runtime_error("message_cannot_be_encoded");
  std::string decoded;
  std::size_t data_frames = 0;
  for (const auto& [packed, flags] : frames) {
    const auto part = (flags & 4) ? vc::unpack_fast_data_message(packed) : vc::unpack_data_message(packed);
    if (!part.empty() || (flags & 4)) ++data_frames;
    decoded += part;
  }

  // Mirror only the documented address preprocessing to find the body. Compare
  // it to the actual unpacked frames, including any generated checksum.
  std::string line = text;
  if (line.starts_with(mycall + ":") || line.starts_with(mycall + " "))
    line = vc::lstrip(line.substr(mycall.size() + 1));
  if (!selected.empty() && !line.starts_with(selected) && !line.starts_with("`") && !data) {
    const auto sep = line.find_first_of(" :");
    const auto token = line.substr(0, sep);
    bool compound = false;
    if (!line.starts_with("@ALLCALL") && !line.starts_with("CQ") && !line.starts_with("HB") &&
        !(vc::is_valid_callsign(token, &compound) && token.size() > 3))
      line = selected + (line.starts_with(" ") ? "" : " ") + line;
  }
  if (data) {
    if (decoded != text) throw std::runtime_error("message_cannot_be_encoded_losslessly");
  } else if (!info.dir_cmd.empty()) {
    std::string to, cmd, number; bool compound = false; int length = 0;
    vc::pack_directed_message(line, mycall, &to, &compound, &cmd, &number, &length);
    if (length <= 0 || cmd != info.dir_cmd || to != info.dir_to)
      throw std::runtime_error("message_cannot_be_encoded_losslessly");
    line = line.substr(static_cast<std::size_t>(length));
    const bool buffered = vc::is_command_buffered(cmd) ||
        (cmd.find(' ') != std::string::npos && vc::is_command_allowed(cmd));
    if (buffered && !line.empty()) {
      line = vc::lstrip(line);
      const bool aprs = to == "@APRSIS" && (cmd == " MSG" || cmd == " MSG TO:");
      const int checksum = aprs ? 0 : vc::is_command_checksummed(cmd);
      if (checksum == 16) line += " " + vc::checksum16(line);
      if (checksum == 32) line += " " + vc::checksum32(line);
    }
    if (decoded != line) throw std::runtime_error("message_cannot_be_encoded_losslessly");
  } else if (data_frames == frames.size()) {
    if (identify && selected.empty() && line.find(mycall) == std::string::npos)
      line = mycall + ": " + line;
    if (decoded != line) throw std::runtime_error("message_cannot_be_encoded_losslessly");
  }
  return frames;
}
}
