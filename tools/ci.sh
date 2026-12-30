#!/bin/sh
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# One step of the checks, the same in GitHub's runner and in a local debian:trixie container:
#
#   tools/ci.sh deps       the packages, and the stack's Boost as Dannan at DANNAN_TAG installs it (needs root)
#   tools/ci.sh check      the header block on every source
#   tools/ci.sh release    g++, warnings as errors, the unit suite, then sdk
#   tools/ci.sh sdk        a plugin module built against the release step's installed SDK alone, and loaded
#   tools/ci.sh clang      clang, the unit suite
#   tools/ci.sh asan       AddressSanitizer and UndefinedBehaviourSanitizer
#   tools/ci.sh tsan       ThreadSanitizer
#   tools/ci.sh coverage   an lcov report of src/ in build-ci-coverage/coverage.info
#   tools/ci.sh fuzz       every fuzz target for FUZZ_SECONDS (default 60) each, with ASan and UBSan
#   tools/ci.sh dannan [n] Dannan alone, Release, into build-ci-dannan-<n> (default release), for a build of its own
#   tools/ci.sh console    the console's typecheck, unit tests and build
#   tools/ci.sh e2e        the sipp harnesses against the release step's node: run.sh (also --lua and --rtpengine), cluster.sh (also --lua), trunk.sh
#
# Each build step first builds Dannan, the stack's network layer, from its public repository at DANNAN_TAG (the pin in
# CMakeLists.txt), library only, into build-ci-dannan-<step> with the step's compiler and sanitizer: a sanitizer build
# never links an uninstrumented Dannan.
#
# JOBS sets the parallelism (default: every core). docs/testing.md has the rest.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
JOBS="${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu)}"
DANNAN_TAG="${DANNAN_TAG:-0.15.0}"
DANNAN_REPOSITORY="${DANNAN_REPOSITORY:-https://github.com/tomdionysus/dannan.git}"
cd "$ROOT"

deps() {
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq
  apt-get install -y -qq --no-install-recommends build-essential ca-certificates clang cmake curl git lcov libgtest-dev \
    libgmock-dev liblua5.4-dev libnghttp2-dev libssl-dev libyaml-cpp-dev mosquitto \
    openssl pkg-config python3 redis-server rtpengine-daemon sip-tester zlib1g-dev >/dev/null
  dannan_source
  "$ROOT/build-ci-dannan-src/tools/ci.sh" boost
}

# Dannan's source in build-ci-dannan-src, cloned once, at the tag.
dannan_source() {
  source="$ROOT/build-ci-dannan-src"
  if [ "$(git -C "$source" describe --tags --exact-match 2>/dev/null || true)" != "$DANNAN_TAG" ]; then
    rm -rf "$source"
    git clone --quiet --depth 1 --branch "$DANNAN_TAG" "$DANNAN_REPOSITORY" "$source"
  fi
}

check() {
  missing=0
  for file in $(git ls-files 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h'); do
    if ! head -n 6 "$file" | grep -q 'Copyright (C)'; then
      echo "no header block: $file"
      missing=1
    fi
  done
  [ "$missing" -eq 0 ]
}

# Builds Dannan for step <name> into build-ci-dannan-<name>, with the given CMake arguments. With a sanitizer, the
# library must carry its symbols.
dannan() {
  name="$1"
  shift
  dannan_source
  prefix="$ROOT/build-ci-dannan-$name"
  rm -rf "$prefix" "$prefix-build"
  cmake -S "$source" -B "$prefix-build" -DDANNAN_BUILD_TESTING=OFF -DDANNAN_BUILD_TOOLS=OFF -DCMAKE_INSTALL_PREFIX="$prefix" "$@" >/dev/null
  cmake --build "$prefix-build" -j"$JOBS"
  cmake --install "$prefix-build" >/dev/null
  case " $* " in
    *DANNAN_SANITIZE=address*) symbol=__asan_ ;;
    *DANNAN_SANITIZE=thread*) symbol=__tsan_ ;;
    *) symbol= ;;
  esac
  if [ -n "$symbol" ]; then
    lib=$(find "$prefix" -name 'libdannan.so.*' -type f | sort | head -n 1)
    [ "$(nm -D "$lib" | grep -c "$symbol" || true)" -gt 0 ] || { echo "not instrumented: $lib" >&2; exit 1; }
  fi
}

