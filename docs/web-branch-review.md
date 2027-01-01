# Web branch review — findings and remediation backlog

Review of branch `web` against `master` (`10` commits, `8fb67a3` tip).
Working document: tick items off as they are fixed, keep the "Verified by"
entry updated with the test/check that proves it.

## Baseline (at time of review)

- `cd build && cmake --build . -j8` — succeeds.
- `cd build && ctest --output-on-failure` — 22/22 passing.
- `clang-format --dry-run -Werror` on all new/changed C++ files — clean.
- `git diff --stat master...HEAD` — 41 files, ~16.9k insertions, of which
  `third_party/cpp-httplib/httplib.h` is ~12.3k.

## Scores (0–10; for *invasiveness*, higher = more invasive; for *security risks*, higher = safer)

| Dimension | Score | One-line reason |
|---|---:|---|
| Usefulness | 8 | Real management API + UI, device export/import, peer telemetry, shared command registry. |
| Invasiveness | 5 | Mostly additive, but changes control-socket semantics, enables TCP listener by default, adds `libcrypto` and vendors `httplib.h`. |
| Security risks | 5 | Good loopback/auth/size defaults, undermined by known default credentials, plain HTTP Basic auth, GET side effects. |
| User friendliness | 6 | Good URL/UI/docs, but static assets break in packaged runs and default credentials must be changed. |
| Test coverage | 7 | Solid queue/device/HTTP-auth tests, gaps in most REST routes and negative paths. |
| Code quality | 6 | Good registry refactor, but duplicated routing, file-scope globals, 1076-line command module, brittle error mapping. |

---

## P0 — Security and packaging must-fix

### SEC-1: Replace known default credentials / force explicit opt-in
- **Location:** `src/settings.hpp:48-52`, `default.ini`, `docs/API.md`.
- **Problem:** `admin` / `rtpmidid` is compiled in and documented. Loopback bind
  mitigates, but `--web-address 0.0.0.0` (documented) exposes a known password.
- **Fix options (pick one):**
  1. Ship no default user; refuse to start web API (or warn loudly and only
     bind loopback) until `[web.user]` is configured.
  2. Generate a random password on first start and log it once; require change.
- **Also:** warn at startup when a known/weak password hash is in use, and when
  binding to a non-loopback address.
- **Verified by:** test that no default credential authenticates on a fresh
  config; test that non-loopback bind without explicit users warns/refuses.

### SEC-2: Do not expose mutating commands over GET
- **Location:** `src/web.cpp:300` (`svr.Get(path, ...)` registered for every
  command in `control_commands()`).
- **Problem:** Every command — including `router.remove`, `device.export`,
  `device.unexport`, `connect`, `mdns.remove`, `export.rawmidi` — is reachable
  via GET with query params. Violates HTTP semantics; CSRF/prefetch/link-scanner
  risk with cached Basic credentials. Query strings also end up in logs.
- **Fix:** Mark commands read-only (`status`, `help`, `list`, discovery) or add
  a `read_only` flag to `control_command_t`; register GET only for those. Keep
  POST for everything else. Reject query-based parameters on mutating routes.
- **Verified by:** test that GET on a mutating route returns 405 (or 404) and
  does not mutate; GET on `list`/`status`/`help` still works.

### SEC-3: Harden the HTTP auth transport and password scheme
- **Location:** `src/web.cpp` (`check_password`, `is_authorized`,
  `decode_basic_auth`), `docs/API.md`.
- **Problems:**
  - Basic auth over plain HTTP; no TLS (even optional self-signed/cert/key
    config) — credentials sniffable on LAN.
  - `sha256:NONCE:hash` is a fast unsalted KDF; per-user salt is manual and
    unversioned. Consider iterative KDF (PBKDF2/argon2 via OpenSSL) with a
    version prefix while keeping `sha256:` backward-compatible.
  - No brute-force delay/lockout on failed auth.
  - `constant_time_equal` returns early on length mismatch (minor length leak).
- **Fix:** add optional TLS config; versioned KDF (`pbkdf2-sha256:...`); small
  sleep/rate-limit on auth failures; compare fixed-length digests only.
- **Verified by:** unit tests for password parsing/verification (valid,
  invalid, clear-text, new KDF), failed-auth throttling, and TLS wiring.

### SEC-4: Swagger CDN script hardening
- **Location:** `www/swagger.html`.
- **Problem:** Loads `unpkg` scripts without `integrity`/`crossorigin`, and no
  CSP. Supply-chain exposure when `web_swagger=true` (default off).
