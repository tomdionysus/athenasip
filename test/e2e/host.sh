#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# Sourced by the harnesses. Nodes run as processes on the machine, each bound to a loopback address of its own;
# sipp, and rtpengine where a harness uses it, run from their images one container at a time on the host's
# network. Nothing is installed and no Compose is needed (the maintainer, 2026-11-20: the harnesses use the build
# cluster as the other projects do).
#
# The configurations under test/e2e keep the addresses they were written with, 172.31.0.x, and are rendered for
# the run: 172.31.0.x becomes ${E2E_NET}x, a wildcard bind becomes the node's own address, and /cluster/ the
# directory the cluster's certificates were made in.
#
#   ATHENASIP_BIN       the node binary (default: build-ci-release/athenasip, then build/athenasip)
#   ATHENASIP_LIBRARY   a directory to put on LD_LIBRARY_PATH for it, for a libdannan not installed
#   E2E_NET             the loopback prefix (default 127.31.0.)

E2E_NET="${E2E_NET:-127.31.0.}"
E2E_WORK="test/e2e/work"
E2E_LABEL="athenasip-e2e"
SIPP_IMAGE="athenasip-e2e-sipp"

if [ -z "${ATHENASIP_BIN:-}" ]; then
  for candidate in build-ci-release/athenasip build/athenasip; do
    if [ -x "${candidate}" ]; then
      ATHENASIP_BIN="${candidate}"
      break
    fi
  done
fi
[ -n "${ATHENASIP_BIN:-}" ] && [ -x "${ATHENASIP_BIN}" ] || {
  echo "No node binary: build one (tools/ci.sh release) or set ATHENASIP_BIN."
  exit 1
}
ATHENASIP_BIN="$(cd "$(dirname "${ATHENASIP_BIN}")" && pwd)/$(basename "${ATHENASIP_BIN}")"

# A harness address: e2e_address 10 is ${E2E_NET}10.
e2e_address() { printf '%s%s' "${E2E_NET}" "$1"; }

e2e_begin() {
  e2e_end
  rm -rf "${E2E_WORK}"
  mkdir -p "${E2E_WORK}" "${RESULTS}"
  docker build -q -t "${SIPP_IMAGE}" -f test/e2e/Dockerfile.sipp test/e2e >/dev/null
}

# Every node and container this run started.
e2e_end() {
  for pidfile in "${E2E_WORK}"/*/pid; do
    [ -f "${pidfile}" ] || continue
    kill "$(cat "${pidfile}")" 2>/dev/null || true
  done
  docker ps -aq --filter "label=${E2E_LABEL}" | xargs -r docker rm -f >/dev/null 2>&1 || true
}

# node_start <name> <address> <configuration directory> [argument...]
#
# Renders the directory's config.yaml for the address and starts the node in the background, its log in
# ${RESULTS}/<name>.log. Its standard input is ${E2E_WORK}/<name>/stdin when that exists (a password for
# --add-user), and nothing otherwise.
node_start() {
  name="$1"
  address="$2"
  source_dir="$3"
  shift 3
  work="${E2E_WORK}/${name}"
  mkdir -p "${work}"
  sed -e "s/172\.31\.0\./${E2E_NET}/g" \
      -e "s/0\.0\.0\.0/${address}/g" \
      -e "s|/cluster/|$(pwd)/${E2E_WORK}/cluster/|g" \
      "${source_dir}/config.yaml" >"${work}/config.yaml"
  [ -f "${work}/stdin" ] || : >"${work}/stdin"
  LD_LIBRARY_PATH="${ATHENASIP_LIBRARY:-}${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}" \
    nice -n 19 "${ATHENASIP_BIN}" --config "${work}/config.yaml" "$@" <"${work}/stdin" >"${RESULTS}/${name}.log" 2>&1 &
  echo $! >"${work}/pid"
}

# node_stop <name> [signal]
node_stop() {
  pidfile="${E2E_WORK}/$1/pid"
  [ -f "${pidfile}" ] || return 0
  kill "-${2:-TERM}" "$(cat "${pidfile}")" 2>/dev/null || true
  for _ in $(seq 1 20); do
    kill -0 "$(cat "${pidfile}")" 2>/dev/null || break
    sleep 0.5
  done
  rm -f "${pidfile}"
}

# node_healthy <health URL> <name>: waits up to a minute.
node_healthy() {
  for _ in $(seq 1 60); do
    curl -fsS "$1" >/dev/null 2>&1 && return 0
    pidfile="${E2E_WORK}/$2/pid"
    if [ -f "${pidfile}" ] && ! kill -0 "$(cat "${pidfile}")" 2>/dev/null; then
      echo "$2 exited; the end of ${RESULTS}/$2.log:"
      tail -20 "${RESULTS}/$2.log"
      return 1
    fi
    sleep 1
  done
  echo "$2 never became healthy; the end of ${RESULTS}/$2.log:"
  tail -20 "${RESULTS}/$2.log"
  return 1
}

# One container on the host's network, the harness's files at /e2e and the results at /results.
e2e_container() {
  docker run --network host --userns host --label "${E2E_LABEL}=1" \
    -v "$(pwd)/test/e2e:/e2e:ro" -v "$(pwd)/${RESULTS}:/results" "$@"
}

# sipp <address> [argument...]: one sipp run from that address, in the foreground.
sipp() {
  address="$1"
  shift
  e2e_container --rm "${SIPP_IMAGE}" -i "${address}" "$@"
}

# sipp_start <name> <address> [argument...]: the same in the background, in a container of that name;
# sipp_wait <name> <log> gives its exit status and keeps its output in <log>.
sipp_start() {
  name="$1"
  address="$2"
  shift 2
  docker rm -f "${name}" >/dev/null 2>&1 || true
  e2e_container -d --name "${name}" "${SIPP_IMAGE}" -i "${address}" "$@" >/dev/null
}

sipp_wait() {
  status=$(docker wait "$1" 2>/dev/null || echo 1)
  docker logs "$1" >"$2" 2>&1 || true
  docker rm -f "$1" >/dev/null 2>&1 || true
  return "${status}"
}

# sipp_stop <name> <log>: for a run that is still waiting when the harness is done with it.
sipp_stop() {
  docker logs "$1" >"$2" 2>&1 || true
  docker rm -f "$1" >/dev/null 2>&1 || true
}
