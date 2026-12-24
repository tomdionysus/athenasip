#!/bin/sh
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# The end-to-end harness. Brings up one node, provisions a realm and its subscribers
# over the admin API, and runs each sipp scenario against it. The node runs as a process
# on a loopback address of its own; sipp and rtpengine run as processes where they are
# installed and from their images otherwise (host.sh), so a build machine runs it with
# nothing installed.
#
#   test/e2e/run.sh              every scenario
#   test/e2e/run.sh register     only the ones whose name contains "register"
#   test/e2e/run.sh --rtpengine  the same, with rtpengine on the media path
#   test/e2e/run.sh --lua        the same, with the node on the standard Lua scripts

set -eu

cd "$(dirname "$0")/../.."

ENGINE="builtin"
POLICY="builtin"
CONFIG="test/e2e/config"

# The media engine and the policy are other configurations: the scenarios, provisioning
# and node are the same, so a scenario that passes on one and fails on the other is its
# fault.
while [ "${1:-}" = "--rtpengine" ] || [ "${1:-}" = "--lua" ]; do
  case "$1" in
    --rtpengine)
      ENGINE="rtpengine"
      CONFIG="test/e2e/config-rtpengine"
      ;;
    --lua) POLICY="lua" ;;
  esac
  shift
done

RESULTS="test/e2e/results"
. test/e2e/host.sh
. test/e2e/register_caller.sh

if [ "${POLICY}" = "lua" ]; then
  . test/e2e/lua.sh
  lua_begin
  lua_node athenasip "${CONFIG}"
  CONFIG="${LUA_DIR}/athenasip"
fi

NODE="$(e2e_address 10)"
UAS="$(e2e_address 20)"
UAC="$(e2e_address 21)"
WATCHER="$(e2e_address 22)"
API="http://${NODE}:8080/api/v1"
# The administrator the node creates as it starts.
ADMIN_USER="e2e-admin"
ADMIN_PASSWORD="e2e-admin-password"
ADMIN_TOKEN=""
FILTER="${1:-}"

