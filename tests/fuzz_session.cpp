// Stateful, protocol-aware libFuzzer target: a byte script drives a whole
// RTP-MIDI session through connect / data / bad-SSRC / journal / reconnect
// sequences on one rtppeer_t.
#include <cstdint>
#include <cstring>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/rtppeer.hpp>
#include <string>
#include <vector>

using namespace rtpmidid;

namespace {
constexpr uint32_t kDefaultInitiator = 0x11223344;
constexpr uint32_t kDefaultSsrc = 0x12345678;

rtppeer_t &session_peer() {
  static rtppeer_t peer("fuzz-session");
  static bool init = [] {
    logger2.disable();
    return true;
  }();
  (void)init;
  return peer;
}

void put_u16(std::vector<uint8_t> &out, uint16_t v) {
  out.push_back(uint8_t(v >> 8));
  out.push_back(uint8_t(v));
}
void put_u32(std::vector<uint8_t> &out, uint32_t v) {
  out.push_back(uint8_t(v >> 24));
  out.push_back(uint8_t(v >> 16));
  out.push_back(uint8_t(v >> 8));
  out.push_back(uint8_t(v));
}
uint32_t read_be32(const uint8_t *data, size_t size, size_t offset,
                   uint32_t def) {
  if (offset + 4 > size) {
    return def;
  }
  return (uint32_t(data[offset]) << 24) | (uint32_t(data[offset + 1]) << 16) |
         (uint32_t(data[offset + 2]) << 8) | uint32_t(data[offset + 3]);
}

std::vector<uint8_t> make_in_packet(const uint8_t *payload, size_t len,
                                    rtppeer_t::port_e port) {
  (void)port;
  uint32_t initiator = read_be32(payload, len, 0, kDefaultInitiator);
  uint32_t ssrc = read_be32(payload, len, 4, kDefaultSsrc);
  std::string name = "fuzz";
  if (len > 8) {
    name.assign(reinterpret_cast<const char *>(payload + 8), len - 8);
    auto nul = name.find('\0');
    if (nul != std::string::npos) {
      name.resize(nul);
    }
  }
  std::vector<uint8_t> packet;
  put_u16(packet, 0xFFFF);
  packet.push_back('I');
  packet.push_back('N');
  put_u32(packet, 2);
  put_u32(packet, initiator);
  put_u32(packet, ssrc);
  packet.insert(packet.end(), name.begin(), name.end());
  packet.push_back(0);
  return packet;
}

void feed_packet(rtppeer_t &peer, std::vector<uint8_t> &packet,
                 rtppeer_t::port_e port) {
  try {
    io_bytes_reader reader(packet.data(), packet.size());
    peer.data_ready(std::move(reader), port);
  } catch (const std::exception &) {
    // Malformed input is expected to be rejected.
  }
}
} // namespace

// Script frame format: 1 byte opcode, 2 byte big-endian payload length,
// payload.
//  0 = IN on CONTROL port (payload: initiator[4], ssrc[4], name...)
//  1 = IN on MIDI port    (same payload)
//  2 = raw RTP-MIDI packet on MIDI port
//  3 = raw control packet on CONTROL port
//  4 = peer.reset_session()
//  5 = peer.reset()
//  6 = connect both ports (one IN on CONTROL and one on MIDI)
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  auto &peer = session_peer();
  peer.reset();

  size_t pos = 0;
  unsigned steps = 0;
  while (pos + 3 <= size && steps++ < 128) {
    const uint8_t opcode = data[pos++];
    const uint16_t len = uint16_t((uint16_t(data[pos]) << 8) | data[pos + 1]);
    pos += 2;
    if (size_t(len) > size - pos) {
      break; // Truncated frame: ignore the tail.
    }
    const uint8_t *payload = data + pos;
    pos += len;
    switch (opcode) {
    case 0:
    case 1:
    case 6: {
      auto packet = make_in_packet(payload, len,
                                   opcode == 1 ? rtppeer_t::MIDI_PORT
                                               : rtppeer_t::CONTROL_PORT);
      if (opcode == 0 || opcode == 6) {
        feed_packet(peer, packet, rtppeer_t::CONTROL_PORT);
      }
      if (opcode == 1 || opcode == 6) {
        feed_packet(peer, packet, rtppeer_t::MIDI_PORT);
      }
      break;
    }
    case 2: {
      std::vector<uint8_t> packet(payload, payload + len);
      feed_packet(peer, packet, rtppeer_t::MIDI_PORT);
      break;
    }
    case 3: {
      std::vector<uint8_t> packet(payload, payload + len);
      feed_packet(peer, packet, rtppeer_t::CONTROL_PORT);
      break;
    }
    case 4:
      peer.reset_session();
      break;
    case 5:
      peer.reset();
      break;
    default:
      break;
    }
    if (peer.sysex.size() > peer.max_sysex_bytes) {
      __builtin_trap();
    }
  }
  return 0;
}
