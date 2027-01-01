# Port for test run
PORT:=10000
# Number of jobs for make
JOBS:=$(shell nproc)

# To easy change to clang, set CXX.
# ENABLE_PCH sound like a good idea, but for massive parallelist (my comp has 32 CPU threads), it
# stalls the parallelist waiting to compile the Pre Compiled Headers.
CMAKE_EXTRA_ARGS := -DCMAKE_CXX_COMPILER=${CXX} -DENABLE_PCH=OFF

# Set to 1 to also build librtpmidid0, librtpmidid0-dev, dbgsym packages and
# source packages. By default only the main rtpmidid binary package is built.
RTPMIDID_EXTRAS ?= 0

# the final directory after proper install of normal files
ifeq ($(PREFIX),)
    PREFIX := /usr/local
endif
# the final directory after proper install of configuration files
ifeq ($(SYSCONFDIR),)
    SYSCONFDIR := /usr/local/etc
endif
# the intermediate directory needed by the package manager
ifeq ($(DESTDIR),)
    DESTDIR := ""
endif

# Runtime location of the installed web assets (without DESTDIR). Debian and
# RPM pass PREFIX=usr or /usr; plain `make install` defaults to /usr/local.
WEB_ROOT_PREFIX := $(PREFIX)
ifeq ($(filter /%,$(PREFIX)),)
    WEB_ROOT_PREFIX := /$(PREFIX)
endif
WEB_ROOT := $(WEB_ROOT_PREFIX)/share/rtpmidid


.PHONY: help
help:
	@echo "Makefile for rtpmidid"
	@echo
	@echo " build     -- Creates the build directory and builds the rtpmidid"
	@echo " build-dev -- Creates the build directory and builds the rtpmidid for debugging"
	@echo " run       -- builds and runs the daemon"
	@echo " setup     -- Creates the socket control file"
	@echo " clean     -- Cleans project"
	@echo " deb       -- Generate deb package"
	@echo " packages  -- Build main rtpmidid packages (DEB, RPM, MPC) in Docker containers"
	@echo " packages-extras -- Build packages including libraries, dbgsyms and source RPMs"
	@echo " test      -- Runs all test"
	@echo " check-httplib-update -- Checks GitHub for a newer vendored cpp-httplib"
	@echo " update-httplib -- Downloads and vendors the latest cpp-httplib"
	@echo " test-no-journaling -- Runs tests with journaling compiled out"
	@echo " fuzz      -- Alias for fuzz-libfuzzer"
	@echo " fuzz-libfuzzer -- Builds and runs Clang/libFuzzer coverage-guided targets"
	@echo "                  (LIBFUZZER_SECONDS=30 LIBFUZZER_JOBS=$(JOBS) LIBFUZZER_ARGS=...)"
	@echo " install   -- Installs to PREFIX or DESTDIR (default /usr/local/)"
	@echo " clap      -- Builds the experimental CLAP MIDI sink plugin"
	@echo " clap-test -- Builds and opens test_clap_midi_sink's interactive GUI window"
	@echo " clap-install -- Builds and installs it to ~/.clap/ (override with CLAP_DIR=...)"
	@echo " man       -- Generate man pages"
	@echo
	@echo " run-gdb  -- Run inside gdb, to capture backtrace of failures (bt). Useful for bug reports."
	@echo " run-valgrin -- Run inside valgrind, to capture backtrace of failures (bt). Useful for bug reports."
	@echo " capture  -- Capture packets with tcpdump. Add this to bug reports."
	@echo " statemachines -- Generate the files for the state machines"
	@echo
	@echo "Variables:"
	@echo
	@echo " PORT=10000"
	@echo

.PHONY: build
build: build/bin/rtpmidid

