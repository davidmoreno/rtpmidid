# Docker-based package builder
# Supports multiple distributions and architectures (Debian/Ubuntu and Fedora)

# Default values
# DISTRO/ARCH are deliberately empty: the deb/rpm entry points fill them in
# from the host (see `make rpm`) or from the defaults for the given package
# type, so `make rpm` on Fedora 44/x86_64 builds fedora-44/x86_64.
DISTRO ?=
ARCH ?=
RELEASES_DIR ?= $(PACKAGING_DIR)/dist
PUBLISH_DIR ?= $(PACKAGING_DIR)/publish

# Set to 1 to also build the side products (librtpmidid0, librtpmidid0-dev,
# automatic -dbgsym packages and source RPMs). `make all-extras` sets this.
RTPMIDID_EXTRAS ?= 0

# Version of the source tree from git tags, e.g. v26.01-18-g84719 ->
# 26.01~18~g84719. Computed on the host on purpose: inside the container the
# checkout may be a git worktree whose .git file points outside the mounted
# source directory, and git refuses repositories owned by another uid.
RTPMIDID_VERSION = $(shell git -C $(SOURCE_DIR) describe --match 'v[0-9]*' --tags --abbrev=5 HEAD 2>/dev/null | sed -e 's/^v//' -e 's/-/~/g')

# Available distributions (Debian/Ubuntu)
DEB_DISTROS := debian-trixie debian-bookworm ubuntu-26.04 ubuntu-26.10

# Available distributions (Fedora/RPM)
RPM_DISTROS := fedora-44 fedora-43

# All distributions
DISTROS := $(DEB_DISTROS) $(RPM_DISTROS)

# Available architectures for Debian/Ubuntu.
# Raspberry Pi: armhf (32-bit Raspberry Pi OS / Ubuntu) and arm64 (64-bit).
DEB_ARCHES := amd64 arm64 armhf riscv64

# Available architectures for Fedora (RPM uses different names)
RPM_ARCHES := x86_64 aarch64

# Available architectures for the Akai MPC package. Not deb/rpm arch names: the
# two MPC hardware generations are known as armv7 (Gen1) and aarch64 (Gen2), and
# the artifact is named after them because MPC firmware has no package manager.
MPC_ARCHES := armv7 aarch64
MPC_DEFAULT_ARCH ?= armv7

# Standalone CLAP plugin artifacts (no distro package): amd64, arm32/armhf,
# arm64. Built in a dedicated container with pinned CLAP headers and a static
# C++ runtime so the same .clap works across distros and Flatpak hosts.
CLAP_ARCHES := amd64 armhf arm64

# All architectures (for compatibility)
ARCHES := amd64 arm64 armhf riscv64 x86_64 aarch64

# Defaults for `make deb` / `make rpm` when DISTRO and/or ARCH are not given.
# Derived from the release lists above so there is a single place to bump them.
DEB_DEFAULT_DISTRO ?= $(firstword $(DEB_DISTROS))
DEB_DEFAULT_ARCH ?= amd64
RPM_DEFAULT_DISTRO ?= $(firstword $(RPM_DISTROS))
RPM_DEFAULT_ARCH ?= x86_64

# Host detection.
HOST_OS_ID = $(shell . /etc/os-release 2>/dev/null && echo $$ID)
HOST_OS_VERSION_ID = $(shell . /etc/os-release 2>/dev/null && echo $$VERSION_ID)
HOST_ARCH = $(shell uname -m)

# Map architecture to Docker platform
DOCKER_PLATFORM_amd64 := linux/amd64
DOCKER_PLATFORM_arm64 := linux/arm64
DOCKER_PLATFORM_armhf := linux/arm/v7
DOCKER_PLATFORM_riscv64 := linux/riscv64
DOCKER_PLATFORM_x86_64 := linux/amd64
DOCKER_PLATFORM_aarch64 := linux/arm64
DOCKER_PLATFORM_armv7 := linux/arm/v7

# Get Docker platform for architecture
get_platform = $(DOCKER_PLATFORM_$(ARCH))

# Build script used inside the container. Selected by the internal target that
# runs, not by matching the distro name against a list: any fedora-<release>
# (including releases with no pinned Dockerfile) is an RPM build.
BUILD_SCRIPT =
_deb-internal: BUILD_SCRIPT = /usr/local/bin/rtpmidid-build.sh
_rpm-internal: BUILD_SCRIPT = /usr/local/bin/rtpmidid-build-rpm.sh
_clap-internal: BUILD_SCRIPT = /usr/local/bin/rtpmidid-build-clap.sh

