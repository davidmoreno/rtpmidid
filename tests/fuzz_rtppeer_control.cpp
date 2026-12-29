// Coverage-guided libFuzzer target for Apple session control packets.
#include <cstdint>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/rtppeer.hpp>

using namespace rtpmidid;

static rtppeer_t &peer() {
  static rtppeer_t p("fuzz-control");
  static bool init = [] {
    logger2.disable();
    return true;
  }();
  (void)init;
  return p;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  auto &p = peer();
  p.reset();
  try {
    io_bytes_reader reader(const_cast<uint8_t *>(data), size);
    p.data_ready(std::move(reader), rtppeer_t::CONTROL_PORT);
  } catch (const std::exception &) {
  }
  return 0;
}
