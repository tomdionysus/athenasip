#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# Sourced by the harnesses. Nodes run as processes on the machine, each bound to a loopback address of its own;
# sipp runs as a process too where it is installed (tools/ci.sh e2e, in the build container), and otherwise from
# its image one container at a time on the host's network, as rtpengine does where a harness uses it. No Compose is
# needed (the maintainer, 2026-11-20: the harnesses use the build cluster as the other projects do).
#
# The configurations under test/e2e keep the addresses they were written with, 172.31.0.x, and are rendered for
# the run: 172.31.0.x becomes ${E2E_NET}x, a wildcard bind becomes the node's own address, and /cluster/ the
# directory the cluster's certificates were made in.
#
#   ATHENASIP_BIN       the node binary (default: build-ci-release/athenasip, then build/athenasip)
#   ATHENASIP_LIBRARY   a directory to put on LD_LIBRARY_PATH for it, for a libdannan not installed
#   E2E_NET             the loopback prefix (default 127.31.0.)
#   E2E_SIPP            native or image (default: native when sipp is on the path)
#
# The harnesses name the scenarios under /e2e and the results under /results, the image's mounts; run natively,
# those paths are taken to test/e2e and ${RESULTS} here.

E2E_NET="${E2E_NET:-127.31.0.}"
E2E_WORK="test/e2e/work"
E2E_LABEL="athenasip-e2e"
SIPP_IMAGE="athenasip-e2e-sipp"
E2E_ROOT="$(pwd)"

# Decided before the sipp function below exists, and kept for a harness that sources this again.
if [ -z "${E2E_SIPP:-}" ]; then
  if command -v sipp >/dev/null 2>&1; then E2E_SIPP=native; else E2E_SIPP=image; fi
fi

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
  [ "${E2E_SIPP}" = "native" ] && return 0
  docker build -q -t "${SIPP_IMAGE}" -f test/e2e/Dockerfile.sipp test/e2e >/dev/null
}

# Every node and container this run started. It waits for the nodes to exit, up to ten seconds each: a run started
# straight after this one binds the same ports.
e2e_end() {
  for _e2e_pidfile in "${E2E_WORK}"/*/pid; do
    [ -f "${_e2e_pidfile}" ] || continue
    kill "$(cat "${_e2e_pidfile}")" 2>/dev/null || true
  done
  for _e2e_pidfile in "${E2E_WORK}"/*/pid; do
    [ -f "${_e2e_pidfile}" ] || continue
    for _ in $(seq 1 20); do
      kill -0 "$(cat "${_e2e_pidfile}")" 2>/dev/null || break
      sleep 0.5
    done
    rm -f "${_e2e_pidfile}"
  done
  for _e2e_pidfile in "${E2E_WORK}"/sipp-*.pid; do
    [ -f "${_e2e_pidfile}" ] || continue
    kill "$(cat "${_e2e_pidfile}")" 2>/dev/null || true
    rm -f "${_e2e_pidfile}"
  done
  command -v docker >/dev/null 2>&1 || return 0
  docker ps -aq --filter "label=${E2E_LABEL}" | xargs -r docker rm -f >/dev/null 2>&1 || true
}

# node_start <name> <address> <configuration directory> [argument...]
#
# Renders the directory's config.yaml for the address and starts the node in the background, its log in
# ${RESULTS}/<name>.log. Its standard input is ${E2E_WORK}/<name>/stdin when that exists (a password for
# --add-user), and nothing otherwise.
node_start() {
  _e2e_name="$1"
  node_render "$1" "$2" "$3"
  shift 3
  _e2e_work="${E2E_WORK}/${_e2e_name}"
  [ -f "${_e2e_work}/stdin" ] || : >"${_e2e_work}/stdin"
  LD_LIBRARY_PATH="${ATHENASIP_LIBRARY:-}${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}" \
    nice -n 19 "${ATHENASIP_BIN}" --config "${_e2e_work}/config.yaml" "$@" <"${_e2e_work}/stdin" >"${RESULTS}/${_e2e_name}.log" 2>&1 &
  echo $! >"${_e2e_work}/pid"
}

# node_render <name> <address> <configuration directory>: only the rendering, into ${E2E_WORK}/<name>/config.yaml.
# The Compose services' names, redis and mosquitto, become the addresses service_start gives them.
node_render() {
  mkdir -p "${E2E_WORK}/$1"
  sed -e "s/172\.31\.0\./${E2E_NET}/g" \
      -e "s/0\.0\.0\.0/$2/g" \
      -e "s|/cluster/|$(pwd)/${E2E_WORK}/cluster/|g" \
      -e "s|//redis:|//$(e2e_address 2):|g" \
      -e "s|//mosquitto:|//$(e2e_address 3):|g" \
      "$3/config.yaml" >"${E2E_WORK}/$1/config.yaml"
}

# node_tool [argument...]: the node binary in the foreground, for --ca-init, --add-user and the like.
node_tool() {
  LD_LIBRARY_PATH="${ATHENASIP_LIBRARY:-}${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}" "${ATHENASIP_BIN}" "$@"
}