mkdir -p "${RESULTS}"
rm -f "${RESULTS}"/*.log "${RESULTS}"/*.err 2>/dev/null || true

passed=0
failed=0
failures=""

# Every sipp run gets its own port. sipp derives its branch from the pid and call number,
# so two runs from one port send the same branch and sent-by, which the node rightly
# treats as a retransmission (RFC 3261 17.2.3).
next_port=5100

# Not a function that echoes: $(...) is a subshell, and the counter would not advance.
allocate_port() { next_port=$((next_port + 2)); }

# rtpengine as a process where it is installed (the rtpengine-daemon package), and
# otherwise from its image, as sipp is (host.sh).
RTPENGINE_IMAGE="athenasip-rtpengine:local"
if [ -z "${E2E_RTPENGINE:-}" ]; then
  if command -v rtpengine >/dev/null 2>&1; then E2E_RTPENGINE=native; else E2E_RTPENGINE=image; fi
fi

cleanup() {
  # The engines' logs, saved before the containers go: their counters are the only
  # evidence that one anchored a call. A process's are in ${RESULTS} already.
  if [ "${ENGINE}" = "rtpengine" ] && [ "${E2E_RTPENGINE}" = "image" ]; then
    docker logs athenasip-e2e-rtpengine >"${RESULTS}/athenasip-e2e-rtpengine.log" 2>&1 || true
    docker logs athenasip-e2e-rtpengine-b >"${RESULTS}/athenasip-e2e-rtpengine-b.log" 2>&1 || true
  fi
  e2e_end
}
trap cleanup EXIT

api() {
  curl -fsS -H "Authorization: Bearer ${ADMIN_TOKEN}" -H "Content-Type: application/json" "$@"
}

e2e_begin

# Two engines as a pool, each on an address of its own. As a process it is userspace only
# (no kernel forwarding table) and reads no configuration file, so the package's own
# settings do not leak in; its log is ${RESULTS}/<name>.log.
rtpengine_start() {
  if [ "${E2E_RTPENGINE}" = "native" ]; then
    service_start "$1" rtpengine --config-file=none --table=-1 \
      --interface="$2" --listen-ng="$2:22222" --port-min="$3" --port-max="$4" \
      --foreground --log-stderr --log-level=7 --delete-delay=0
    return 0
  fi
  e2e_container -d --name "$1" "${RTPENGINE_IMAGE}" rtpengine --config-file=none --table=-1 \
    --interface="$2" --listen-ng="$2:22222" --port-min="$3" --port-max="$4" \
    --foreground --log-stderr --log-level=7 --delete-delay=0 >/dev/null
}

rtpengine_start_a() { rtpengine_start athenasip-e2e-rtpengine "$(e2e_address 30)" 23000 23200; }
rtpengine_start_b() { rtpengine_start athenasip-e2e-rtpengine-b "$(e2e_address 31)" 23300 23500; }

rtpengine_stop_a() {
  if [ "${E2E_RTPENGINE}" = "native" ]; then
    node_stop athenasip-e2e-rtpengine
  else
    docker stop athenasip-e2e-rtpengine >/dev/null
  fi
}

# The first engine back, for the scenarios after the failover. As a process it starts
# again under a name of its own, so the first run's log is kept.
rtpengine_restart_a() {
  if [ "${E2E_RTPENGINE}" = "native" ]; then
    rtpengine_start athenasip-e2e-rtpengine-again "$(e2e_address 30)" 23000 23200
  else
    docker start athenasip-e2e-rtpengine >/dev/null
  fi
}

if [ "${ENGINE}" = "rtpengine" ]; then
  echo "Starting rtpengine (${E2E_RTPENGINE})..."
  [ "${E2E_RTPENGINE}" = "native" ] || docker build -q -t "${RTPENGINE_IMAGE}" docker/rtpengine >/dev/null
  rtpengine_start_a
  rtpengine_start_b
  sleep 2
  for _engine in athenasip-e2e-rtpengine athenasip-e2e-rtpengine-b; do
    if [ "${E2E_RTPENGINE}" = "native" ] && ! kill -0 "$(cat "${E2E_WORK}/${_engine}/pid")" 2>/dev/null; then
      echo "${_engine} exited; the end of ${RESULTS}/${_engine}.log:"
      tail -20 "${RESULTS}/${_engine}.log"
      exit 1
    fi
  done
fi

# Web Push, to a push service the callee runs itself (push_callee.py): the configuration again
# with a push section, and the keys made for the run. A binding of a client that is asleep is
# pushed to, and its call held for PUSH_TIMEOUT.
PUSH_TIMEOUT=5
PUSH_DIR="${E2E_ROOT}/${E2E_WORK}/push"
mkdir -p "${PUSH_DIR}"
openssl ecparam -name prime256v1 -genkey -noout -out "${PUSH_DIR}/vapid.pem"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 2 -subj "/CN=e2e push service" \
  -addext "subjectAltName=IP:${UAS}" -keyout "${PUSH_DIR}/service.key" -out "${PUSH_DIR}/service.pem" 2>/dev/null
cp "${CONFIG}/config.yaml" "${PUSH_DIR}/config.yaml"
cat >>"${PUSH_DIR}/config.yaml" <<EOF

push:
  urls: ["webpush://"]
  timeout: ${PUSH_TIMEOUT}
  webpush:
    vapid_private_key: "${PUSH_DIR}/vapid.pem"
    subject: "mailto:e2e@example.com"
    ca_file: "${PUSH_DIR}/service.pem"
    allow_private_destinations: true
EOF
CONFIG="${PUSH_DIR}"

echo "Starting the node..."
echo "Node: ${ATHENASIP_BIN}, media engine: ${ENGINE}, policy: ${POLICY}"
# On memory://, --add-user creates the administrator and carries on serving. The
# password goes in on standard input.
mkdir -p "${E2E_WORK}/athenasip"
printf '%s\n' "${ADMIN_PASSWORD}" >"${E2E_WORK}/athenasip/stdin"
node_start athenasip "${NODE}" "${CONFIG}" --add-user "${ADMIN_USER}" \
  --role manage-realms --role manage-realm-subscribers --role view-cluster-status --role manage-cluster --role manage-trunks

echo "Waiting for it to serve..."
node_healthy "${API}/health" athenasip || exit 1

echo "Signing in..."
ADMIN_TOKEN=$(curl -fsS -H "Content-Type: application/json" \
  -d "{\"username\":\"${ADMIN_USER}\",\"password\":\"${ADMIN_PASSWORD}\"}" "${API}/auth/login" |
  sed -n 's/.*"token":"\([0-9a-f]*\)".*/\1/p')