build/bin/rtpmidid: src/* tests/* CMakeLists.txt
	mkdir -p build
	cd build &&	cmake .. -DCMAKE_BUILD_TYPE=Release -GNinja $(CMAKE_EXTRA_ARGS)
	cd build && ninja

build-dev:
	mkdir -p build
	cd build &&	cmake .. -DCMAKE_BUILD_TYPE=Debug $(CMAKE_EXTRA_ARGS)
	cd build && make -j$(JOBS)

build-deb:
	mkdir -p build
	cd build &&	cmake .. -DCMAKE_BUILD_TYPE=Release -DENABLE_TESTS=OFF -GNinja $(CMAKE_EXTRA_ARGS) -DLDD=system
ifeq ($(RTPMIDID_EXTRAS),1)
	cd build && ninja
else
	# The main package only needs the daemon; do not build the shared library.
	cd build && ninja rtpmidid2-daemon
endif

build-make:
	mkdir -p build
	cd build &&	cmake .. -DCMAKE_BUILD_TYPE=Release -GMakefile $(CMAKE_EXTRA_ARGS)
	cd build && make -j$(JOBS)


man:
	mkdir -p build/man/
	pandoc rtpmidid.1.md -s -t man -o build/man/rtpmidid.1
	pandoc rtpmidid-cli.1.md -s -t man -o build/man/rtpmidid-cli.1

.PHONY: clean
clean:
	rm -rf build
	rm -rf debian/rtpmidid
	rm -rf debian/librtpmidid0
	rm -rf debian/librtpmidid0-dev
	rm -rf packaging/dist

VALGRINDFLAGS := --leak-check=full --error-exitcode=1 --num-callers=30 --track-origins=yes
RTPMIDID_ARGS := --ini default.ini --port ${PORT} --name devel --control /tmp/rtpmidid.sock --log-level debug --web-root www

.PHONY: run run-valgrind run-gdb
run: build-dev
	build/src/rtpmidid $(RTPMIDID_ARGS)

run-gdb: build-dev
	gdb build/src/rtpmidid -ex=r --command=scripts/malloc.gdb --args build/src/rtpmidid  $(RTPMIDID_ARGS)

run-valgrind: build-dev
	valgrind --leak-check=full --show-leak-kinds=all --log-file=/tmp/rtpmidid.valgrind.log -- build/src/rtpmidid $(RTPMIDID_ARGS) || true
	@echo "Logs at /tmp/rtpmidid.valgrind.log"

PORT1 = $(shell echo | awk '{print ${PORT} + 1}')

.PHONY: dump
capture:
	rm -f /tmp/rtpmidid-${PORT}.dump
	@echo "\033[1;32m"
	@echo
	@echo "   Captured data will be at /tmp/rtpmidid-${PORT}.dump"
	@echo
	@echo "   Press Control-C to stop capturing.  "
	@echo "\033[0m"
	@echo
	tcpdump -i any '(udp port ${PORT}) or (udp port ${PORT1})' -v -w /tmp/rtpmidid-${PORT}.dump

.PHONY: openapi
openapi:
	@echo "OpenAPI: http://127.0.0.1:${PORT}/openapi.yaml"
	@echo "Swagger UI (requires web_swagger=true): http://127.0.0.1:${PORT}/swagger/"
	@if command -v xdg-open >/dev/null 2>&1; then \
	  xdg-open "http://127.0.0.1:${PORT}/swagger/" >/dev/null 2>&1 || true; \
	fi

.PHONY: check-httplib-update update-httplib
check-httplib-update:
	python3 scripts/update-httplib.py check

update-httplib:
	python3 scripts/update-httplib.py update

.PHONY: setup
setup:
	sudo mkdir -p /var/run/rtpmidid
	sudo chown $(shell whoami) /var/run/rtpmidid

.PHONY: test build-test
test: build-test
	mkdir -p build
	cd build &&	cmake .. -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON -G "Unix Makefiles" $(CMAKE_EXTRA_ARGS)
	cd build/tests && make -j
	cd build/tests && CTEST_OUTPUT_ON_FAILURE=1 make test

.PHONY: build-libfuzzer
build-libfuzzer:
	@mkdir -p build-libfuzzer
	@echo "Configuring Clang/libFuzzer build (log: build-libfuzzer/configure.log)..."
	@cd build-libfuzzer && cmake .. $(CMAKE_EXTRA_ARGS) -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_FLAGS="-O1 -g" -DENABLE_TESTS=OFF -DLIBS_ONLY=ON -DENABLE_LIBFUZZER=ON -DENABLE_PCH=OFF > configure.log 2>&1 || { tail -40 configure.log; exit 1; }
	@echo "Building Clang/libFuzzer targets (log: build-libfuzzer/build.log)..."
	@cmake --build build-libfuzzer -j$(JOBS) > build-libfuzzer/build.log 2>&1 || { tail -60 build-libfuzzer/build.log; exit 1; }
	@echo "Build OK."

LIBFUZZER_SECONDS ?= 30
LIBFUZZER_JOBS ?= $(JOBS)
LIBFUZZER_ARGS ?=

.PHONY: fuzz-libfuzzer
fuzz-libfuzzer: build-libfuzzer
	@rm -rf build-libfuzzer/corpus build-libfuzzer/artifacts build-libfuzzer/logs
	@mkdir -p build-libfuzzer/corpus build-libfuzzer/artifacts build-libfuzzer/logs
	@cp -r tests/fuzz_corpus/. build-libfuzzer/corpus/
	@cd build-libfuzzer && \
	for target in fuzz_rtppeer_midi fuzz_rtppeer_control fuzz_session fuzz_journal fuzz_packet; do \
	  case $$target in \
	    fuzz_rtppeer_midi) corpus_dir=rtppeer_midi ;; \
	    fuzz_rtppeer_control) corpus_dir=rtppeer_control ;; \
	    fuzz_session) corpus_dir=session ;; \
	    fuzz_journal) corpus_dir=journal ;; \
	    fuzz_packet) corpus_dir=packet ;; \
	  esac; \
	  if [ -x ./$$target ]; then \
	    printf "%-22s ... " "$$target"; \
	    if LD_LIBRARY_PATH=$$PWD/lib ./$$target -dict=../tests/fuzz_rtpmidi.dict \
	      -use_value_profile=1 -max_len=4096 \
	      -max_total_time=$(LIBFUZZER_SECONDS) \
	      -jobs=$(LIBFUZZER_JOBS) -workers=$(LIBFUZZER_JOBS) \
	      -artifact_prefix=artifacts/$$target- \
	      $(LIBFUZZER_ARGS) corpus/$$corpus_dir > logs/$$target.log 2>&1; then \
	      echo "OK"; \
	    else \
	      status=$$?; echo "FAILED (exit $$status)"; \
	      echo "  Log: build-libfuzzer/logs/$$target.log"; \
	      echo "  Artifacts: build-libfuzzer/artifacts/"; \
	      ls -1 artifacts/$$target-* 2>/dev/null | sed "s|^|    |" || true; \
	      tail -30 logs/$$target.log | sed "s|^|  |"; \
	      exit $$status; \
	    fi; \
	  fi; \
	done
	@echo "All coverage-guided targets OK."
	@echo "Logs: build-libfuzzer/logs/  Artifacts: build-libfuzzer/artifacts/  Corpus: build-libfuzzer/corpus/"

.PHONY: fuzz
fuzz: fuzz-libfuzzer

.PHONY: test-no-journaling
test-no-journaling:
	mkdir -p build-no-journaling
	cd build-no-journaling && cmake .. -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON -DLIBRTPMIDID_ENABLE_JOURNALING=OFF -G "Unix Makefiles" $(CMAKE_EXTRA_ARGS)
	cd build-no-journaling/tests && make -j
	cd build-no-journaling/tests && CTEST_OUTPUT_ON_FAILURE=1 make test

statemachines:
	scripts/statemachine_to_cpp.py \
		lib/STATEMACHINES.md \
		--header include/rtpmidid/ \
		--source lib/

ifeq ($(RTPMIDID_EXTRAS),1)
DPKG_BUILD_OPTS := --no-sign
else
DPKG_BUILD_OPTS := --no-sign -b
export DEB_BUILD_OPTIONS := $(strip $(DEB_BUILD_OPTIONS) noautodbgsym)
endif

.PHONY: deb
deb:
	@# Changelog should already be updated on host before Docker build
	@# Only update if .git exists and we're not in a Docker container
	@if [ -d .git ] && [ ! -f /.dockerenv ]; then \
		python3 debian/update-changelog.py || true; \
	fi
	RTPMIDID_EXTRAS=$(RTPMIDID_EXTRAS) dpkg-buildpackage $(DPKG_BUILD_OPTS)

.PHONY: packages packages-extras docker-mpc
packages:
	make -C packaging all

packages-extras:
	make -C packaging all-extras

# Akai MPC standalone package: not a deb/rpm, a tarball with an install.sh
# inside it. ARCH is armv7 (Gen1) or aarch64 (Gen2). See packaging/README.md.
docker-mpc:
	make -C packaging mpc ARCH=$(ARCH)


docker-push:
	docker push ghcr.io/davidmoreno/rtpmidid:latest

.PHONY: clap clap-test clap-install
CLAP_DIR ?= $(HOME)/.clap
CLAP_PLUGIN := build/experimental/clap-midi-sink/rtpmidid-clap-midi-sink.clap

clap:
	mkdir -p build
	cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DENABLE_CLAP_MIDI_SINK=ON -DENABLE_TESTS=ON -DENABLE_PCH=OFF $(if $(CXX),-DCMAKE_CXX_COMPILER=$(CXX))
	cmake --build build --target rtpmidid-clap-midi-sink -j$(JOBS)

clap-test: clap
	cmake --build build --target test_clap_midi_sink -j$(JOBS)
	@echo "Opening interactive CLAP GUI test window (close it to exit)..."
	cd build && RTPMIDID_CLAP_TEST_INTERACTIVE=1 \
		RTPMIDID_CLAP_PLUGIN="$$PWD/experimental/clap-midi-sink/rtpmidid-clap-midi-sink.clap" \
		./experimental/clap-midi-sink/test_clap_midi_sink

clap-install: clap
	mkdir -p "$(CLAP_DIR)"
	install -m 755 "$(CLAP_PLUGIN)" "$(CLAP_DIR)/.rtpmidid-clap-midi-sink.clap.tmp"
	mv -f "$(CLAP_DIR)/.rtpmidid-clap-midi-sink.clap.tmp" \
		"$(CLAP_DIR)/rtpmidid-clap-midi-sink.clap"
	@echo "Installed $(CLAP_PLUGIN) -> $(CLAP_DIR)/"

.PHONY: install

install: build install-rtpmidid install-librtpmidid0 install-librtpmidid0-dev

USR=$(DESTDIR)$(PREFIX)
ETC=$(DESTDIR)$(SYSCONFDIR)

install-rtpmidid: man
	mkdir -p $(USR)/bin/
	cp build/src/rtpmidid $(USR)/bin/
	cd cli && make compile
	cp build/rtpmidid-cli $(USR)/bin/rtpmidid-cli
	mkdir -p $(ETC)/systemd/system/
	cp debian/rtpmidid.service $(ETC)/systemd/system/
	mkdir -p $(ETC)/rtpmidid/
	sed 's|^web_root=.*|web_root=$(WEB_ROOT)|' default.ini > $(ETC)/rtpmidid/default.ini
	mkdir -p $(USR)/share/rtpmidid/
	cp -a www/. $(USR)/share/rtpmidid/
	mkdir -p $(USR)/share/doc/rtpmidid/
	cp README.md $(USR)/share/doc/rtpmidid/
	cp LICENSE-daemon.txt $(USR)/share/doc/rtpmidid/LICENSE.txt
	mkdir -p $(USR)/share/man/man1/
	cp build/man/rtpmidid.1 $(USR)/share/man/man1/
	cp build/man/rtpmidid-cli.1 $(USR)/share/man/man1/

install-librtpmidid0:
	mkdir -p $(USR)/lib/
	cp -a build/lib/lib*so* $(USR)/lib/
	mkdir -p $(USR)/share/doc/librtpmidid0/
	cp README.md $(USR)/share/doc/librtpmidid0/
	cp README.librtpmidid.md $(USR)/share/doc/librtpmidid0/
	cp LICENSE-lib.txt $(USR)/share/doc/librtpmidid0/LICENSE.txt

install-librtpmidid0-dev:
	mkdir -p $(USR)/lib/ $(USR)/include/
	cp -a build/lib/lib*.a $(USR)/lib/
	cp -a include/rtpmidid $(USR)/include/
	mkdir -p $(USR)/share/doc/librtpmidid0-dev/
	cp README.md $(USR)/share/doc/librtpmidid0-dev/
	cp README.librtpmidid.md $(USR)/share/doc/librtpmidid0-dev/
	cp LICENSE-lib.txt $(USR)/share/doc/librtpmidid0-dev/LICENSE.txt