# Docker image name
IMAGE_NAME = rtpmidid-builder-$(DISTRO)-$(ARCH)
# Dockerfile for $(DISTRO): a pinned docker/Dockerfile.<distro> if one exists,
# otherwise the generic Fedora template, whose release comes from
# FEDORA_VERSION (fedora-44 -> --build-arg FEDORA_VERSION=44).
DOCKERFILE = $(if $(wildcard $(PACKAGING_DIR)/docker/Dockerfile.$(DISTRO)),docker/Dockerfile.$(DISTRO),$(if $(filter fedora-%,$(DISTRO)),docker/Dockerfile.fedora))
DOCKER_BUILD_ARGS = $(if $(filter fedora-%,$(DISTRO)),--build-arg FEDORA_VERSION=$(patsubst fedora-%,%,$(DISTRO)))

# Source directory (parent of packaging/)
SOURCE_DIR = $(shell dirname $(shell pwd))
PACKAGING_DIR = $(shell pwd)

.PHONY: help deb deb-all deb-% rpm rpm-all rpm-% mpc mpc-all mpc-% clap clap-all clap-% all all-extras _collect-publish

help:
	@echo "Docker Package Builder (Debian/Ubuntu and Fedora)"
	@echo ""
	@echo "Usage:"
	@echo "  make deb [DISTRO=<distro>] [ARCH=<arch>]  # Build Debian packages"
	@echo "  make rpm [DISTRO=<distro>] [ARCH=<arch>]  # Build RPM packages"
	@echo "         (no args: the host Fedora release and architecture)"
	@echo "  make deb-all  # Build all Debian packages"
	@echo "  make rpm-all   # Build all RPM packages"
	@echo "  make mpc [ARCH=<arch>]  # Build the Akai MPC zip (reuses the cached daemon)"
	@echo "  make mpc-all   # Build both MPC hardware generations"
	@echo "  make clap [ARCH=<arch>] # Build standalone CLAP plugin (default: all arches)"
	@echo "  make clap-all  # Build CLAP for amd64, armhf and arm64"
	@echo "  make all       # Build main rtpmidid packages (DEB, RPM, MPC, CLAP) and publish them"
	@echo "  make all-extras # Build all packages incl. libs, dbgsyms and source RPMs"
	@echo ""
	@echo "Debian/Ubuntu distributions: $(DEB_DISTROS)"
	@echo "Fedora distributions: $(RPM_DISTROS)"
	@echo "Debian architectures: $(DEB_ARCHES)"
	@echo "Fedora architectures: $(RPM_ARCHES)"
	@echo "MPC architectures: $(MPC_ARCHES) (armv7 = Gen1, aarch64 = Gen2)"
	@echo "CLAP architectures: $(CLAP_ARCHES)"
	@echo ""
	@echo "Examples:"
	@echo "  make deb"
	@echo "  make deb DISTRO=ubuntu-24.04 ARCH=arm64"
	@echo "  make rpm DISTRO=fedora-43 ARCH=x86_64"
	@echo "  make deb-all"
	@echo "  make rpm-all"
	@echo "  make all"
	@echo "  make all-extras"

# Default target - build for the default distro/arch unless told otherwise
deb:
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile deb-$(if $(DISTRO),$(DISTRO),$(DEB_DEFAULT_DISTRO))-$(if $(ARCH),$(ARCH),$(DEB_DEFAULT_ARCH))

# Build for all distro/arch combinations (debian:bookworm-slim has no riscv64 image)
# Failed combinations are reported and make the target fail at the end: a
# missing or broken architecture must not be silently collected/published.
deb-all:
	@failed=""; \
	for distro in $(DEB_DISTROS); do \
		arches="$(DEB_ARCHES)"; \
		if [ "$$distro" = "debian-bookworm" ]; then arches="amd64 arm64 armhf"; fi; \
		for arch in $$arches; do \
			echo "Building for $$distro/$$arch..."; \
			$(MAKE) deb-$$distro-$$arch RTPMIDID_EXTRAS=$(RTPMIDID_EXTRAS) || failed="$$failed $$distro/$$arch"; \
		done; \
	done; \
	if [ -n "$$failed" ]; then \
		echo "ERROR: failed Debian builds:$$failed"; \
		exit 1; \
	fi

# Generic target for any distro-arch combination
# Handle distro names with dots (e.g., ubuntu-24.04)
deb-%:
	@distro_arch=$(subst deb-,,$@); \
	arch=$$(echo $$distro_arch | sed 's/^.*-//'); \
	distro=$${distro_arch%-$$arch}; \
	$(MAKE) -f $(PACKAGING_DIR)/Makefile _deb-internal DISTRO=$$distro ARCH=$$arch

