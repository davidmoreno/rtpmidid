%global debug_package %{nil}
%bcond_with extras

Name:           rtpmidid
Version:        26.12
Release:        1%{?dist}
Summary:        Real Time Protocol Musical Instrument Digital Interface Daemon (RTP-MIDI)
License:        GPLv2+ and LGPLv2+
URL:            https://github.com/davidmoreno/rtpmidid
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  gcc-c++
BuildRequires:  avahi-devel
BuildRequires:  alsa-lib-devel
BuildRequires:  openssl-devel
BuildRequires:  python3
BuildRequires:  pandoc
BuildRequires:  git
BuildRequires:  systemd-rpm-macros

Requires:       python3
Requires:       avahi
Requires:       alsa-lib

%description
rtpmidid allows you to share ALSA sequencer devices on the network using RTP
MIDI, and import other network shared RTP MIDI devices.

rtpmidid is an user daemon, and when a RTP MIDI device is announced using mDNS
(also known as Zeroconf, Avahi, and multicast DNS) it exposes this ALSA
sequencer port.

%if %{with extras}
%package libs
Summary:        RTP MIDI library
Requires:       %{name} = %{version}-%{release}

%description libs
rtpmidid allows you to share ALSA sequencer devices on the network using RTP
MIDI, and import other network shared RTP MIDI devices.

This package provides the shared library for rtpmidi which allows you to
integrate RTP MIDI in your application.

%package devel
Summary:        RTP MIDI library development files
Requires:       %{name}-libs = %{version}-%{release}

%description devel
rtpmidid allows you to share ALSA sequencer devices on the network using RTP
MIDI, and import other network shared RTP MIDI devices.

This package provides the development headers to librtpmidid.
%endif

%prep
%setup -q

%build
make build-deb RTPMIDID_EXTRAS=%{with extras}

%install
rm -rf %{buildroot}

# Install main package
make install-rtpmidid DESTDIR=%{buildroot} SYSCONFDIR=%{_sysconfdir} PREFIX=%{_prefix}

%if %{with extras}
# Install library packages
make install-librtpmidid0 DESTDIR=%{buildroot} SYSCONFDIR=%{_sysconfdir} PREFIX=%{_prefix}
make install-librtpmidid0-dev DESTDIR=%{buildroot} SYSCONFDIR=%{_sysconfdir} PREFIX=%{_prefix}
%endif