# Builds the test binary in build-ci-<name> with the given CMake arguments and runs it against a Redis and a broker
# of its own, so the two canonical drivers are tested and nothing else on the machine is touched.
suite() {
  name="$1"
  shift
  build="$ROOT/build-ci-$name"
  cmake -S . -B "$build" -DATHENA_BUILD_TESTING=ON -DCMAKE_PREFIX_PATH="$ROOT/build-ci-dannan-$name" "$@" >/dev/null
  cmake --build "$build" -j"$JOBS"
  # Without these the Redis and MQTT tests skip and the step still passes, 75 tests short.
  for server in redis-server redis-cli mosquitto; do
    command -v "$server" >/dev/null || { echo "ci.sh: $server is missing; run 'tools/ci.sh deps' or install it" >&2; return 1; }
  done
  redis-server --port 6399 --save '' --daemonize yes --dir "$build" >/dev/null
  mosquitto -p 1899 -d >/dev/null 2>&1
  sleep 1
  status=0
  TSAN_OPTIONS="${TSAN_OPTIONS:-} suppressions=$ROOT/build-ci-dannan-$name/share/dannan/tsan-suppressions.txt" \
    ATHENA_TEST_REDIS_URL=redis://127.0.0.1:6399 ATHENA_TEST_MQTT_URL=mqtt://127.0.0.1:1899 "$build/athenasip_tests" || status=$?
  redis-cli -p 6399 shutdown nosave >/dev/null 2>&1 || true
  pkill -f 'mosquitto -p 1899' || true
  return "$status"
}