# Internal target that does the actual work
_deb-internal:
	@echo "Building Debian package for $(DISTRO) on $(ARCH)..."
	@if [ ! -f $(PACKAGING_DIR)/$(DOCKERFILE) ]; then \
		echo "ERROR: no Dockerfile for $(DISTRO) (expected $(PACKAGING_DIR)/$(DOCKERFILE))"; \
		exit 1; \
	fi
	@# Start clean: stale packages or output from a previous/failed build must
	@# never survive into a new release.
	@rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH) $(RELEASES_DIR)/$(DISTRO)/$(ARCH)
	@mkdir -p $(RELEASES_DIR)/$(DISTRO)/$(ARCH)
	@echo "Updating changelog with version from git tags..."
	@# NOTE: .git can be a directory or a file (git worktrees/submodules), so use
	@# git rev-parse instead of testing for a directory.
	@if git -C $(SOURCE_DIR) rev-parse --git-dir >/dev/null 2>&1 && [ -f $(SOURCE_DIR)/debian/update-changelog.py ]; then \
		cd $(SOURCE_DIR) && \
		chmod +x debian/update-changelog.py 2>/dev/null || true && \
		if python3 debian/update-changelog.py 2>&1; then \
			echo "Changelog updated successfully"; \
			echo "Current changelog version: $$(head -1 debian/changelog)"; \
		else \
			echo "ERROR: Failed to update changelog from git tags"; \
			exit 1; \
		fi; \
	else \
		if ! git -C $(SOURCE_DIR) rev-parse --git-dir >/dev/null 2>&1; then \
			echo "ERROR: no git repository found at $(SOURCE_DIR) - cannot determine version from git tags"; \
			exit 1; \
		fi; \
		if [ ! -f $(SOURCE_DIR)/debian/update-changelog.py ]; then \
			echo "ERROR: debian/update-changelog.py not found"; \
			exit 1; \
		fi; \
	fi
	@platform=$(call get_platform); \
	if [ -z "$$platform" ]; then \
		echo "Error: Unknown architecture $(ARCH)"; \
		exit 1; \
	fi; \
	echo "Using Docker platform: $$platform"; \
	\
	# Build Docker image with buildx for multi-arch support \
	# Build context is packaging/ so build.sh is available \
	# Use multiarch builder if available, otherwise default \
	builder=$$(docker buildx ls 2>/dev/null | grep -q "multiarch" && echo "multiarch" || echo "default"); \
	echo "Using buildx builder: $$builder"; \
	docker buildx build \
		--builder $$builder \
		--platform $$platform \
		--tag $(IMAGE_NAME) \
		--file $(PACKAGING_DIR)/$(DOCKERFILE) $(DOCKER_BUILD_ARGS) \
		--load \
		$(PACKAGING_DIR)/ 2>&1 | grep -v "^#.*DONE\|^#.*CACHED" | tail -20 || \
	( \
		echo "Note: buildx failed, trying regular docker build..."; \
		docker build \
			--platform $$platform \
			--tag $(IMAGE_NAME) \
			--file $(PACKAGING_DIR)/$(DOCKERFILE) $(DOCKER_BUILD_ARGS) \
			$(PACKAGING_DIR)/ \
	); \
	\
	# Create output directory for packages (world-writable: the container user \
	# may not share the host uid, e.g. ubuntu images already own uid 1000) \
	mkdir -p $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
	chmod 777 $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
	\
	# Run container to build package \
	# RTPMIDID_VERSION comes from the host git; see the variable definition. \
	# Mount source with :z flag for SELinux compatibility \
	docker run --rm \
		--platform $$platform \
		-v $(SOURCE_DIR):/source:z \
		-v $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH):/output:z \
		-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
		-e RTPMIDID_EXTRAS=$(RTPMIDID_EXTRAS) \
		-u builder \
		$(IMAGE_NAME) \
		$(BUILD_SCRIPT) || \
	( \
		echo "Trying with root user..."; \
		docker run --rm \
			--platform $$platform \
			-v $(SOURCE_DIR):/source:z \
			-v $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH):/output:z \
			-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
			-e RTPMIDID_EXTRAS=$(RTPMIDID_EXTRAS) \
			$(IMAGE_NAME) \
			$(BUILD_SCRIPT) \
	); \
	\
	# Copy package files to dist directory, and fail if there are none: the
	# build script can die before producing anything, and silently reporting
	# success hides that. Verify each package really has the requested
	# architecture: a cross-build that silently fell back to another platform
	# must fail here, not end up mislabelled in a release.
	if [ -d $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH) ] && ls $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH)/*.deb >/dev/null 2>&1; then \
		if ! command -v dpkg-deb >/dev/null 2>&1; then \
			echo "ERROR: dpkg-deb is required to verify the architecture of the built packages"; \
			rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
			exit 1; \
		fi; \
		for deb in $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH)/*.deb; do \
			deb_arch=$$(dpkg-deb -f "$$deb" Architecture 2>/dev/null); \
			if [ "$$deb_arch" != "$(ARCH)" ]; then \
				echo "ERROR: $$deb has Architecture $$deb_arch, expected $(ARCH); refusing to copy"; \
				rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
				exit 1; \
			fi; \
		done; \
		cp -v $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH)/*.deb $(RELEASES_DIR)/$(DISTRO)/$(ARCH)/; \
		rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
		echo "Package built successfully: $(RELEASES_DIR)/$(DISTRO)/$(ARCH)/"; \
	else \
		rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
		echo "ERROR: no .deb files were produced, see the output above"; \
		exit 1; \
	fi

# RPM-specific targets
# `make rpm` builds for the machine it runs on: Fedora 44/x86_64 gives
# fedora-44/x86_64. Any other host falls back to
# $(RPM_DEFAULT_DISTRO)/$(RPM_DEFAULT_ARCH). Explicit DISTRO=/ARCH= win.
rpm:
	@distro="$(DISTRO)"; \
	if [ -z "$$distro" ]; then \
		if [ "$(HOST_OS_ID)" = "fedora" ] && [ -n "$(HOST_OS_VERSION_ID)" ]; then \
			distro="fedora-$(HOST_OS_VERSION_ID)"; \
		else \
			distro="$(RPM_DEFAULT_DISTRO)"; \
		fi; \
	fi; \
	case " $(DEB_DISTROS) " in \
		*" $$distro "*) \
			echo "Error: $$distro is a Debian/Ubuntu distribution, use 'make deb' instead"; \
			exit 1;; \
	esac; \
	arch="$(ARCH)"; \
	case "$$arch" in "") arch="$(HOST_ARCH)";; amd64) arch=x86_64;; arm64) arch=aarch64;; esac; \
	case " $(RPM_ARCHES) " in *" $$arch "*) ;; *) arch="$(RPM_DEFAULT_ARCH)";; esac; \
	echo "Building RPM package for $$distro on $$arch..."; \
	$(MAKE) rpm-$$distro-$$arch

rpm-all:
	@failed=""; \
	for distro in $(RPM_DISTROS); do \
		for arch in $(RPM_ARCHES); do \
			echo "Building for $$distro/$$arch..."; \
			$(MAKE) rpm-$$distro-$$arch RTPMIDID_EXTRAS=$(RTPMIDID_EXTRAS) || failed="$$failed $$distro/$$arch"; \
		done; \
	done; \
	if [ -n "$$failed" ]; then \
		echo "ERROR: failed RPM builds:$$failed"; \
		exit 1; \
	fi

# Generic target for any RPM distro-arch combination
rpm-%:
	@distro_arch=$(subst rpm-,,$@); \
	distro=$$(echo $$distro_arch | sed 's/-x86_64$$//' | sed 's/-aarch64$$//'); \
	arch=$$(echo $$distro_arch | sed 's/^.*-//'); \
	$(MAKE) -f $(PACKAGING_DIR)/Makefile _rpm-internal DISTRO=$$distro ARCH=$$arch

# Internal target for RPM builds
_rpm-internal:
	@echo "Building RPM package for $(DISTRO) on $(ARCH)..."
	@if [ ! -f $(PACKAGING_DIR)/$(DOCKERFILE) ]; then \
		echo "ERROR: no Dockerfile for $(DISTRO) (expected $(PACKAGING_DIR)/$(DOCKERFILE))"; \
		exit 1; \
	fi
	@rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH) $(RELEASES_DIR)/$(DISTRO)/$(ARCH)
	@mkdir -p $(RELEASES_DIR)/$(DISTRO)/$(ARCH)
	@platform=$(call get_platform); \
	if [ -z "$$platform" ]; then \
		echo "Error: Unknown architecture $(ARCH)"; \
		exit 1; \
	fi; \
	echo "Using Docker platform: $$platform"; \
	\
	# Build Docker image with buildx for multi-arch support \
	builder=$$(docker buildx ls 2>/dev/null | grep -q "multiarch" && echo "multiarch" || echo "default"); \
	echo "Using buildx builder: $$builder"; \
	docker buildx build \
		--builder $$builder \
		--platform $$platform \
		--tag $(IMAGE_NAME) \
		--file $(PACKAGING_DIR)/$(DOCKERFILE) $(DOCKER_BUILD_ARGS) \
		--load \
		$(PACKAGING_DIR)/ 2>&1 | grep -v "^#.*DONE\|^#.*CACHED" | tail -20 || \
	( \
		echo "Note: buildx failed, trying regular docker build..."; \
		docker build \
			--platform $$platform \
			--tag $(IMAGE_NAME) \
			--file $(PACKAGING_DIR)/$(DOCKERFILE) $(DOCKER_BUILD_ARGS) \
			$(PACKAGING_DIR)/ \
	); \
	\
	# Create output directory for packages (world-writable: the container user \
	# may not share the host uid, e.g. ubuntu images already own uid 1000) \
	mkdir -p $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
	chmod 777 $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
	\
	# Run container to build package \
	# RTPMIDID_VERSION comes from the host git; see the variable definition. \
	docker run --rm \
		--platform $$platform \
		-v $(SOURCE_DIR):/source:z \
		-v $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH):/output:z \
		-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
		-e RTPMIDID_EXTRAS=$(RTPMIDID_EXTRAS) \
		-u builder \
		$(IMAGE_NAME) \
		$(BUILD_SCRIPT) || \
	( \
		echo "Trying with root user..."; \
		docker run --rm \
			--platform $$platform \
			-v $(SOURCE_DIR):/source:z \
			-v $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH):/output:z \
			-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
			-e RTPMIDID_EXTRAS=$(RTPMIDID_EXTRAS) \
			$(IMAGE_NAME) \
			$(BUILD_SCRIPT) \
	); \
	\
	# Copy .rpm files to dist directory, and fail if there are none: the build
	# script can die before producing anything, and silently reporting success
	# hides that.
	if [ -d $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH) ] && ls $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH)/*.rpm >/dev/null 2>&1; then \
		cp -v $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH)/*.rpm $(RELEASES_DIR)/$(DISTRO)/$(ARCH)/; \
		rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
		echo "Package built successfully: $(RELEASES_DIR)/$(DISTRO)/$(ARCH)/"; \
	else \
		rm -rf $(RELEASES_DIR)/.output-$(DISTRO)-$(ARCH); \
		echo "ERROR: no .rpm files were produced, see the output above"; \
		exit 1; \
	fi

# MPC (Akai standalone) packages
#
# MPC firmware is a Yocto image with no dpkg/opkg/rpm, so there is no package to
# build: the artifact is a tarball with an install.sh inside (see mpc/), and the
# only thing the container decides is which C library and libraries the daemon
# links against. Arch names follow the two hardware generations (armv7 = Gen1,
# aarch64 = Gen2) instead of a distribution, because there is no distribution.
_mpc-internal: DISTRO = mpc
_mpc-internal: DOCKERFILE = docker/Dockerfile.mpc
_mpc-internal: BUILD_SCRIPT = /usr/local/bin/rtpmidid-build-mpc.sh

mpc:
	@$(MAKE) mpc-$(if $(ARCH),$(ARCH),$(MPC_DEFAULT_ARCH))

mpc-all:
	@failed=""; \
	for arch in $(MPC_ARCHES); do \
		echo "Building for mpc-$$arch..."; \
		$(MAKE) mpc-$$arch || failed="$$failed mpc-$$arch"; \
	done; \
	if [ -n "$$failed" ]; then \
		echo "ERROR: failed MPC builds:$$failed"; \
		exit 1; \
	fi

mpc-%:
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile _mpc-internal ARCH=$*

_mpc-internal:
	@echo "Building MPC package for $(ARCH)..."
	@if [ ! -f $(PACKAGING_DIR)/$(DOCKERFILE) ]; then \
		echo "ERROR: no Dockerfile $(PACKAGING_DIR)/$(DOCKERFILE)"; \
		exit 1; \
	fi
	@platform=$(call get_platform); \
	if [ -z "$$platform" ]; then \
		echo "ERROR: unknown MPC architecture $(ARCH) (expected: $(MPC_ARCHES))"; \
		exit 1; \
	fi; \
	echo "Using Docker platform: $$platform"; \
	rm -rf $(RELEASES_DIR)/.output-mpc-$(ARCH) $(RELEASES_DIR)/mpc-$(ARCH); \
	mkdir -p $(RELEASES_DIR)/mpc-$(ARCH); \
	builder=$$(docker buildx ls 2>/dev/null | grep -q "multiarch" && echo "multiarch" || echo "default"); \
	docker buildx build \
		--builder $$builder \
		--platform $$platform \
		--tag $(IMAGE_NAME) \
		--file $(PACKAGING_DIR)/$(DOCKERFILE) $(DOCKER_BUILD_ARGS) \
		--load \
		$(PACKAGING_DIR)/ 2>&1 | grep -v "^#.*DONE\|^#.*CACHED" | tail -20 || \
	docker build \
		--platform $$platform \
		--tag $(IMAGE_NAME) \
		--file $(PACKAGING_DIR)/$(DOCKERFILE) $(DOCKER_BUILD_ARGS) \
		$(PACKAGING_DIR)/; \
	mkdir -p $(RELEASES_DIR)/.output-mpc-$(ARCH) $(RELEASES_DIR)/.cache; \
	chmod 777 $(RELEASES_DIR)/.cache $(RELEASES_DIR)/.output-mpc-$(ARCH) 2>/dev/null || true; \
	docker run --rm \
		--platform $$platform \
		-v $(SOURCE_DIR):/source:z \
		-v $(RELEASES_DIR)/.output-mpc-$(ARCH):/output:z \
		-v $(RELEASES_DIR)/.cache:/cache:z \
		-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
		-e MPC_CACHE=/cache/$(ARCH) \
		-u builder \
		$(IMAGE_NAME) $(BUILD_SCRIPT) || \
	docker run --rm \
		--platform $$platform \
		-v $(SOURCE_DIR):/source:z \
		-v $(RELEASES_DIR)/.output-mpc-$(ARCH):/output:z \
		-v $(RELEASES_DIR)/.cache:/cache:z \
		-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
		-e MPC_CACHE=/cache/$(ARCH) \
		$(IMAGE_NAME) $(BUILD_SCRIPT); \
	if ls $(RELEASES_DIR)/.output-mpc-$(ARCH)/*.zip >/dev/null 2>&1; then \
		cp -v $(RELEASES_DIR)/.output-mpc-$(ARCH)/*.zip $(RELEASES_DIR)/mpc-$(ARCH)/; \
		rm -rf $(RELEASES_DIR)/.output-mpc-$(ARCH); \
		echo "Package built successfully: $(RELEASES_DIR)/mpc-$(ARCH)/"; \
	else \
		rm -rf $(RELEASES_DIR)/.output-mpc-$(ARCH); \
		echo "ERROR: no .zip was produced, see the output above"; \
		exit 1; \
	fi


# Standalone CLAP plugin artifacts
#
# These are not distro packages: one self-contained .clap per architecture,
# built in a dedicated container with system CLAP headers and a static C++
# runtime. Suitable for direct download into ~/.clap/.
clap:
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile clap-$(if $(ARCH),$(ARCH),all)

clap-all:
	@failed=""; \
	for arch in $(CLAP_ARCHES); do \
		echo "Building CLAP for $$arch..."; \
		$(MAKE) clap-$$arch || failed="$$failed $$arch"; \
	done; \
	if [ -n "$$failed" ]; then \
		echo "ERROR: failed CLAP builds:$$failed"; \
		exit 1; \
	fi

clap-%:
	@if [ "$*" = "all" ]; then \
		$(MAKE) -f $(PACKAGING_DIR)/Makefile clap-all; \
	else \
		$(MAKE) -f $(PACKAGING_DIR)/Makefile _clap-internal ARCH=$*; \
	fi

_clap-internal: DISTRO = clap
_clap-internal: DOCKERFILE = docker/Dockerfile.clap

_clap-internal:
	@echo "Building CLAP plugin for $(ARCH)..."
	@case " $(CLAP_ARCHES) " in *" $(ARCH) "*) ;; *) \
		echo "ERROR: unknown CLAP architecture $(ARCH) (expected: $(CLAP_ARCHES))"; \
		exit 1;; esac
	@if [ ! -f $(PACKAGING_DIR)/$(DOCKERFILE) ]; then \
		echo "ERROR: no Dockerfile $(PACKAGING_DIR)/$(DOCKERFILE)"; \
		exit 1; \
	fi
	@platform=$(call get_platform); \
	if [ -z "$$platform" ]; then \
		echo "ERROR: unknown CLAP architecture $(ARCH)"; \
		exit 1; \
	fi; \
	echo "Using Docker platform: $$platform"; \
	rm -rf $(RELEASES_DIR)/.output-clap-$(ARCH) $(RELEASES_DIR)/clap-$(ARCH); \
	mkdir -p $(RELEASES_DIR)/clap-$(ARCH); \
	builder=$$(docker buildx ls 2>/dev/null | grep -q "multiarch" && echo "multiarch" || echo "default"); \
	echo "Using buildx builder: $$builder"; \
	docker buildx build \
		--builder $$builder \
		--platform $$platform \
		--tag $(IMAGE_NAME) \
		--file $(PACKAGING_DIR)/$(DOCKERFILE) \
		--load \
		$(PACKAGING_DIR)/ 2>&1 | grep -v "^#.*DONE\|^#.*CACHED" | tail -20 || \
	( \
		echo "Note: buildx failed, trying regular docker build..."; \
		docker build \
			--platform $$platform \
			--tag $(IMAGE_NAME) \
			--file $(PACKAGING_DIR)/$(DOCKERFILE) \
			$(PACKAGING_DIR)/ \
	); \
	mkdir -p $(RELEASES_DIR)/.output-clap-$(ARCH); \
	chmod 777 $(RELEASES_DIR)/.output-clap-$(ARCH); \
	docker run --rm \
		--platform $$platform \
		-v $(SOURCE_DIR):/source:z \
		-v $(RELEASES_DIR)/.output-clap-$(ARCH):/output:z \
		-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
		-u builder \
		$(IMAGE_NAME) \
		$(BUILD_SCRIPT) || \
	docker run --rm \
		--platform $$platform \
		-v $(SOURCE_DIR):/source:z \
		-v $(RELEASES_DIR)/.output-clap-$(ARCH):/output:z \
		-e RTPMIDID_VERSION=$(RTPMIDID_VERSION) \
		$(IMAGE_NAME) \
		$(BUILD_SCRIPT); \
	if ls $(RELEASES_DIR)/.output-clap-$(ARCH)/*.clap >/dev/null 2>&1; then \
		expected_machine=""; \
		case "$(ARCH)" in \
			amd64) expected_machine="Advanced Micro Devices X86-64" ;; \
			armhf) expected_machine="ARM" ;; \
			arm64) expected_machine="AArch64" ;; \
		esac; \
		for plugin in $(RELEASES_DIR)/.output-clap-$(ARCH)/*.clap; do \
			if ! readelf -Ws "$$plugin" | grep -q ' clap_entry$$'; then \
				echo "ERROR: $$plugin does not export clap_entry" >&2; \
				rm -rf $(RELEASES_DIR)/.output-clap-$(ARCH); \
				exit 1; \
			fi; \
			machine=$$(readelf -h "$$plugin" | awk -F: '/Machine:/ {sub(/^[ \t]+/, "", $$2); print $$2}'); \
			if [ -z "$$expected_machine" ] || ! echo "$$machine" | grep -qiF "$$expected_machine"; then \
				echo "ERROR: $$plugin has ELF machine '$$machine', expected '$$expected_machine' for $(ARCH)" >&2; \
				rm -rf $(RELEASES_DIR)/.output-clap-$(ARCH); \
				exit 1; \
			fi; \
		done; \
		cp -v $(RELEASES_DIR)/.output-clap-$(ARCH)/*.clap $(RELEASES_DIR)/clap-$(ARCH)/; \
		rm -rf $(RELEASES_DIR)/.output-clap-$(ARCH); \
		echo "Package built successfully: $(RELEASES_DIR)/clap-$(ARCH)/"; \
	else \
		rm -rf $(RELEASES_DIR)/.output-clap-$(ARCH); \
		echo "ERROR: no .clap file was produced, see the output above"; \
		exit 1; \
	fi

# Default: build only the main rtpmidid packages (DEB, RPM, MPC and CLAP) for
# all configured distros/arches, then collect them for publishing.
all: deb-all rpm-all mpc-all clap-all _collect-publish

# Everything, including libraries, debug symbols and source RPMs.
all-extras:
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile deb-all RTPMIDID_EXTRAS=1
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile rpm-all RTPMIDID_EXTRAS=1
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile mpc-all
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile clap-all
	@$(MAKE) -f $(PACKAGING_DIR)/Makefile _collect-publish

# Collect main rtpmidid packages for publishing
# Only collects the main package (rtpmidid), not libraries, dev, dbgsym or
# source packages. All files are placed in a single directory with distro and
# arch in the filename.
_collect-publish:
	@echo "Collecting main rtpmidid packages for publishing..."
	@if ! command -v dpkg-deb >/dev/null 2>&1; then \
		echo "ERROR: dpkg-deb is required to collect and verify .deb packages" >&2; \
		exit 1; \
	fi
	@rm -rf $(PUBLISH_DIR); \
	mkdir -p $(PUBLISH_DIR); \
	\
	# Process DEB packages: read the control metadata instead of parsing the \
	# filename, and refuse to collect a package whose architecture does not \
	# match the directory it was built for. Otherwise a wrong-arch .deb gets \
	# silently renamed into something like \
	# rtpmidid-debian-trixie-arm64-..._armhf.deb. \
	for distro in $(DEB_DISTROS); do \
		for arch in $(DEB_ARCHES); do \
			dist_dir=$(RELEASES_DIR)/$$distro/$$arch; \
			[ -d $$dist_dir ] || continue; \
			main_pkg=""; \
			for deb in $$dist_dir/rtpmidid_*.deb; do \
				[ -f "$$deb" ] || continue; \
				deb_pkg=$$(dpkg-deb -f "$$deb" Package 2>/dev/null); \
				[ "$$deb_pkg" = "rtpmidid" ] || continue; \
				deb_arch=$$(dpkg-deb -f "$$deb" Architecture 2>/dev/null); \
				if [ "$$deb_arch" != "$$arch" ]; then \
					echo "ERROR: $$deb has Architecture $$deb_arch, expected $$arch" >&2; \
					exit 1; \
				fi; \
				if [ -n "$$main_pkg" ]; then \
					echo "ERROR: multiple rtpmidid .deb files for $$distro/$$arch: $$main_pkg and $$deb" >&2; \
					exit 1; \
				fi; \
				main_pkg=$$deb; \
			done; \
			if [ -n "$$main_pkg" ]; then \
				version=$$(dpkg-deb -f "$$main_pkg" Version 2>/dev/null); \
				if [ -z "$$version" ]; then \
					echo "ERROR: cannot read Version from $$main_pkg" >&2; \
					exit 1; \
				fi; \
				distro_safe=$$(echo $$distro | sed 's/\./_/g'); \
				new_name="rtpmidid-$$distro_safe-$$arch-$$version.deb"; \
				cp -v "$$main_pkg" $(PUBLISH_DIR)/$$new_name; \
				echo "  Collected: $$distro/$$arch -> $$new_name"; \
			fi; \
		done; \
	done; \
	\
	# Process RPM packages \
	for distro in $(RPM_DISTROS); do \
		for arch in $(RPM_ARCHES); do \
			dist_dir=$(RELEASES_DIR)/$$distro/$$arch; \
			if [ -d $$dist_dir ]; then \
				# Find main rtpmidid package (not libs, devel, or src) \
				main_pkg=$$(ls $$dist_dir/rtpmidid-*.rpm 2>/dev/null | grep -vE "\-libs\-|\-devel\-|\.src\.rpm" | head -1); \
				if [ -n "$$main_pkg" ]; then \
					# Extract filename and rename: rtpmidid-<version>-<release>.<arch>.rpm -> rtpmidid-<distro>-<arch>-<version>-<release>.rpm \
					basename_pkg=$$(basename $$main_pkg); \
					# Remove .rpm extension \
					without_ext=$$(echo $$basename_pkg | sed 's/\.rpm$$//'); \
					# Extract version-release by removing rtpmidid- prefix and .<arch> suffix \
					# Use a more robust pattern that escapes the arch properly \
					arch_pattern=".$$arch"; \
					version_release=$$(echo $$without_ext | sed 's/^rtpmidid-//' | sed "s/$$arch_pattern\$$//"); \
					# Convert dots to underscores in distro name for filename \
					distro_safe=$$(echo $$distro | sed 's/\./_/g'); \
					# Construct new filename: rtpmidid-<distro>-<arch>-<version>-<release>.rpm \
					new_name="rtpmidid-$$distro_safe-$$arch-$$version_release.rpm"; \
					cp -v $$main_pkg $(PUBLISH_DIR)/$$new_name; \
					echo "  Collected: $$distro/$$arch -> $$new_name"; \
				fi; \
			fi; \
		done; \
	done; \
	\
	# Process CLAP plugins: already named rtpmidid-<version>-clap-<arch>.clap \
	for arch in $(CLAP_ARCHES); do \
		dist_dir=$(RELEASES_DIR)/clap-$$arch; \
		for plugin in $$dist_dir/rtpmidid-*-clap-$$arch.clap; do \
			[ -f "$$plugin" ] || continue; \
			cp -v "$$plugin" $(PUBLISH_DIR)/; \
			echo "  Collected: clap/$$arch -> $$(basename $$plugin)"; \
		done; \
	done; \
	\
	# Process MPC zips: already named rtpmidid-<version>-mpc-<arch>.zip \
	for arch in $(MPC_ARCHES); do \
		dist_dir=$(RELEASES_DIR)/mpc-$$arch; \
		for archive in $$dist_dir/rtpmidid-*-mpc-$$arch.zip; do \
			[ -f "$$archive" ] || continue; \
			cp -v "$$archive" $(PUBLISH_DIR)/; \
			echo "  Collected: mpc/$$arch -> $$(basename $$archive)"; \
		done; \
	done; \
	\
	echo ""; \
	echo "Packages ready for publishing in: $(PUBLISH_DIR)"; \
	echo "  All packages in single directory with distro and arch in filename"

clean:
	rm -rf $(RELEASES_DIR)
	rm -rf $(PUBLISH_DIR)