if [ -z "${ADMIN_TOKEN}" ]; then
  echo "Could not sign in as ${ADMIN_USER}."
  exit 1
fi

echo "Provisioning..."
api -X POST "${API}/realms" -d '{"name":"example.com"}' >/dev/null
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"alice","password":"alice-secret"}' >/dev/null
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"bob","password":"bob-secret"}' >/dev/null
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"carol","password":"carol-secret"}' >/dev/null
# Dave's phone sends its key presses as SIP INFO, which only a setting can say (docs/behaviour.md, dtmf).
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"dave","password":"dave-secret","behaviour":{"dtmf":"info"}}' >/dev/null
# Erin's takes them as tones in the audio.
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"erin","password":"erin-secret","behaviour":{"dtmf":"inband"}}' >/dev/null
# Fay's phone sleeps, and is woken by push.
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"fay","password":"fay-secret"}' >/dev/null

# One end only: a scenario that registers and asserts on what came back.
#
# Credentials go on the command line: sipp expands a [field] before it reads the
# [authentication] keyword around it, so they cannot be nested in the scenario.
run_one() {
  name="$1"
  scenario="$2"
  csv="$3"
  user="$4"
  password="$5"
  timeout="$6"

  case "${name}" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  echo "  ${name}"

  allocate_port
  uac_port="${next_port}"

  if sipp "${UAC}" \
      -sf "/e2e/scenarios/${scenario}" -inf "/e2e/${csv}" \
      -au "${user}" -ap "${password}" \
      -p "${uac_port}" -cid_str "${name}-%u-%p@%s" \
      -m 1 -r 1 -timeout "${timeout}" -timeout_error \
      -trace_err -error_file "/results/${name}.err" \
      -nostdin "${NODE}:5060" >"${RESULTS}/${name}.log" 2>&1; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed - see ${RESULTS}/${name}.log"
  fi
}

# More arguments for the callee's sipp in run_pair, and for the caller's.
UAS_KEYS=""
UAC_KEYS=""

