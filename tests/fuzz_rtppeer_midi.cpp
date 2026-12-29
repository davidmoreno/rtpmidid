// Coverage-guided libFuzzer target for incoming RTP-MIDI packets.
#include <cstdint>
#include <cstring>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/rtppeer.hpp>

using namespace rtpmidid;

static rtppeer_t &peer() {
  static rtppeer_t p("fuzz-midi");
  static bool init = [] {
    // Silence parser warnings while fuzzing; sanitizers/libFuzzer report bugs.
    logger2.disable();
    return true;
  }();
  (void)init;
  return p;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  auto &p = peer();
  p.reset();
  // Mutated packets often carry a changed SSRC. Trust the packet's SSRC here so
  // the fuzzer reaches the MIDI/journal parsers instead of bouncing off the
  // stale-session filter.
  if (size >= 12 && (data[1] & 0x7F) == 0x61) {
    p.remote_ssrc = (uint32_t(data[8]) << 24) | (uint32_t(data[9]) << 16) |
                    (uint32_t(data[10]) << 8) | uint32_t(data[11]);
  }
  try {
    io_bytes_reader reader(const_cast<uint8_t *>(data), size);
    p.data_ready(std::move(reader), rtppeer_t::MIDI_PORT);
  } catch (const std::exception &) {
    // Malformed input is expected to be rejected.
  }
  if (p.sysex.size() > p.max_sysex_bytes) {
    __builtin_trap();
  }
  return 0;
}
