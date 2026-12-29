// Coverage-guided libFuzzer target for the recovery journal decoder/receiver.
#include <cstdint>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/journal.hpp>
#include <rtpmidid/logger.hpp>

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
#if LIBRTPMIDID_ENABLE_JOURNALING
  try {
    io_bytes_reader reader(const_cast<uint8_t *>(data), size);
    auto message = journal_codec_t::read_journal(reader);
    if (message.channels.size() > 16) {
      __builtin_trap();
    }
    for (const auto &ch : message.channels) {
      if (ch.chapter_c.logs.size() > 128 ||
          ch.chapter_n.note_logs.size() > 128) {
        __builtin_trap();
      }
    }
  } catch (const std::exception &) {
  }

  recovery_journal_t receiver;
  signal_t<const io_bytes_reader &, local_time_t> out;
  auto connection = out.connect([](const io_bytes_reader &, local_time_t) {});
  receiver.observe(0);
  receiver.observe(2);
  try {
    io_bytes_reader reader(const_cast<uint8_t *>(data), size);
    receiver.parse_journal(reader,
                           (size && (data[0] & 1)) ? journal_loss_e::single
                                                   : journal_loss_e::multi,
                           100, out);
  } catch (const std::exception &) {
  }
#else
  (void)data;
  (void)size;
#endif
  return 0;
}