# Two ends: the callee registers and waits, the caller calls it.
run_pair() {
  name="$1"
  uas_scenario="$2"
  uas_csv="$3"
  uas_user="$4"
  uac_scenario="$5"
  uac_csv="$6"
  uac_user="$7"
  timeout="$8"

  case "${name}" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  echo "  ${name}"

  allocate_port
  uas_port="${next_port}"

  allocate_port
  uac_port="${next_port}"

  # A port of its own, so the deregistration is not matched to the UAS run's transaction
  # (RFC 3261 17.2.3).
  allocate_port
  dereg_port="${next_port}"

  # Clear the callee's bindings first with Contact: * and Expires: 0 (RFC 3261 10.2.2).
  # Each scenario registers from a new port, which adds a binding rather than replacing
  # one (10.3 step 7), and the node would fork to the dead ones.
  sipp "${UAS}" \
    -sf "/e2e/scenarios/deregister.xml" -inf "/e2e/${uas_csv}" \
    -au "${uas_user}" -ap "${uas_user}-secret" \
    -p "${dereg_port}" -cid_str "${name}-uas-dereg-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "${NODE}:5060" >"${RESULTS}/${name}-uas-deregister.log" 2>&1 || true

  # The callee registers in a run of its own, on the port the UAS run then listens on.
  # sipp binds a scenario to one call, so a scenario that sent the REGISTER could not
  # accept the INVITE, which arrives with the caller's Call-ID.
  sipp "${UAS}" \
    -sf "/e2e/scenarios/register.xml" -inf "/e2e/${uas_csv}" \
    -au "${uas_user}" -ap "${uas_user}-secret" \
    -p "${uas_port}" -cid_str "${name}-uas-reg-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "${NODE}:5060" >"${RESULTS}/${name}-uas-register.log" 2>&1 || {
      failed=$((failed + 1))
      failures="${failures} ${name}"
      echo "    failed to register the callee - see ${RESULTS}/${name}-uas-register.log"
      return 0
    }

  register_caller "${uac_csv}" "${uac_user}" "${uac_port}" "${NODE}" "${RESULTS}/${name}-uac-register.log" || {
      failed=$((failed + 1))
      failures="${failures} ${name}"
      echo "    failed to register the caller - see ${RESULTS}/${name}-uac-register.log"
      return 0
    }

  sipp_start "athenasip-e2e-uas-${name}" "${UAS}" \
    -sf "/e2e/scenarios/${uas_scenario}" -inf "/e2e/${uas_csv}" \
    -au "${uas_user}" -ap "${uas_user}-secret" \
    -p "${uas_port}" -cid_str "${name}-uas-%u-%p@%s" \
    -m 1 -r 1 -timeout "${timeout}" -timeout_error \
    ${UAS_KEYS} -trace_err -error_file "/results/${name}-uas.err" \
    -nostdin "${NODE}:5060"

  # The UAS run has to have the port open before the caller dials.
  sleep 2

  if sipp "${UAC}" \
      -sf "/e2e/scenarios/${uac_scenario}" -inf "/e2e/${uac_csv}" \
      -au "${uac_user}" -ap "${uac_user}-secret" \
      -p "${uac_port}" -cid_str "${name}-%u-%p@%s" \
      -m 1 -r 1 -timeout "${timeout}" -timeout_error \
      ${UAC_KEYS} -trace_err -error_file "/results/${name}.err" \
      -nostdin "${NODE}:5060" >"${RESULTS}/${name}.log" 2>&1; then
    # The callee checks things the caller cannot see, so the pair passes only if it finished its scenario too.
    # uas_silent.xml never answers: there is nothing for it to finish.
    if [ "${uas_scenario}" = "uas_silent.xml" ] || sipp_wait "athenasip-e2e-uas-${name}" "${RESULTS}/${name}-uas.log"; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} ${name}"
      echo "    failed at the callee - see ${RESULTS}/${name}-uas.log"
    fi
  else
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed - see ${RESULTS}/${name}.log"
  fi

  [ -f "${RESULTS}/${name}-uas.log" ] || sipp_stop "athenasip-e2e-uas-${name}" "${RESULTS}/${name}-uas.log"
}

# A media scenario passes whether or not the engine relayed the call, because declined
# media flows directly between the two sipp runs. Only the engine's counters tell:
# rtpengine's are in its log, the builtin relay's total is on /metrics.

# The builtin relay's running total, from /metrics. Empty when the node does not say.
relayed_total() {
  curl -fsS -H "Authorization: Bearer ${ADMIN_TOKEN}" "http://${NODE}:8080/metrics" 2>/dev/null |
    awk '/^athenasip_media_packets_relayed_total /{print $2}'
}

# What one rtpengine says it relayed, and rejected, over its life.
engine_log() {
  if [ "${E2E_RTPENGINE}" = "native" ]; then
    cat "${RESULTS}/$1.log" 2>/dev/null || true
  else
    docker logs "$1" 2>&1 || true
  fi
}
# One line per port at a call's end: "SSRC x, N p, N b, N e, ..." from the image's
# rtpengine, "SSRC x, in N p, N b, N e, N ts, out N p, ..." from Debian's. Each packet a
# port takes in is counted once, so what came in is what was relayed.
engine_stats() {
  engine_log "$1" | grep -E '^\[.*Port .*<>.*[0-9]+ p,' |
    sed -nE 's/.*SSRC [^,]*, (in )?([0-9]+) p, [0-9]+ b, ([0-9]+) e.*/\2 \3/p' || true
}
engine_relayed() { engine_stats "$1" | awk '{s+=$1} END {print s+0}'; }
engine_errors() { engine_stats "$1" | awk '{s+=$2} END {print s+0}'; }

