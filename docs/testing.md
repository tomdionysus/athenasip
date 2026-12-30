# AthenaSIP - Testing

| Layer | What it answers | Needs |
|---|---|---|
| [Unit tests](#unit-tests) | does the code do what the RFC says | a test build |
| [Sanitizers](#sanitizers) | is it memory- and thread-safe under the same tests | not routine, see below |
| [sipp harness](#the-sipp-harness) | does a real client on a real socket agree | a build machine (`tools/ci.sh e2e`) |
| [Interop fixture](#the-interop-fixture) | does a particular SIP client work, on every transport | Docker |
| [Browser call](#the-browser-call) | does a browser agree, with media through rtpengine | Docker, `console/` |
| [Live call](#the-live-call) | did a person hear it | a device |
| [The whole suite](#the-whole-suite) | do the node, the console and AthenaPhone agree | Docker, the sibling repositories |

A push to `develop` or `main` runs `tools/ci.sh` on GitHub ([Warnings and CI](#warnings-and-ci)); the layers that
need Docker, a device or a person are run by hand.

## Before a release

What a release needs depends on its number (the maintainer, 2026-12-01, the stack's rule):

- A minor release, `x.y.0`, gets the whole list below, once, on `develop` before it is merged
  to `main` and tagged. A finding is fixed and checked by the one step that found it; the list
  is not rerun.
- A patch release, `x.y.z`, and a branch get `tools/ci.sh release` (the build and the unit
  suite) on the build cluster. Their sanitizers run on hosted CI, whose result is read when it
  ends.

The `tools/ci.sh` steps run one at a time on a Debian 13 build machine (each starts its own
Redis and broker), in the background with one wake-up when each ends, with `ci.yml` green on
GitHub as well:

```bash
tools/ci.sh deps        # once per machine, as root: the packages, the stack's Boost among them
tools/ci.sh check
tools/ci.sh release     # the unit suite, warnings as errors, then sdk
tools/ci.sh sdk         # the sample module built against the installed SDK alone, and loaded
tools/ci.sh asan        # with UBSan and LeakSanitizer
tools/ci.sh tsan
tools/ci.sh fuzz

tools/ci.sh e2e         # run.sh and cluster.sh, each also --lua, and trunk.sh
test/e2e/run.sh --rtpengine
test/suite/run.sh
```

## The whole suite

```bash
test/suite/run.sh              # everything that runs unattended
test/suite/run.sh --no-sipp    # without the sipp harnesses
test/suite/run.sh --device     # also what needs a phone and a person
```

It runs the unit tests and the sipp harnesses, then brings the interop fixture up twice,
with direct media and relayed through coturn, and runs each sibling project's suite against
it: `npm run test:athenasip` in `console/` and `../athenaphone`
(`ATHENA_SUITE_ADMIN_REPO` and `ATHENA_SUITE_PHONE_REPO` move them). Results, with each
project's `summary.json` and the machine's load every ten seconds (`load.log`), are under `test/suite/results/`.

A project's script reads the fixture from `ATHENA_INTEROP_*` (`generated/fixture.env`),
the phase from `ATHENA_SUITE_PHASE` and where to write from `ATHENA_SUITE_RESULTS`; it
never starts or stops a container, except the node through `ATHENA_SUITE_RESTART_CMD`; and
it runs device tests only when `ATHENA_SUITE_DEVICE=1`. A project without the script is
reported, not failed.

## Unit tests

GoogleTest under `tests/`, mirroring the `src/` layout.

```bash
cmake --preset tests && cmake --build build-tests -j8
./build-tests/athenasip_tests
./build-tests/athenasip_tests --gtest_filter='ProxyMediaTest.*'   # one suite
```

Run the binary, not `ctest`: ctest starts a process per test and takes minutes to do
what the binary does in seconds.

The Redis and MQTT suites skip silently without a server. Set both variables, or the two
drivers go untested:

```bash
redis-server --port 6399 --save '' --daemonize yes
mosquitto -p 1883 -d

ATHENA_TEST_REDIS_URL=redis://127.0.0.1:6399 \
ATHENA_TEST_MQTT_URL=mqtt://127.0.0.1:1883 ./build-tests/athenasip_tests
```

Or, with neither installed, throwaway containers (Mosquitto 2 listens only on loopback
unless told otherwise, hence the two-line configuration):

```bash
printf 'listener 1883 0.0.0.0\nallow_anonymous true\n' > /tmp/mosquitto.conf
docker run -d --rm --name athena-test-redis -p 127.0.0.1:6399:6379 redis:7.4.12-alpine redis-server --save ''
docker run -d --rm --name athena-test-mqtt -p 127.0.0.1:1883:1883 \
  -v /tmp/mosquitto.conf:/mosquitto/config/mosquitto.conf:ro eclipse-mosquitto:2
# ... the run above, then
docker stop athena-test-redis athena-test-mqtt
```

Every test runs against the `builtin://` policy. `ATHENA_TEST_POLICY=lua` runs them
against the standard Lua scripts instead, which must pass the same tests:
`PolicyEquivalenceTest` does that for the proxy, registrar, dialog and core suites in a
child process, and feeds both drivers the same requests to compare their decisions. A
change to `src/policy/builtin_policy.cpp` or `scripts/athenasip/standard.lua` needs the
same change in the other.

### Writing one

Tests come from the RFCs and the SIP concepts, never from the current behaviour. Write
the test for what the standard requires, watch it fail, then fix the code.

Assert facts about this node's own configuration, never a client's labels for them. A
relayed browser candidate is recognised by its port lying in coturn's range, because
Chrome reports it as `prflx` once connectivity checks run.

Timers are injectable: use `ManualTimerSource` and advance it rather than waiting on a
real clock. RFC 3261 timer B is 64*T1, 32 seconds of real time.

## Sanitizers

```bash
cmake --preset asan && cmake --build build-asan -j8 && ./build-asan/athenasip_tests
cmake --preset tsan && cmake --build build-tsan -j8 && ./build-tsan/athenasip_tests
```

`asan` is AddressSanitizer plus UndefinedBehaviourSanitizer; `tsan` is ThreadSanitizer.
Locally they run once per release, again only to fix what that run found, and to hunt a
fault that cannot be pinned down any other way: never on a branch, after a fix or to
confirm. Day to day, reason about lifetimes and threading and run the change against a node.

No test, case or suite is run more than ten times (the maintainer, 2026-12-01). A suspected
flake is found by reading the code and made deterministic in a test (injected time, an
explicit order, a forced interleaving), never by running it until it fails.

- They take the same `ATHENA_TEST_*` variables as the plain run.
- An interrupted build can leave a stale object behind. Check the test count matches the
  `build-tests` run before believing a green result.
- With Homebrew's GoogleTest, ASan reports a false `container-overflow` inside
  GoogleTest before any test runs, because the library is not built with ASan. Run with
  `ASAN_OPTIONS=detect_container_overflow=0`.
- Boost.JSON comes from libdannan. `tools/ci.sh asan` builds Dannan at its tag with the
  same sanitizer and needs no suppression (0.14.0's gate, 2026-12-01). A build linked
  against the packaged, uninstrumented libdannan can still trip UBSan's `vptr` check on
  Boost.JSON's memory resource. Suppress it there:

  ```bash
  printf 'vptr:boost/json/*\nvptr:boost/container/*\nvptr:*memory_resource*\n' > /tmp/ubsan.supp
  UBSAN_OPTIONS=suppressions=/tmp/ubsan.supp ASAN_OPTIONS=detect_container_overflow=0 ./build-asan/athenasip_tests
  ```

## Warnings and CI

The server builds with `-Wall -Wextra` by default (`ATHENA_WARNINGS=default`).
`ATHENA_WARNINGS=strict` adds `-Wconversion`, and `ATHENA_WERROR=ON` makes either fatal.
The server's own sources are clean under strict, as of 2026-10-26; the tests are not
built with these flags yet.

```bash
cmake -S . -B build-warn -DATHENA_WARNINGS=strict -DATHENA_WERROR=ON
cmake --build build-warn --target athenasip
```

Two warnings are left out on purpose. `-Wmissing-field-initializers`: a struct here gives
every member a default and is brace-initialised by its first (`AuthDecision{Kind::Accept}`).
`-Wshadow`: of its 136 findings, 39 are a callback taking `core` from its weak pointer
again and 30 a nested Redis handler naming its `error` as the outer one does; the rest
are callbacks naming what they hand on after the thing it came from (the same request,
the answer's `sdp` where the offer's is not captured, an error code). They were read by
kind with a sample of each on 2026-10-26, and none read was a mistake. Pass `-Wshadow` in
`CMAKE_CXX_FLAGS` for that audit again.

`tools/ci.sh` holds each check as a step, the same on GitHub and in a local `debian:trixie`
container: `deps` (the packages, and the stack's Boost in `/opt/dannan/boost-1.92.0`), `check`
(the header block on every source), `release` (g++, warnings as errors, the unit suite with a
Redis and a broker of its own), `clang`, `asan`, `tsan`, `coverage` (lcov over `src/`),
`fuzz`, `console` and `e2e` (the sipp harnesses against the `release` step's node). `.github/workflows/ci.yml` runs them on a push to `develop` or `main` and
on a pull request, with `release` on arm64 as well; a change to prose alone (`TODO/`, `docs/`
apart from `docs/api/`, any Markdown) builds nothing. `codeql.yml` scans the C++ and the
console on a push to `main` and once a week. A feature branch is checked on a build machine
with the same script. The release checklist above stays the gate for what a runner cannot
reach.

## Fuzzing

One libFuzzer target per parser of untrusted bytes, under `fuzz/`: the SIP message head,
URIs, name-addrs, Authorization and Via values, URLs, rtpengine's bencode, STUN and DNS
responses. They need clang, and run with ASan and UBSan:

```bash
tools/ci.sh fuzz                   # every target, 60 seconds each
FUZZ_SECONDS=600 tools/ci.sh fuzz  # longer
```

A parser may refuse its input by returning or throwing; a crash, a hang or a read out of
bounds is a finding, and the input that caused it becomes a unit test.

## The sipp harness

sipp clients against a node, asserting what the RFCs require. The node and what it needs
run as processes on loopback addresses of their own, sipp too where it is installed; on a
build machine all of it runs as `tools/ci.sh e2e` in the trixie container, after
`tools/ci.sh release`, with each pass's logs in `build-ci-e2e/`; `--rtpengine` included,
with rtpengine from Debian's `rtpengine-daemon`. Nothing in the harness needs Docker where
sipp and rtpengine are installed. A pass fails on a "Failed regexp" in any of its `.err`
files, since sipp counts such a call successful when a `<nop>` follows the failed check.

```bash
test/e2e/run.sh                      # one node, built-in relay
test/e2e/run.sh --rtpengine          # the same, with rtpengine on the media path
test/e2e/run.sh register             # only scenarios whose name contains "register"
test/e2e/cluster.sh                  # two nodes, one Redis, one broker
test/e2e/run.sh --lua                # any of them on the standard Lua scripts
test/e2e/trunk.sh                    # trunks to sipp as a carrier
```

`--lua` runs any of them with the node on the standard Lua scripts instead of
`builtin://`, and `test/e2e/trunk.sh` runs trunks against sipp as a carrier: registering,
calling out through a challenge, failing over to a second trunk, and a call in.

Logs land in `test/e2e/results/`. [`test/e2e/README.md`](../test/e2e/README.md) has the
scenarios, what each proves and how to add one.

## The interop fixture

A node to point a real SIP client at.

```bash
test/interop/up.sh                      # loopback, built-in relay
test/interop/up.sh --rtpengine          # this host's LAN address, rtpengine and coturn
test/interop/up.sh --rtpengine --admin  # and serve the admin client's softphone
test/interop/up.sh down

test/interop/smoke.py --host <address>  # REGISTER on udp, tcp, tls and ws
test/interop/media-stats.py --watch     # rtpengine's counters during a call
```

Run `smoke.py` before blaming a client: if it passes and the client does not, the
difference is in the client. [`test/interop/README.md`](../test/interop/README.md) has
the ports, the subscribers and the environment variables.

## The browser call

```bash
test/interop/browser.sh          # both phases, then take the fixture down
test/interop/browser.sh --keep   # leave the fixture up afterwards
test/interop/browser.sh --direct # only direct media
test/interop/browser.sh --relay  # only media relayed through coturn
```

Two headless Chromium contexts register, call each other through rtpengine and check
their own media counters. The page and the Playwright spec live in `console/`;
`browser.sh` owns the fixture and passes its environment to the spec. See
[`test/interop/README.md`](../test/interop/README.md#the-browser-call).

`e2e/phone-call.spec.ts` in `console/` is the same browser calling a real
phone, with video, through whatever node it is pointed at. Somebody has to answer the
phone.

## The live call

A browser calls a SIP phone on a real device and a person listens.
[`test/interop/UAT.md`](../test/interop/UAT.md) is the script.