# service_start <name> <command> [argument...]: a process the run needs (a Redis, a broker, a flow callee) in the
# background, its output in ${RESULTS}/<name>.log; stopped by node_stop and e2e_end as a node is.
service_start() {
  _e2e_name="$1"
  shift
  mkdir -p "${E2E_WORK}/${_e2e_name}"
  nice -n 19 "$@" >"${RESULTS}/${_e2e_name}.log" 2>&1 </dev/null &
  echo $! >"${E2E_WORK}/${_e2e_name}/pid"
}

# service_wait <name>: its exit status, once it ends.
service_wait() {
  [ -f "${E2E_WORK}/$1/pid" ] || return 1
  _e2e_status=0
  wait "$(cat "${E2E_WORK}/$1/pid")" || _e2e_status=$?
  rm -f "${E2E_WORK}/$1/pid"
  return "${_e2e_status}"
}

# node_stop <name> [signal]
node_stop() {
  _e2e_pidfile="${E2E_WORK}/$1/pid"
  [ -f "${_e2e_pidfile}" ] || return 0
  kill "-${2:-TERM}" "$(cat "${_e2e_pidfile}")" 2>/dev/null || true
  for _ in $(seq 1 20); do
    kill -0 "$(cat "${_e2e_pidfile}")" 2>/dev/null || break
    sleep 0.5
  done
  rm -f "${_e2e_pidfile}"
}

# node_healthy <health URL> <name>: waits up to a minute.
node_healthy() {
  for _ in $(seq 1 60); do
    curl -fsS "$1" >/dev/null 2>&1 && return 0
    _e2e_pidfile="${E2E_WORK}/$2/pid"
    if [ -f "${_e2e_pidfile}" ] && ! kill -0 "$(cat "${_e2e_pidfile}")" 2>/dev/null; then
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

# sipp natively, through the image's entrypoint (sipp-entry.sh) for its -auth_uri, with /e2e and /results taken
# to the files here. It replaces the shell it runs in, so it is called in a subshell, and the pid of a background
# run is sipp's own.
sipp_native() {
  for _e2e_argument in "$@"; do
    case "${_e2e_argument}" in
      /e2e/*) _e2e_argument="${E2E_ROOT}/test/e2e/${_e2e_argument#/e2e/}" ;;
      /results/*) _e2e_argument="${E2E_ROOT}/${RESULTS}/${_e2e_argument#/results/}" ;;
    esac
    set -- "$@" "${_e2e_argument}"
    shift
  done
  exec nice -n 19 sh "${E2E_ROOT}/test/e2e/sipp-entry.sh" "$@"
}

# sipp <address> [argument...]: one sipp run from that address, in the foreground.
sipp() {
  _e2e_address="$1"
  shift
  if [ "${E2E_SIPP}" = "native" ]; then
    (sipp_native -i "${_e2e_address}" "$@")
  else
    e2e_container --rm "${SIPP_IMAGE}" -i "${_e2e_address}" "$@"
  fi
}

# sipp_start <name> <address> [argument...]: the same in the background, under that name;
# sipp_wait <name> <log> gives its exit status and keeps its output in <log>.
sipp_start() {
  _e2e_name="$1"
  _e2e_address="$2"
  shift 2
  if [ "${E2E_SIPP}" = "native" ]; then
    (sipp_native -i "${_e2e_address}" "$@") >"${E2E_WORK}/sipp-${_e2e_name}.log" 2>&1 &
    echo $! >"${E2E_WORK}/sipp-${_e2e_name}.pid"
    return 0
  fi
  docker rm -f "${_e2e_name}" >/dev/null 2>&1 || true
  e2e_container -d --name "${_e2e_name}" "${SIPP_IMAGE}" -i "${_e2e_address}" "$@" >/dev/null
}

sipp_wait() {
  if [ "${E2E_SIPP}" = "native" ]; then
    [ -f "${E2E_WORK}/sipp-$1.pid" ] || return 1
    _e2e_status=0
    wait "$(cat "${E2E_WORK}/sipp-$1.pid")" || _e2e_status=$?
    rm -f "${E2E_WORK}/sipp-$1.pid"
    cp "${E2E_WORK}/sipp-$1.log" "$2" 2>/dev/null || true
    return "${_e2e_status}"
  fi
  _e2e_status=$(docker wait "$1" 2>/dev/null || echo 1)
  docker logs "$1" >"$2" 2>&1 || true
  docker rm -f "$1" >/dev/null 2>&1 || true
  return "${_e2e_status}"
}

# sipp_stop <name> <log>: for a run that is still waiting when the harness is done with it.
sipp_stop() {
  if [ "${E2E_SIPP}" = "native" ]; then
    _e2e_pidfile="${E2E_WORK}/sipp-$1.pid"
    if [ -f "${_e2e_pidfile}" ]; then
      kill "$(cat "${_e2e_pidfile}")" 2>/dev/null || true
      wait "$(cat "${_e2e_pidfile}")" 2>/dev/null || true
      rm -f "${_e2e_pidfile}"
    fi
    cp "${E2E_WORK}/sipp-$1.log" "$2" 2>/dev/null || true
    return 0
  fi
  docker logs "$1" >"$2" 2>&1 || true
  docker rm -f "$1" >/dev/null 2>&1 || true
}
