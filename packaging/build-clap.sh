#!/bin/bash
# Build the standalone rtpmidid bridge CLAP plugin for the container architecture.
# Runs inside packaging/docker/Dockerfile.clap; source is mounted at /source and
# the artifact is written to /output/rtpmidid-<version>-clap-<arch>.clap.
set -e

SRC=/source
OUT=/output
BUILD_PARENT=/tmp/rtpmidid-build
BUILD_DIR=$BUILD_PARENT/rtpmidid

rm -rf "$BUILD_PARENT"
mkdir -p "$BUILD_DIR"
if command -v rsync >/dev/null 2>&1; then
  rsync -a \
    --exclude='/build' \
    --exclude='/build-*' \
    --exclude='/packaging/dist' \
    --exclude='/packaging/publish' \
    --exclude='*.deb' \
    --exclude='*.rpm' \
    --exclude='*.clap' \
    "$SRC/" "$BUILD_DIR/" || cp -a "$SRC/." "$BUILD_DIR/"
else
  cp -a "$SRC/." "$BUILD_DIR/"
  rm -rf "$BUILD_DIR/build" "$BUILD_DIR"/build-* \
    "$BUILD_DIR/packaging/dist" "$BUILD_DIR/packaging/publish"
fi
cd "$BUILD_DIR"

VERSION="${RTPMIDID_VERSION:-}"
if [ -z "$VERSION" ]; then
  VERSION=$(git describe --match "v[0-9]*" --tags --abbrev=5 HEAD 2>/dev/null |
    sed 's/^v//g' | sed 's/-/~/g') || true
fi
if [ -z "$VERSION" ]; then
  echo "ERROR: cannot determine version (pass RTPMIDID_VERSION)" >&2
  exit 1
fi
echo "Building rtpmidid bridge CLAP version $VERSION"

ARCH=$(dpkg --print-architecture)
case "$ARCH" in
  amd64 | armhf | arm64) ;;
  *)
    echo "ERROR: unsupported architecture '$ARCH' (expected amd64, armhf, arm64)" >&2
    exit 1
    ;;
esac

# Static libstdc++ is needed so the .clap does not depend on the host distro's
# libstdc++ version (notably Bitwig's Flatpak org.freedesktop.Platform runtime).
if ! g++ -print-file-name=libstdc++.a | grep -q '/libstdc++\.a$'; then
  echo "ERROR: static libstdc++.a is not installed in the build image" >&2
  exit 1
fi

cmake -S . -B build-clap -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_TESTS=OFF \
  -DENABLE_PCH=OFF \
  -DLIBS_ONLY=ON \
  -DCPP_VERSION=17 \
  -DUSE_FMT=ON \
  -DCLAP_MIDI_SINK_FMT_HEADER_ONLY=ON \
  -DLDD=system \
  -DENABLE_CLAP_MIDI_SINK=ON
cmake --build build-clap --target rtpmidid-clap-midi-sink

PLUGIN=build-clap/experimental/clap-midi-sink/rtpmidid-clap-midi-sink.clap
[ -f "$PLUGIN" ] || {
  echo "ERROR: the build did not produce $PLUGIN" >&2
  exit 1
}
readelf -Ws "$PLUGIN" | grep -q ' clap_entry$' || {
  echo "ERROR: $PLUGIN does not export clap_entry" >&2
  exit 1
}

mkdir -p "$OUT"
DEST="$OUT/rtpmidid-${VERSION}-clap-${ARCH}.clap"
install -m 755 "$PLUGIN" "$DEST"
chmod 777 "$OUT" 2>/dev/null || true
chown -R builder:builder "$OUT" 2>/dev/null || true
echo "Built CLAP plugin: $DEST ($(stat -c %s "$DEST") bytes)"