assert_media_relayed() {
  case "media" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  # The builtin relay's packet count is on /metrics.
  if [ "${ENGINE}" = "builtin" ]; then
    after=$(relayed_total)
    relayed=$(( ${after:-0} - ${relayed_before:-0} ))

    echo "  media-relayed (${relayed} packets through the builtin relay)"

    if [ -z "${after}" ] || [ "${relayed}" -le 0 ]; then
      failed=$((failed + 1))
      failures="${failures} media-relayed"
      echo "    failed - the builtin relay sent nothing on, so the call did not go through it"
      return 0
    fi

    passed=$((passed + 1))
    return 0
  fi

  # Either engine of the pool may have taken the call.
  relayed=$(( $(engine_relayed athenasip-e2e-rtpengine) + $(engine_relayed athenasip-e2e-rtpengine-b) ))
  errors=$(( $(engine_errors athenasip-e2e-rtpengine) + $(engine_errors athenasip-e2e-rtpengine-b) ))

  echo "  media-relayed (${relayed} packets, ${errors} errors)"

  if [ "${relayed}" -eq 0 ]; then
    failed=$((failed + 1))
    failures="${failures} media-relayed"
    echo "    failed - rtpengine relayed nothing, so the call did not go through it"
    return 0
  fi

  if [ "${errors}" -ne 0 ]; then
    failed=$((failed + 1))
    failures="${failures} media-relayed"
    echo "    failed - rtpengine rejected ${errors} packet(s); the offer and what was sent disagree"
    return 0
  fi

  passed=$((passed + 1))
}

# A pair one of whose ends, the callee unless EAR_AT is caller, has its media go to dtmf.py, which must hear audio and
# exactly these digits: run_dtmf <digits> <run_pair arguments>, as telephone-events unless HEARD_AS is tones. sipp
# cannot assert on what is in the RTP.
HEARD_AS="events"
EAR_AT="callee"
EAR_PORT=7078

run_dtmf() {
  digits="$1"
  shift
  dtmf_name="$1"

  case "${dtmf_name}" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  if [ "${EAR_AT}" = "caller" ]; then
    ear="${UAC}"
    UAC_KEYS="-key ear_port ${EAR_PORT}"
  else
    ear="${UAS}"
    UAS_KEYS="-key ear_port ${EAR_PORT}"
  fi
  service_start "${dtmf_name}-ear" python3 test/e2e/dtmf.py listen "${ear}" "${EAR_PORT}" "${HEARD_AS}" "${digits}"
  run_pair "$@"
  UAS_KEYS=""
  UAC_KEYS=""

  echo "  ${dtmf_name}-heard"
  kill "$(cat "${E2E_WORK}/${dtmf_name}-ear/pid")" 2>/dev/null || true
  if service_wait "${dtmf_name}-ear"; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    failures="${failures} ${dtmf_name}-heard"
    echo "    failed - $(cat "${RESULTS}/${dtmf_name}-ear.log")"
  fi
}

python3 test/e2e/dtmf.py capture "${E2E_WORK}/dtmf-5.pcap" 5
python3 test/e2e/dtmf.py capture "${E2E_WORK}/dtmf-offered-5.pcap" 5 96
python3 test/e2e/dtmf.py capture "${E2E_WORK}/dtmf-tone-5.pcap" 5 tones
python3 test/e2e/dtmf.py capture "${E2E_WORK}/dtmf-silence.pcap"

echo "Running scenarios..."