# Move systemd service to correct location
if [ -d %{buildroot}%{_sysconfdir}/systemd ]; then
    mkdir -p %{buildroot}%{_unitdir}
    mv %{buildroot}%{_sysconfdir}/systemd/system/* %{buildroot}%{_unitdir}/ 2>/dev/null || true
    rm -rf %{buildroot}%{_sysconfdir}/systemd
fi

%if %{with extras}
# Move libraries to correct libdir (lib64 on x86_64, lib on other arches)
if [ -d %{buildroot}/usr/lib ] && [ "%{_libdir}" != "/usr/lib" ]; then
    mkdir -p %{buildroot}%{_libdir}
    mv %{buildroot}/usr/lib/lib*.so* %{buildroot}%{_libdir}/ 2>/dev/null || true
    mv %{buildroot}/usr/lib/lib*.a %{buildroot}%{_libdir}/ 2>/dev/null || true
fi
%endif

# Ensure rtpmidid-cli is executable
chmod +x %{buildroot}%{_bindir}/rtpmidid-cli

%files
%{_bindir}/rtpmidid
%attr(0755, root, root) %{_bindir}/rtpmidid-cli
%{_unitdir}/rtpmidid.service
%config(noreplace) %{_sysconfdir}/rtpmidid/default.ini
%{_mandir}/man1/rtpmidid.1*
%{_mandir}/man1/rtpmidid-cli.1*
%{_docdir}/rtpmidid/README.md
%{_docdir}/rtpmidid/LICENSE.txt
%{_datadir}/rtpmidid

%if %{with extras}
%files libs
%{_libdir}/librtpmidid.so.*
%{_docdir}/librtpmidid0/*

%files devel
%{_libdir}/lib*.so
%{_libdir}/lib*.a
%{_includedir}/rtpmidid
%{_docdir}/librtpmidid0-dev/*
%endif

%changelog
* Mon Dec 21 2026 David Moreno <dmoreno@coralbits.com> - 26.12-1
- RTP-MIDI recovery journal (RFC 6295 Chapter N): repair lost NoteOn/NoteOff from the peer's journal, only when a sequence gap is detected, so in-order packets no longer replay notes
- Journal the outgoing stream (N-active note state per channel and note) with closed-loop checkpoints from the 'RS' feedback, respecting the packet size cap and the N-active resets (CC 120/123-127, System Reset, GM/GM2/DLS SysEx)
- Periodic 'RS' receiver feedback with the 32-bit extended sequence number, and guard packets (100 ms backing off to 1 s) while the peer has not confirmed our journal; the guard episode ends when the peer confirms its first guard, fixing endless retransmission against peers whose report lags (Roland JUPITER-Xm)
- Fixed 'RS' feedback sequence parsing, which read 16 bits at the wrong offset and always reported 0
- Silence sounding notes when a peer says goodbye (BY/NO) or ends a session, and restart the stream when the remote changes its SSRC on the same connection
- Expose recovery journal counters (received, repaired, skipped, losses, unknown notes) and warn, rate limited, when a journal repairs a note we never saw as sounding
- ALSA sequencer SysEx spanning several 256-octet events (#113) is reassembled and segmented per RFC 6295 section 3.3, without losing octets or crashing on one- or two-octet events
- Send long SysEx in 1022-octet segments, one packet each, staying under the MTU and inside the 4 kB packet buffer; queue [rawmidi] writes so long dumps are not truncated by the non-blocking device
- MIDI normalizer handles System Real-Time and System Common messages: MIDI clock (0xF8) no longer stalls the parser and swallows the notes after it (#149)
- Identify a peer by source IP and control port as well as its initiator token, so a retry from a new source port completes instead of going to the old address (#143), and do not announce CONNECTED twice for the same peer
- Keep peer timer deadlines across peer vector moves, reap half-open handshakes after 5 s, and use the full 32 bits for the local SSRC
- Fix memory bugs: use-after-free in peer move assignment and when a callback destroys a signal's owner, and timer callbacks destroyed while still running (one-shot timers are removed before being called)
- Do not repeat the ALSA client name in exported device names ("JUPITER-Xm MIDI 1" instead of "JUPITER-Xm-JUPITER-Xm MIDI 1")
- Fix the alsa_hw_auto_export name regexes: they use whole-name regex_match, so "(System|Timer|Announce)" never matched and the ALSA System client was exported; the default now wraps the alternatives in .*
- New address_from_mdns option in [rtpmidi_discover] to connect through the address mDNS resolved, for hosts without nss-mdns
- --version works without a value, and `make run` enables debug logging by default
- Akai MPC standalone packages: a zip built in Docker with cached payload, an installer, bundled avahi and systemd units (no package manager on the device)
- Debian bookworm packaging, and a single generic Fedora Dockerfile taking FEDORA_VERSION, with host distro/arch defaults for `make deb` and `make rpm`
- Package builds pass the version in RTPMIDID_VERSION so the daemon reports its real version, and version detection works in git worktrees
- Removed per-packet feedback and guard logging (guard episodes still log once at DEBUG)
- Local copies of RFC 6295/4696/3550 under docs/rfcs, recovery journal spec in docs/architecture/recovery-journal.md, and AGENTS.md working notes
- Many more tests: recovery journal codec, receiver, sender and timers, ALSA SysEx chunking, raw MIDI writes, server peer timeouts, and signal/timer lifetimes

* Tue Jan 06 2026 David Moreno <dmoreno@coralbits.com> - 26.01-1
- Docker support: Added Dockerfile, docker-compose, and comprehensive Docker documentation
- RPM package support: Full support for building RPM packages with multi-distro and multi-arch support (including riscv64)
- Log level configuration: New CMake option to set log level at compile time (1=debug, 2=info, 3=warning, 4=error)
- Fixed ALSA listener cleanup to avoid double removal and invalid peer access
- Improved error handling in control socket with robust client removal and better JSON parsing
- Fixed hardware auto-announce: corrected regex checks and fixed sending data from network to ALSA
- Fixed incorrect time unit in log output
- Added missing build dependency (ninja)
- Updated README with Docker usage instructions and packaging documentation
- Improved packaging system with new targets for Docker-based builds

* Sun Dec 15 2024 David Moreno <dmoreno@coralbits.com> - 24.12-1
- Raw MIDI devices - Can configure them in the ini file, command line or cli util.
- Optionally use std::format instead of fmt library, where available.
- Improvements to the TUI.
- Improvements to the INI configuration file: rawmidi devices, can set local UDP port for clients. Use regex for auto add to the autodiscover and announcement (positive and negative)
- More tests.

* Tue Dec 05 2023 David Moreno <dmoreno@coralbits.com> - 23.12b2-1
- Packaging fixes
- Compiles with newest libfmt
- No mallocs on the hot path
- Fixes connecting. Improved timeouts.

* Tue Oct 24 2023 David Moreno <dmoreno@coralbits.com> - 23.10b1-1
- New midirouter implementation
- Accepts an ini file as initial configuration.
- Control socket is more powerful and complete.

* Thu Nov 04 2021 David Moreno <dmoreno@coralbits.com> - 21.11-1
- Several MIDI packets in a single packet. This solves several issues with third party implementations.
- Resassembly of SysEx packages
- Internal improvements
- More tests
- Log colors only on terminals
- Parsing or Real Time Events
- Moved mdns_rtpmidi into the library

* Fri Jul 23 2021 David Moreno <dmoreno@coralbits.com> - 21.07-1
- Bugfix: bad ordering of events
- More MIDI events
- Bad acess initiator / ssrc
- Bigger buffer size for sysex

* Sat Jul 11 2020 David Moreno <dmoreno@coralbits.com> - 20.07-1
- Improved Mac OS and iOS support
- Control CLI
- LGPL2.1 Library
- Improved stability

* Sun Apr 05 2020 David Moreno <dmoreno@coralbits.com> - 20.04.5-1
- Initial Release.