# The sipp harness, sipp run natively (test/e2e/host.sh), against the node the release step built. Each pass's logs are
# kept in build-ci-e2e/<pass>.
e2e() {
  for tool in sipp curl openssl redis-server mosquitto python3 rtpengine; do
    command -v "$tool" >/dev/null || { echo "ci.sh: $tool is missing; run 'tools/ci.sh deps' or install it" >&2; return 1; }
  done
  [ -x "$ROOT/build-ci-release/athenasip" ] || { echo "ci.sh: no node; run 'tools/ci.sh release' first" >&2; return 1; }
  export ATHENASIP_BIN="$ROOT/build-ci-release/athenasip" ATHENASIP_LIBRARY="$ROOT/build-ci-dannan-release/lib" E2E_SIPP=native \
    E2E_RTPENGINE=native
  rm -rf "$ROOT/build-ci-e2e"
  mkdir -p "$ROOT/build-ci-e2e"
  status=0
  for pass in builtin lua rtpengine trunk cluster cluster-lua; do
    echo "== $pass"
    case "$pass" in
      builtin) test/e2e/run.sh || status=1 ;;
      lua) test/e2e/run.sh --lua || status=1 ;;
      rtpengine) test/e2e/run.sh --rtpengine || status=1 ;;
      trunk) test/e2e/trunk.sh || status=1 ;;
      cluster) test/e2e/cluster.sh || status=1 ;;
      cluster-lua) test/e2e/cluster.sh --lua || status=1 ;;
    esac
    # sipp counts a call successful when a nop follows a failed check_it, since the nop's own result replaces it. No
    # scenario has one after a check; this catches the next that does.
    if grep -l 'Failed regexp' test/e2e/results/*.err 2>/dev/null; then
      echo "ci.sh: a failed regexp in the $pass pass's .err files above" >&2
      status=1
    fi
    cp -r test/e2e/results "$ROOT/build-ci-e2e/$pass"
    rm -rf test/e2e/results
  done
  return "$status"
}

# The SDK as athenasip-dev installs it, alone: the release step's headers and AthenaSIP::plugin into build-ci-sdk,
# the sample module built against them by tests/sdk, and loaded by the release step's node.
sdk() {
  build="$ROOT/build-ci-release"
  stage="$ROOT/build-ci-sdk"
  [ -x "$build/athenasip" ] || { echo "ci.sh: no node; run 'tools/ci.sh release' first" >&2; return 1; }
  rm -rf "$stage"
  cmake --install "$build" --prefix "$stage/prefix" --component sdk >/dev/null
  version=$(sed -n 's/^project(athenasip VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
  cmake -S tests/sdk -B "$stage/build" -DCMAKE_BUILD_TYPE=Release -DATHENA_VERSION="$version" \
    -DCMAKE_PREFIX_PATH="$stage/prefix;$ROOT/build-ci-dannan-release" >/dev/null
  cmake --build "$stage/build" -j"$JOBS"
  mkdir -p "$stage/modules"
  cp "$stage/build/sample_module.so" "$stage/modules/"
  # plugins.path may be one value or a list, so it is read only from a file.
  { cat config/config.example.yaml; printf '\nplugins:\n  path: %s\n' "$stage/modules"; } >"$stage/config.yaml"
  listed=$("$build/athenasip" -c "$stage/config.yaml" --list-plugins 2>&1) || {
    echo "$listed" >&2
    return 1
  }
  echo "$listed"
  echo "$listed" | grep -q '^loaded .*(sample)' && echo "$listed" | grep -q 'push sample://' || { echo "ci.sh: the module built against the SDK did not load" >&2; return 1; }
}

case "${1:-}" in
  deps) deps ;;
  sdk) sdk ;;
  check) check ;;
  release)
    dannan release -DCMAKE_BUILD_TYPE=Release
    suite release -DCMAKE_BUILD_TYPE=Release -DATHENA_WERROR=ON
    sdk
    ;;
  clang)
    dannan clang -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
    suite clang -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
    ;;
  asan)
    dannan asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DDANNAN_SANITIZE=address
    suite asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DATHENA_SANITIZE=address
    ;;
  tsan)
    dannan tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DDANNAN_SANITIZE=thread
    suite tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DATHENA_SANITIZE=thread
    ;;
  coverage)
    dannan coverage -DCMAKE_BUILD_TYPE=Release
    suite coverage -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=--coverage -DCMAKE_EXE_LINKER_FLAGS=--coverage
    lcov --quiet --capture --directory "$ROOT/build-ci-coverage" --include "$ROOT/src/*" --output-file "$ROOT/build-ci-coverage/coverage.info" \
      --ignore-errors mismatch,inconsistent,negative
    lcov --summary "$ROOT/build-ci-coverage/coverage.info" --ignore-errors inconsistent
    ;;
  fuzz)
    build="$ROOT/build-ci-fuzz"
    dannan fuzz -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ -DDANNAN_SANITIZE=address
    cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ -DATHENA_SANITIZE=address -DATHENA_BUILD_FUZZING=ON \
      -DCMAKE_PREFIX_PATH="$ROOT/build-ci-dannan-fuzz" >/dev/null
    cmake --build "$build" -j"$JOBS"
    for target in "$build"/athenasip_fuzz_*; do
      mkdir -p "$build/corpus/$(basename "$target")"
      "$target" -max_total_time="${FUZZ_SECONDS:-60}" -max_len=8192 -print_final_stats=1 "$build/corpus/$(basename "$target")" 2>&1 | tail -n 4
    done
    ;;
  dannan) dannan "${2:-release}" -DCMAKE_BUILD_TYPE=Release ;;
  e2e) e2e ;;
  console) (cd console && npm ci --no-audit --no-fund && npm run typecheck && npm test && npm run build) ;;
  *)
    echo "usage: tools/ci.sh deps|check|release|sdk|clang|asan|tsan|coverage|fuzz|dannan [name]|console|e2e" >&2
    exit 2
    ;;
esac