run_one register                register.xml              alice.csv alice alice-secret       20s
run_one register-wrong-password register_unauthorised.xml alice.csv alice not-the-password  20s
run_one register-retransmit     register_retransmit.xml   alice.csv alice alice-secret      20s
run_one relay-refused           invite_relay_refused.xml  alice.csv alice alice-secret      20s

run_pair invite-bye     uas.xml         bob.csv   bob   invite_bye.xml       alice.csv          alice 30s
run_pair cancel-ringing uas_ringing.xml bob.csv   bob   cancel_after_180.xml alice.csv          alice 30s
run_pair busy           uas_busy.xml    bob.csv   bob   invite_busy.xml      alice.csv          alice 30s
relayed_before=$(relayed_total)
run_pair media          uas_media.xml   bob.csv   bob   invite_media.xml     alice.csv          alice 40s
assert_media_relayed

# Key presses. Only rtpengine converts between methods; either engine passes events through.
run_dtmf 5 dtmf-events uas_dtmf_event.xml bob.csv bob invite_dtmf_event.xml alice.csv alice 30s
if [ "${ENGINE}" = "rtpengine" ]; then
  run_dtmf 5  dtmf-info-to-events uas_dtmf_event.xml bob.csv  bob  invite_dtmf_info.xml  dave.csv          dave  30s
  run_dtmf "" dtmf-events-to-info uas_dtmf_info.xml  dave.csv dave invite_dtmf_event.xml alice-to-dave.csv alice 30s
  HEARD_AS="tones"
  run_dtmf 5  dtmf-events-to-tones uas_dtmf_tone.xml erin.csv erin invite_dtmf_event.xml alice-to-erin.csv alice 30s
  HEARD_AS="events"
  run_dtmf "" dtmf-tones-to-info  uas_dtmf_info.xml  dave.csv dave invite_dtmf_tone.xml  erin-to-dave.csv  erin  30s
  EAR_AT="caller"
  run_dtmf "" dtmf-callee-events-to-info uas_dtmf_event_press.xml bob.csv  bob  invite_dtmf_told.xml dave.csv         dave 30s
  run_dtmf "" dtmf-callee-tones-to-info  uas_dtmf_tone_press.xml  erin.csv erin invite_dtmf_told.xml dave-to-erin.csv dave 30s
  EAR_AT="callee"
fi

# The node ends a call over the admin API: both ends must be sent a BYE. Asked until the
# call is answered; a ringing call is a 409.
hang_up_when_answered() {
  for _ in $(seq 1 30); do
    id=$(api "${API}/calls" 2>/dev/null | grep -o '"id":"hung-up-[^"]*"' | head -1 | sed 's/"id":"//; s/"$//')
    if [ -n "${id}" ] && api -X DELETE "${API}/calls/$(printf '%s' "${id}" | sed 's/@/%40/g')" >/dev/null 2>&1; then
      return 0
    fi
    sleep 1
  done
  return 1
}

case "hung-up" in
  *${FILTER}*)
    hang_up_when_answered &
    hanger=$!
    run_pair hung-up uas.xml bob.csv bob invite_hung_up.xml alice.csv alice 40s
    wait "${hanger}" || echo "    the DELETE never succeeded"
    ;;
esac

run_pair delayed-offer  uas_delayed_offer.xml bob.csv bob invite_delayed_offer.xml alice.csv alice 30s
run_pair hold-resume    uas_hold.xml          bob.csv bob invite_hold.xml          alice.csv alice 30s

# The pool: with the first engine gone, a new call is anchored by the second, after one
# timeout at most.
if [ "${ENGINE}" = "rtpengine" ]; then
  case "engine-failover" in
    *${FILTER}*)
      rtpengine_stop_a
      before=$(engine_relayed athenasip-e2e-rtpengine-b)
      run_pair engine-failover uas_media.xml bob.csv bob invite_media.xml alice.csv alice 40s
      sleep 2
      after=$(engine_relayed athenasip-e2e-rtpengine-b)
      echo "  engine-failover-relayed ($((after - before)) packets through the second engine)"
      if [ "$((after - before))" -gt 0 ]; then
        passed=$((passed + 1))
      else
        failed=$((failed + 1))
        failures="${failures} engine-failover-relayed"
        echo "    failed - the second engine relayed nothing, so the call did not move to it"
      fi
      rtpengine_restart_a
      ;;
  esac
