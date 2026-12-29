# Fuzzing rtpmidid

This project uses two complementary fuzzers plus sanitizer-instrumented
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
- `fuzz_journal` — recovery journal codec and receiver state machine
- `fuzz_packet` — packet helper API and string/buffer readers

Seed corpora live in `tests/fuzz_corpus/<target>/` (valid and malformed packets
from the unit tests). The protocol dictionary is `tests/fuzz_rtpmidi.dict`.

```sh
RTPMIDID_VERSION=dev cmake -S . -B build-libfuzzer \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang \
  -DENABLE_TESTS=OFF -DLIBS_ONLY=ON -DENABLE_LIBFUZZER=ON
cmake --build build-libfuzzer -j

# Run one target; use a COPY of the seed corpus because libFuzzer writes newly
# discovered interesting inputs into the first corpus directory.
cp -r tests/fuzz_corpus /tmp/fuzz-corpus
LD_LIBRARY_PATH=$PWD/build-libfuzzer/lib \
  ./build-libfuzzer/fuzz_rtppeer_midi \
  -dict=tests/fuzz_rtpmidi.dict \
  -use_value_profile=1 \
  -max_len=4096 \
  -jobs=$(nproc) -workers=$(nproc) \
  /tmp/fuzz-corpus/rtppeer_midi

# Minimize a grown corpus while preserving coverage:
mkdir /tmp/fuzz-corpus-min
LD_LIBRARY_PATH=$PWD/build-libfuzzer/lib \
  ./build-libfuzzer/fuzz_rtppeer_midi -merge=1 \
  /tmp/fuzz-corpus-min /tmp/fuzz-corpus/rtppeer_midi
```

libFuzzer reports crashes/sanitizer failures with `crash-<sha1>` files in the
artifact directory (`-artifact_prefix=...`), and writes the core dump according
to the kernel `core_pattern`/`ulimit -c`. For local file core dumps:
`ulimit -c unlimited` (or run under `gdb`/`coredumpctl`).

## 2. Long-running randomized harness (`make fuzz` / `--long-fuzz`)

The `tests/test_fuzz.cpp` long mode is a black-box, crash-isolated, parallel
mutation fuzzer that works with the normal compiler too:

```sh
make fuzz                                           # all CPU cores, until Ctrl-C
make fuzz FUZZ_ARGS="--seconds 3600 --jobs 8"
./build/tests/test_fuzz --long-fuzz --jobs 4 --seed 1234
```

It uses 18 mutation operators: bit flips, byte replacement, truncation,
insert/delete/duplicate, block fill, byte swaps, slice shuffles, 16/32-bit
overwrites, dictionary-token injection/overwrite, interesting integer
boundaries, increment/decrement, structured RTP/header mutations, seed splicing
and malformed/random byte generation. It is stateful across batches, chooses
randomly between all parsers, and monitors every worker for fatal signals,
heartbeat hangs, and per-worker RSS limits (`--rss-limit-mb`, default 2048).
On a found bug it saves `case.bin`/`case.txt`, generates a core dump with
`gcore` when available, and prints all paths.

The normal (non-long) ctest run executes the deterministic mutation tests,
resource-limit regressions, and the seed-corpus/journal/SysEx/peer-table/playout
checks in both journaling builds.

## Sanitizer regression testing

Run the whole suite with ASan (or UBSan) as part of regression testing:

```sh
RTPMIDID_VERSION=dev cmake -S . -B /tmp/rtpmidid-asan \
  -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON -DENABLE_PCH=OFF \
  -DCMAKE_CXX_FLAGS="-fsanitize=address -fno-omit-frame-pointer"
cmake --build /tmp/rtpmidid-asan -j
ASAN_OPTIONS=detect_leaks=0 ctest --test-dir /tmp/rtpmidid-asan --output-on-failure
```

## Techniques not yet integrated here

- AFL++ CmpLog/redqueen, LAF-INTEL, MOpt and custom power schedules. The
  libFuzzer targets are ordinary `LLVMFuzzerTestOneInput` functions, so they
  can be used with AFL++/Radamsa as well.
- MemorySanitizer (needs an MSan-instrumented libc++; not practical on all
  distros) and long-running coverage collection in CI.
- Differential fuzzing against another RTP-MIDI implementation.