- **Fix:** add SRI hashes + `crossorigin="anonymous"` (or vendor assets);
  document the dependency.
- **Verified by:** manual check / asset hash test if vendored.

### PKG-1: Static UI/OpenAPI/Swagger work only from repo CWD
- **Location:** `src/web.cpp` asset routes (`openapi.yaml`, `swagger.html`,
  `www/ui`), `src/settings.hpp` (`web_root`), `src/ini.cpp`, `src/argv.cpp`.
- **Problem:** paths were relative to CWD. Debian unit has
  `WorkingDirectory=/run/rtpmidid/` and no packaging rule installed `www/`, so
  `/ui/`, `/openapi.yaml`, `/swagger/` all 404 in installed deployments.
- **Fix:**
  - [x] Added `web_root` setting (`[general] web_root` / `--web-root`), default
    `www` (relative to CWD, so manual runs in the source tree work).
  - [x] All asset routes resolve against `settings.web_root`; startup logs the
    resolved root and warns when the UI directory is missing.
  - [x] `make install-rtpmidid` installs `www/.` into
    `$(PREFIX)/share/rtpmidid/` and writes the installed `default.ini` with
    `web_root` pointing at that runtime path; repo `default.ini` targets
    `/usr/share/rtpmidid`.
  - [x] `make run`/`run-gdb`/`run-valgrind` pass `--web-root www` so the source
    tree keeps working.
  - [x] Packaging updated: Debian `usr/share/rtpmidid`, RPM
    `%{_datadir}/rtpmidid`, Docker image copies `www` to `/usr/share/rtpmidid`,
    MPC payload ships `share/rtpmidid` and passes `--web-root`.
- **Verified by:** tests for `web_root` ini/argv parsing and static asset
  serving; `make install-rtpmidid` staging check from a non-source CWD.

### PKG-2: Declare the OpenSSL dependency properly
- **Location:** `src/CMakeLists.txt:35` (`target_link_libraries(... crypto)`),
  `debian/control` (no `libssl-dev` in `Build-Depends`).
- **Problem:** bare `crypto` bypasses CMake's `find_package(OpenSSL)` imported
  target and exportability; clean Debian build may not install `libssl-dev`.
  `PUBLIC` also unnecessarily propagates the dependency to all consumers.
- **Fix:** `find_package(OpenSSL REQUIRED)` + `OpenSSL::Crypto` (PRIVATE if
  only used internally); add `libssl-dev` to `Build-Depends`; verify package
  build in a clean environment (cowbuilder/container).
- **Verified by:** clean-tree/container Debian build succeeds; `ldd` shows
  expected `libcrypto` runtime dependency.

---

## P1 — Correctness, compatibility, and architecture

### COMPAT-1: Restore backward-compatible control-socket commands
- **Location:** `src/control_commands.cpp:941-965` (`connect`),
  `router.remove`, `mdns.remove`, `export.rawmidi`, `router.connect/disconnect`.
- **Problems:**
  - `connect` no longer accepts the old 2/3-arg positional or
    `{name,hostname,port}` forms (`connect Name Host Port` breaks).
  - Several commands changed result from string `"ok"` to `{"ok":true}`.
- **Fix:** accept both old and new address forms in `connect` (deprecation
  warning); decide on a stable response shape (document it) and keep the Unix
  socket compatible with existing `rtpmidid-cli.py`/scripts, or bump/document
  a control protocol version.
- **Verified by:** tests covering old `connect` forms and response shapes over
  `control_socket_t::parse_command` and HTTP.

### CQ-1: Eliminate duplicated route implementations
- **Location:** `src/web.cpp` `install_routes` and `web_api_t::route`.
- **Problem:** `route()` is a second hand-maintained dispatcher used by
  `test_web_routes`; it bypasses auth and returns different statuses. Tests can
  pass while real HTTP routing diverges.
- **Fix:** make tests go through the real `httplib::Server` (as
  `test_web_http_routes_through_poller` already does) or factor one pure
  dispatch function shared by both. Remove `route()` once tests use HTTP.
- **Progress:**
  - [x] Removed `web_api_t::route()` and the route-only query-string JSON
    helper; `test_web_routes` now drives the real HTTP server.
- **Verified by:** `route()` gone; all web tests perform real HTTP requests.