fi

# Alice calls Fay, whose phone is asleep: run_push <name> <caller's scenario> [push_callee.py argument...]
run_push() {
  name="$1"
  uac_scenario="$2"
  shift 2

  case "${name}" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  echo "  ${name}"

  allocate_port
  dereg_port="${next_port}"
  allocate_port
  uac_port="${next_port}"

  # The bindings of the run before are for the same phone, and each would be pushed to.
  sipp "${UAS}" \
    -sf /e2e/scenarios/deregister.xml -inf /e2e/fay.csv -au fay -ap fay-secret \
    -p "${dereg_port}" -cid_str "${name}-uas-dereg-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "${NODE}:5060" >"${RESULTS}/${name}-uas-deregister.log" 2>&1 || true

  service_start "${name}-callee" python3 test/e2e/push_callee.py --host "${NODE}" --bind "${UAS}" \
    --user fay --password fay-secret --certificate "${PUSH_DIR}/service.pem" --key "${PUSH_DIR}/service.key" "$@"
  for _ in $(seq 1 20); do
    grep -q '^ready' "${RESULTS}/${name}-callee.log" 2>/dev/null && break
    sleep 0.5
  done

  called=0
  register_caller alice-to-fay.csv alice "${uac_port}" "${NODE}" "${RESULTS}/${name}-uac-register.log" &&
    sipp "${UAC}" \
      -sf "/e2e/scenarios/${uac_scenario}" -inf /e2e/alice-to-fay.csv -au alice -ap alice-secret \
      -p "${uac_port}" -cid_str "${name}-%u-%p@%s" \
      -m 1 -r 1 -timeout 30s -timeout_error \
      -trace_err -error_file "/results/${name}.err" \
      -nostdin "${NODE}:5060" >"${RESULTS}/${name}.log" 2>&1 || called=1

  if service_wait "${name}-callee" && [ "${called}" -eq 0 ]; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed - see ${RESULTS}/${name}.log and ${RESULTS}/${name}-callee.log"
  fi
}

run_push push-wakes      invite_bye.xml
run_push push-never-wakes invite_push_unanswered.xml --never-wake

# Presence (RFC 3903, RFC 3856): publish, refresh, watch what was published, and remove it.
run_one presence presence_publish.xml carol.csv carol carol-secret 30s

# A BLF key (RFC 4235): Carol watches Bob's line while Alice calls him. The key must light
# and go dark again.
case "blf" in
  *${FILTER}*)
    allocate_port
    watch_port="${next_port}"

    sipp_start athenasip-e2e-blf-watch "${WATCHER}" \
      -sf /e2e/scenarios/blf_watch.xml -inf /e2e/carol-watches-bob.csv -au carol -ap carol-secret \
      -p "${watch_port}" -cid_str "blf-watch-%u-%p@%s" \
      -m 1 -r 1 -timeout 60s -timeout_error \
      -trace_err -error_file "/results/blf-watch.err" \
      -nostdin "${NODE}:5060"
    sleep 2

    run_pair blf-call uas.xml bob.csv bob invite_bye.xml alice.csv alice 30s

    echo "  blf (Carol's key for Bob, lit by the call and put out by its end)"
    if sipp_wait athenasip-e2e-blf-watch "${RESULTS}/blf-watch.log"; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} blf"
      echo "    failed - see ${RESULTS}/blf-watch.log"
    fi
    ;;
esac

# Last, because timer B is 64*T1 and this one waits it out.
run_pair invite-timeout uas_silent.xml  carol.csv carol invite_timeout.xml   alice-to-carol.csv alice 60s

echo
echo "${passed} passed, ${failed} failed"
[ "${failed}" -eq 0 ] || { echo "failed:${failures}"; exit 1; }
