// Coverage-guided libFuzzer target for packet helper codecs and string readers.
#include <cstdint>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/rtpmidipacket.hpp>

using namespace rtpmidid;

static void init_logger() {
  static bool init = [] {
    logger2.disable();
    return true;
  }();
  (void)init;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  init_logger();
  try {
    packet_t packet(const_cast<uint8_t *>(data), size);
    packet.get_packet_type();
    packet.to_string();
    packet_midi_t midi(const_cast<uint8_t *>(data), size);
    midi.to_string();
    midi.get_midi_events();
    packet_command_t command(const_cast<uint8_t *>(data), size);
    command.to_string();
    packet_command_in_ok_t inout(const_cast<uint8_t *>(data), size);
    inout.get_name();
    inout.get_size_to_send();
    packet_command_ck_t ck(const_cast<uint8_t *>(data), size);
    ck.to_string();
  } catch (const std::exception &) {
  }
  try {
    io_bytes_reader reader(const_cast<uint8_t *>(data), size);
    if (reader.remaining()) {
      reader.read_str0();
    }
    if (reader.remaining() >= 4) {
      reader.read_uint32();
    }
  } catch (const std::exception &) {
  }
  return 0;
}