### CQ-2: Remove file-scope globals / singleton server state
- **Location:** `src/web.cpp:80-82` (`server`, unused `test_server`,
  `bound_port`).
- **Problem:** `web_api_t` instances share global state; destruction of one
  stops another; multi-instance tests can interfere; `test_server` and
  `bound_port` are dead. Also `web_api_t` holds `std::thread` and returns early
  on bind failure without a clear status.
- **Fix:** move `server` into `web_api_t` (it is a member-worthy
  `unique_ptr<httplib::Server>`); remove unused globals; make startup failure
  observable (exception or `is_running()`), and only log "Web API ready" when
  bound. Update `main.cpp` accordingly.
- **Verified by:** test constructing two `web_api_t` instances on different
  ports; test bind failure reports failure.

### BUG-1: Error-to-status mapping by substring is brittle
- **Location:** `src/web.cpp:109-115` (`status_for_error`).
- **Problem:** 404 is inferred from error text containing `"Unknown"` or
  `"not found"`; any error message wording change silently maps to 400/500.
- **Fix:** return structured errors from commands (`{"error": ..., "code": ...}`
  or C++ result type with an explicit error code), and map codes to HTTP
  statuses in one place.
- **Verified by:** tests asserting statuses for unknown peer/device, bad
  params, internal errors, with distinct messages.

### CQ-3: Break up `control_commands.cpp`
- **Location:** `src/control_commands.cpp` (was 1076 lines).
- **Problem:** discovery, export/import, address parsing, and command
  registration live in one anonymous-namespace monolith with duplicated
  matching/serialization helpers and weak validation (`params["from"]`
  throwing on missing keys, `std::string` substring `matches_type`).
- **Fix:** split into cohesive units (e.g. `device_list.cpp`,
  `device_export.cpp`, `connect_parser.cpp`, command registry), share one
  JSON-param validation helper, and use exact enum/type matching. Prefer
  returning errors over relying on exceptions for user input.
- **Progress:**
  - [x] Extracted the monolith into focused modules:
    - `src/control_commands.cpp` (218 lines): command registry, dispatcher,
      status/help and thin adapter lambdas.
    - `src/device_list.{hpp,cpp}` (563 lines): device discovery, export-state
      inspection, entry lookup and `list`.
    - `src/device_commands.{hpp,cpp}` (364 lines): export/unexport/import/
      disconnect actions, `export_rawmidi`, address parsing and
      `connect_remote_peer`.
    - `src/json_helpers.{hpp,cpp}` (51 lines): shared `maybe_string` /
      `json_to_string` coercion helpers.
    - `CMakeLists.txt` updated; all 22 test suites pass and changed files are
      clang-format clean.
  - [ ] Replace `params["from"]`-style implicit lookups with a shared
    validation helper that returns errors instead of throwing.
  - [ ] Replace substring `matches_type()` with exact type matching.
- **Verified by:** existing tests still pass; new unit tests for validation
  helpers and malformed params on every command.

### CQ-4: Remove `use_count`/ALSA manual-registration hacks
- **Location:** `src/local_alsa_multi_listener.cpp:79-81`,
  `src/device_commands.cpp` `device_export` (explicit
  `listener->new_alsa_connection(...)`), `src/aseq.cpp`
  `disconnect_if_connected`.
- **Problem:** Reaches into a concrete peer's public `use_count` after
  `dynamic_cast` and manually fabricates an ALSA subscription mapping to work
  around event asymmetry; fragile and can double-register or desync.
- **Fix:** encapsulate connection-tracking in the listener
  (`add_connection_without_event` / `set_exclusive_user` or a proper
  refcounted API); make `disconnect_if_connected` return/log errors usefully;
  document the ALSA asymmetry once in the code.
- **Verified by:** ALSA export/unexport tests plus test asserting repeated
  export/unexport is idempotent and leaves no stale `aseqpeers` entries.

### UX-1: Make web enablement explicit and predictable
- **Location:** `src/settings.hpp` (`web_port = 5004`), `default.ini`,
  `src/main.cpp`, `docs/API.md`.
- **Problem:** Branch turns on a new TCP listener by default (the INI line is
  commented); upgrades gain a listener with default credentials. Default port
  sharing with RTP UDP 5004 is clever but surprising when port conflicts with
  other local services.
- **Fix:** decide whether default should be disabled (`web_port=0` default) with
  explicit opt-in, or document/announce loudly at startup and in release
  notes. Ensure README/default.ini consistently reflect the real default.
