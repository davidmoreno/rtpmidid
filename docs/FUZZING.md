# Fuzzing rtpmidid

This project uses coverage-guided Clang/libFuzzer targets, deterministic
mutation tests in the regular ctest suite, and sanitizer-instrumented
regression builds. The techniques follow the usual guidance from
[Wikipedia's Fuzzing article](https://en.wikipedia.org/wiki/Fuzzing),
[OSS-Fuzz's ideal integration guide](https://google.github.io/oss-fuzz/advanced-topics/ideal-integration/),
[Chromium's Efficient Fuzzing Guide](https://chromium.googlesource.com/chromium/src/+/refs/heads/main/testing/libfuzzer/efficient_fuzzing.md),
the [libFuzzer documentation](https://llvm.org/docs/LibFuzzer.html),
[AFL++ Fuzzing in Depth](https://aflplus.plus/docs/fuzzing_in_depth/) and
[The Fuzzing Book](https://www.fuzzingbook.org/).

## 1. Coverage-guided libFuzzer targets (`ENABLE_LIBFUZZER=ON`)

Coverage-guided grey-box fuzzing is the highest-value technique for parsers.
The Clang/libFuzzer targets are built with ASan + UBSan and SanitizerCoverage
(including `trace-cmp`; add `-use_value_profile=1` to guide on compare
operands):

- `fuzz_rtppeer_midi` — incoming RTP-MIDI packets and recovery journals
  through `rtppeer_t::data_ready(MIDI_PORT)`
- `fuzz_rtppeer_control` — Apple session control packets
  (`IN`/`OK`/`NO`/`BY`/`CK`/`RS`) through `CONTROL_PORT`
- `fuzz_session` — **stateful/protocol-aware** scripted session on one
  `rtppeer_t`: connect with `IN` on both ports, then mix chosen-SSRC MIDI,
  good/bad journals, `CK`/`BY`, duplicate `IN` with a new SSRC,
  `reset_session()`/`reset()` and raw control packets. Seed scripts include
  bad-SSRC and malformed-journal cases.
- `fuzz_journal` — recovery journal codec and receiver state machine
- `fuzz_packet` — packet helper API and string/buffer readers

Seed corpora live in `tests/fuzz_corpus/<target>/` (valid and malformed packets
from the unit tests). The protocol dictionary is `tests/fuzz_rtpmidi.dict`.

The simple way is one command — it configures and builds the Clang targets,
then runs all four targets on a fresh copy of the seed corpus with the
dictionary and value profiling, for 30 seconds per target across all CPU cores:

```sh
make fuzz-libfuzzer
# shorter/longer runs:
make fuzz-libfuzzer LIBFUZZER_SECONDS=300
make fuzz-libfuzzer LIBFUZZER_SECONDS=10 LIBFUZZER_JOBS=4
make fuzz-libfuzzer LIBFUZZER_SECONDS=600 LIBFUZZER_ARGS="-seed=1234"
```

Output is intentionally short: each target prints one `OK`/`FAILED` line. All
libFuzzer output stays in `build-libfuzzer/logs/<target>.log`, crash artifacts
in `build-libfuzzer/artifacts/`, and grown corpora in
`build-libfuzzer/corpus/`; the seed corpus in `tests/fuzz_corpus/` is never
modified. If a target crashes, its artifacts and the last lines of its log are
printed before `make` stops.

For a single target with manual options (e.g. corpus minimization):

```sh
make build-libfuzzer
cp -r tests/fuzz_corpus /tmp/fuzz-corpus
LD_LIBRARY_PATH=$PWD/build-libfuzzer/lib \
  ./build-libfuzzer/fuzz_rtppeer_midi \
  -dict=tests/fuzz_rtpmidi.dict -use_value_profile=1 -max_len=4096 \
  -jobs=$(nproc) -workers=$(nproc) /tmp/fuzz-corpus/rtppeer_midi

mkdir /tmp/fuzz-corpus-min
LD_LIBRARY_PATH=$PWD/build-libfuzzer/lib \
  ./build-libfuzzer/fuzz_rtppeer_midi -merge=1 \
  /tmp/fuzz-corpus-min /tmp/fuzz-corpus/rtppeer_midi
```

CI runs a basic smoke mode on every push/PR (`make fuzz-libfuzzer
LIBFUZZER_SECONDS=5` in the `libfuzzer` job).

libFuzzer reports crashes/sanitizer failures with `crash-<sha1>` files in the
artifact directory, and writes the core dump according to the kernel
`core_pattern`/`ulimit -c`. For local file core dumps: `ulimit -c unlimited`
(or run under `gdb`/`coredumpctl`).

## 2. Deterministic mutation tests and long campaigns

The normal ctest run executes `tests/test_fuzz.cpp`: deterministic mutation
tests over the RTP-MIDI, Apple control, packet helper and journal decoders,
resource-limit regressions, and the seed-corpus/journal/SysEx/peer-table/playout
checks in both journaling builds. It needs no Clang or sanitizer support.

For long campaigns, use the coverage-guided targets through `make fuzz`
(an alias for `make fuzz-libfuzzer`), with a longer time budget:

```sh
make fuzz LIBFUZZER_SECONDS=3600 LIBFUZZER_JOBS=8
```

libFuzzer already forks parallel workers, detects crashes and hangs, writes
crash artifacts (`crash-*`, `timeout-*`), and enforces `-rss_limit_mb`. The
stateless targets reset state per input; `fuzz_session` adds
connection/protocol awareness for the cross-packet checks (stale SSRC, journal
repair after sequence gaps, reconnect/reset).

## Sanitizer regression testing

Run the whole suite with ASan (or UBSan) as part of regression testing:

```sh
RTPMIDID_VERSION=dev cmake -S . -B /tmp/rtpmidid-asan \
  -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON -DENABLE_PCH=OFF \
  -DCMAKE_CXX_FLAGS="-fsanitize=address -fno-omit-frame-pointer"
cmake --build /tmp/rtpmidid-asan -j
ASAN_OPTIONS=detect_leaks=0 ctest --test-dir /tmp/rtpmidid-asan --output-on-failure
```

## Bugs found by fuzzing / hardening

Confirmed by fuzzing runs:

- **Heap-buffer-overflow in `packet_command_ck_t::to_string()`** — a mutated
  28-byte command packet made the `CK` formatter call `packet_t::get_uint64()`
  past the end of the packet (ASan report in `test_fuzz_packet_codec`). Fixed
  by bounds-checking all `packet_t` integer getters and the packet helper
  formatters; covered by `fuzz_packet` and `test_fuzz_packet_codec`.
- **UBSan invalid enum value in the fuzz harness** — the first libFuzzer run
  caught `logger_level_t(100)` used to silence logs (undefined behaviour in
  `logger.hpp`). Replaced with the proper `logger2.disable()` API; targets now
  run clean under ASan+UBSan.

Hardening issues found while writing the fuzz targets and now covered by the
fuzzer corpus/regression tests (not always observed by a crash before fixing):

- Out-of-bounds reads on packets shorter than a command/RTP header in
  `rtpserver_t::find_peer_by_packet()` and packet helper formatters.
- `io_bytes_reader::read_str0()` read past the end on unterminated names;
  `write_str0()` had an off-by-one capacity check.
- SysEx length scanning and MIDI-list delta/length parsing could walk past the
  packet section or leave `remaining` negative.
- Unbounded network-driven allocations: SysEx reassembly, server peer table,
  control-socket clients, mDNS announcements/peers/endpoints, playout sample
  windows and pending deadline sets.
- `packet_command_in_ok_t::get_name()` / `get_size_to_send()` relied on
  `strlen`/unbounded scan of attacker-controlled data.

After these fixes, a 5-second-per-target libFuzzer run with 4 workers and ASan+
UBSan found no new crashes. Longer campaigns are still valuable, especially on
weak-SSRC-bypass paths and journal chapter combinations.

## Techniques not yet integrated here

- AFL++ CmpLog/redqueen, LAF-INTEL, MOpt and custom power schedules. The
  libFuzzer targets are ordinary `LLVMFuzzerTestOneInput` functions, so they
  can be used with AFL++/Radamsa as well.
- MemorySanitizer (needs an MSan-instrumented libc++; not practical on all
  distros) and long-running coverage collection in CI.
- Differential fuzzing against another RTP-MIDI implementation.