- **Verified by:** test/config assertion of intended default; upgrade notes.

---

## P2 — User experience / docs

### UX-2: Better startup and failure feedback
- **Location:** `src/main.cpp`, `src/web.cpp` constructor.
- **Problem:** Bind errors only log; main continues. If assets are missing the
  UI silently 404s. Swagger `/swagger/` disabled returns JSON error to browser
  instead of readable HTML/message.
- **Fix:** surface bind failure clearly (log with host:port and remedy);
  consider non-fatal warning in status; make disabled Swagger message helpful
  (`docs/API.md` reference).
- **Verified by:** manual/automated test of bind conflict and disabled swagger
  response.

### DOC-1: OpenAPI completeness and auth documentation
- **Location:** `www/openapi.yaml`, `docs/API.md`, `web-tasks.md`.
- **Problems:**
  - No `securitySchemes` / Basic auth requirement documented in OpenAPI.
  - OpenAPI is described as `docs/openapi.yaml` in `web-tasks.md` but shipped
    at `www/openapi.yaml`.
  - OpenAPI only documents POST forms for many commands, not GET read-only
    forms (after SEC-2, document only the allowed methods).
  - `web-tasks.md` has checked items that are not actually done (e.g. request
    size limits/concurrent-client/malformed-request tests, OpenAPI sync check,
    static smoke test).
- **Fix:** add Basic auth security scheme to OpenAPI; add a test that every
  registered command route is covered in `openapi.yaml`; correct paths and
  task checkboxes.
- **Verified by:** automated route/OpenAPI coverage test; doc review.

### UX-3: Consistent GET/HTTP error semantics
- **Location:** `src/web.cpp` handlers.
- **Problems:** REST aliases return 200/201 but command routes map all errors
  to 400 except substring-matched 404; unknown methods fall through to 404
  rather than 405; `std::stoul` on path matches can throw uncaught in some
  handlers (e.g. `GET /api/v1/peers/{id}`), though regex digits bound it.
- **Fix:** dedicated 405 handling, structured codes (see BUG-1), common
  validation wrapper for path IDs and JSON parse failures.
- **Verified by:** negative-path tests (wrong method, malformed IDs, malformed
  JSON, oversized body).

---

## P3 — Test coverage gaps

### TEST-1: Cover the untested HTTP surface
Add tests for:
- `POST /api/v1/peers` (create valid/invalid types, missing fields,
  non-object body) and `DELETE /api/v1/peers/{id}` (200/404).
- `GET /api/v1/connections`, `POST/DELETE /api/v1/connections`.
- `GET/POST /api/v1/peer/{id}/{command}` (valid, unknown peer, unknown command,
  bad JSON).
- `GET /api/v1` discovery and `GET /api/v1/list` JSON filtering.
- Wrong username/password, `[web.user]` hashed and clear-text paths,
  multiple users.
- Static serving: `/`, redirect, `/ui/`, `/openapi.yaml`, Swagger on/off.
- `web_api_t` bind failure, shutdown with in-flight request, 504 timeout through
  `web_api_t` (queue alone is tested), concurrent clients and request-size limit
  (16 KB).
- `GET` on mutating commands rejected after SEC-2.
- Malformed JSON and missing/wrong-type query parameters.

**Verified by:** ctest suite covering the list above; assert 4xx/5xx statuses,
not only 200 bodies.

---

## Suggested order

1. SEC-1 (credentials), SEC-2 (GET mutations), PKG-1 (assets), PKG-2 (OpenSSL)
   — ship-blocking security/packaging.
2. SEC-3 (TLS/KDF/throttle), SEC-4 (SRI).
3. CQ-1 (remove `route()`), CQ-2 (no globals), BUG-1 (error codes) —
   foundation for clean tests and fixes.
4. COMPAT-1 (control compatibility), UX-1 (default exposure).
5. TEST-1 (close coverage), then finish CQ-3 (validation/exact matching) and
   CQ-4 refactors with tests green.
6. UX-2, UX-3, DOC-1 polish.

## Definition of done for this review

- Every P0/P1 item ticked with its "Verified by" test or check recorded.
- No known default credential exists in shipped defaults.
- All web tests exercise the real HTTP stack; `ctest` green.
- Packaged systemd run serves `/ui/` and `/openapi.yaml`.
- `docs/API.md`, `web-tasks.md`, `default.ini` and `www/openapi.yaml` agree
  with the implementation.
