#!/usr/bin/env bash
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# The two-node harness. Brings up two nodes on one Redis and one broker, makes them a
# cluster with certificates from the node's own --ca-init and --ca-node, and calls across
# them with sipp. The nodes, Redis, the broker and the flow callee run as processes on
# loopback addresses of their own (host.sh), so redis-server, mosquitto and python3 must be
# installed; tools/ci.sh deps installs them.
#
#   test/e2e/cluster.sh            every scenario
#   test/e2e/cluster.sh across     only those whose name contains "across"
#   test/e2e/cluster.sh --lua      both nodes on the standard Lua scripts
#
# It checks that a node reads a binding whose flow another node holds, forwards the call
# over mutual TLS, and that the ACK and BYE cross back. The first scenario is the control:
# both ends on one node of the cluster. The last kills node A and calls through node B.

set -u

cd "$(dirname "$0")/../.."

RESULTS="test/e2e/results"
. test/e2e/host.sh
. test/e2e/register_caller.sh

CONFIG_A="test/e2e/config-cluster/node-a"
CONFIG_B="test/e2e/config-cluster/node-b"

# --lua: both nodes on the standard Lua scripts (lua.sh).
if [ "${1:-}" = "--lua" ]; then
  . test/e2e/lua.sh
  lua_begin
  lua_node node-a "${CONFIG_A}"
  lua_node node-b "${CONFIG_B}"
  CONFIG_A="${LUA_DIR}/node-a"
  CONFIG_B="${LUA_DIR}/node-b"
  shift
  echo "Policy: lua"
fi

for tool in redis-server mosquitto python3; do
  command -v "${tool}" >/dev/null || { echo "${tool} is missing: install it, or run tools/ci.sh deps"; exit 1; }
done

NODE_A="$(e2e_address 10)"
NODE_B="$(e2e_address 11)"
UAS="$(e2e_address 20)"
UAC="$(e2e_address 21)"
CALLEE="$(e2e_address 22)"
WATCHER="$(e2e_address 23)"
ADMIN_USER="e2e-admin"
ADMIN_PASSWORD="e2e-admin-password"
ADMIN_TOKEN=""
FILTER="${1:-}"

CERTIFICATES="${E2E_WORK}/cluster"
mkdir -p "${RESULTS}"
rm -f "${RESULTS}"/cluster-*.log "${RESULTS}"/cluster-*.err 2>/dev/null || true

passed=0
failed=0
failures=""

# Every sipp run gets its own port, as in run.sh: two runs from one port are one
# transaction.
next_port=5100
allocate_port() { next_port=$((next_port + 2)); }

trap e2e_end EXIT

api() { curl -fsS -H "Authorization: Bearer ${ADMIN_TOKEN}" -H "Content-Type: application/json" "$@"; }

e2e_begin
echo "Node: ${ATHENASIP_BIN}"

# The cluster's authority and a certificate for each node (docs/certificates.md). Fresh
# every run: --ca-init refuses to overwrite an existing authority.
echo "Making the cluster's certificates..."
mkdir -p "${CERTIFICATES}"
{
  node_tool --ca-dir "${CERTIFICATES}" --ca-init &&
    node_tool --ca-dir "${CERTIFICATES}" --ca-node node-a --san "${NODE_A}" &&
    node_tool --ca-dir "${CERTIFICATES}" --ca-node node-b --san "${NODE_B}"
} >"${RESULTS}/cluster-ca.log" 2>&1 || {
  echo "Could not make the certificates - see ${RESULTS}/cluster-ca.log"
  exit 1
}

# Nothing kept: every run starts from an empty store.
echo "Starting Redis and the broker..."
service_start cluster-redis redis-server --bind "$(e2e_address 2)" --port 6379 --save '' --appendonly no --protected-mode no
mkdir -p "${E2E_WORK}/cluster-mosquitto"
sed "s/^listener 1883\$/listener 1883 $(e2e_address 3)/" test/e2e/config-cluster/mosquitto.conf >"${E2E_WORK}/cluster-mosquitto/mosquitto.conf"
service_start cluster-mosquitto mosquitto -c "${E2E_WORK}/cluster-mosquitto/mosquitto.conf"
for _ in $(seq 1 30); do
  redis-cli -h "$(e2e_address 2)" -p 6379 ping >/dev/null 2>&1 && break
  sleep 1
done

# The first administrator. With redis://, --add-user writes the user and exits, and both
# nodes read it from the shared store.
echo "Making the administrator..."
node_render node-a "${NODE_A}" "${CONFIG_A}"
printf '%s\n' "${ADMIN_PASSWORD}" |
  node_tool --config "${E2E_WORK}/node-a/config.yaml" --add-user "${ADMIN_USER}" \
    --role manage-realms --role manage-realm-subscribers --role view-cluster-status >"${RESULTS}/cluster-add-user.log" 2>&1 || {
  echo "Could not make the administrator - see ${RESULTS}/cluster-add-user.log"
  exit 1
}

echo "Starting the nodes..."
node_start cluster-node-a "${NODE_A}" "${CONFIG_A}"
node_start cluster-node-b "${NODE_B}" "${CONFIG_B}"

echo "Waiting for both to serve..."
node_healthy "http://${NODE_A}:8080/api/v1/health" cluster-node-a || exit 1
node_healthy "http://${NODE_B}:8080/api/v1/health" cluster-node-b || exit 1

echo "Signing in..."
ADMIN_TOKEN=$(curl -fsS -H "Content-Type: application/json" \
  -d "{\"username\":\"${ADMIN_USER}\",\"password\":\"${ADMIN_PASSWORD}\"}" "http://${NODE_A}:8080/api/v1/auth/login" |
  sed -n 's/.*"token":"\([0-9a-f]*\)".*/\1/p')

if [ -z "${ADMIN_TOKEN}" ]; then
  echo "Could not sign in as ${ADMIN_USER}."
  exit 1
fi

# Each node must have learned where to reach the other before it can forward. A session
# made on node A is valid on node B: the store is shared.
echo "Waiting for the nodes to find each other..."
knows() { api "http://$1:8080/api/v1/nodes" 2>/dev/null | grep -q "\"id\":\"$2\".*\"cluster\""; }
attempt=0
until knows "${NODE_A}" node-b && knows "${NODE_B}" node-a; do
  attempt=$((attempt + 1))
  if [ "${attempt}" -ge 30 ]; then
    echo "The nodes never learned where to reach each other."
    api "http://${NODE_A}:8080/api/v1/nodes" || true
    echo
    api "http://${NODE_B}:8080/api/v1/nodes" || true
    echo
    exit 1
  fi
  sleep 1
done

echo "Provisioning, through node A..."
API="http://${NODE_A}:8080/api/v1"
api -X POST "${API}/realms" -d '{"name":"example.com"}' >/dev/null
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"alice","password":"alice-secret"}' >/dev/null
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"bob","password":"bob-secret"}' >/dev/null
api -X POST "${API}/realms/example.com/subscribers" -d '{"user":"carol","password":"carol-secret"}' >/dev/null

# The callee registers with one node and waits; the caller registers with, and calls
# through, another - or the same one, for the control.
run_pair() {
  name="$1"
  uas_node="$2"
  uas_scenario="$3"
  uac_node="$4"
  uac_scenario="$5"
  timeout="$6"
  uas_csv="${7:-bob.csv}"
  uas_user="${8:-bob}"
  uac_csv="${9:-alice.csv}"

  case "${name}" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  echo "  ${name}"

  allocate_port
  uas_port="${next_port}"
  allocate_port
  uac_port="${next_port}"
  allocate_port
  dereg_port="${next_port}"

  # Every binding of the callee's, from whichever node took it: the store is shared.
  sipp "${UAS}" \
    -sf /e2e/scenarios/deregister.xml -inf "/e2e/${uas_csv}" -au "${uas_user}" -ap "${uas_user}-secret" \
    -p "${dereg_port}" -cid_str "${name}-uas-dereg-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "${uas_node}:5060" >"${RESULTS}/cluster-${name}-uas-deregister.log" 2>&1 || true

  sipp "${UAS}" \
    -sf /e2e/scenarios/register.xml -inf "/e2e/${uas_csv}" -au "${uas_user}" -ap "${uas_user}-secret" \
    -p "${uas_port}" -cid_str "${name}-uas-reg-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "${uas_node}:5060" >"${RESULTS}/cluster-${name}-uas-register.log" 2>&1 || {
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed to register the callee - see ${RESULTS}/cluster-${name}-uas-register.log"
    return 0
  }

  register_caller "${uac_csv}" alice "${uac_port}" "${uac_node}" "${RESULTS}/cluster-${name}-uac-register.log" || {
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed to register the caller - see ${RESULTS}/cluster-${name}-uac-register.log"
    return 0
  }

  sipp_start "cluster-uas-${name}" "${UAS}" \
    -sf "/e2e/scenarios/${uas_scenario}" -inf "/e2e/${uas_csv}" -au "${uas_user}" -ap "${uas_user}-secret" \
    -p "${uas_port}" -cid_str "${name}-uas-%u-%p@%s" \
    -m 1 -r 1 -timeout "${timeout}" -timeout_error \
    -trace_err -error_file "/results/cluster-${name}-uas.err" \
    -nostdin "${uas_node}:5060"

  sleep 2

  if sipp "${UAC}" \
    -sf "/e2e/scenarios/${uac_scenario}" -inf "/e2e/${uac_csv}" -au alice -ap alice-secret \
    -p "${uac_port}" -cid_str "${name}-%u-%p@%s" \
    -m 1 -r 1 -timeout "${timeout}" -timeout_error \
    -trace_err -error_file "/results/cluster-${name}.err" \
    -nostdin "${uac_node}:5060" >"${RESULTS}/cluster-${name}.log" 2>&1; then
    # The pair passes only if the callee finished its scenario too. uas_silent.xml never answers: there is
    # nothing for it to finish.
    if [ "${uas_scenario}" = "uas_silent.xml" ]; then
      sipp_stop "cluster-uas-${name}" "${RESULTS}/cluster-${name}-uas.log"
      passed=$((passed + 1))
    elif sipp_wait "cluster-uas-${name}" "${RESULTS}/cluster-${name}-uas.log"; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} ${name}"
      echo "    failed at the callee - see ${RESULTS}/cluster-${name}-uas.log"
    fi
  else
    sipp_stop "cluster-uas-${name}" "${RESULTS}/cluster-${name}-uas.log"
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed - see ${RESULTS}/cluster-${name}.log"
  fi
}

# The callee holds a connection to one node and is reachable only down it; the caller
# calls through another node, which must forward.
run_flow() {
  name="$1"
  transport="$2"
  callee_node="$3"
  caller_node="$4"

  case "${name}" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  echo "  ${name}"

  allocate_port
  uac_port="${next_port}"
  allocate_port
  dereg_port="${next_port}"

  sipp "${UAS}" \
    -sf /e2e/scenarios/deregister.xml -inf /e2e/bob.csv -au bob -ap bob-secret \
    -p "${dereg_port}" -cid_str "${name}-uas-dereg-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "${callee_node}:5060" >"${RESULTS}/cluster-${name}-uas-deregister.log" 2>&1 || true

  service_start "cluster-${name}-callee" python3 test/e2e/flow_callee.py \
    --host "${callee_node}" --bind "${CALLEE}" --transport "${transport}" --user bob --password bob-secret

  # Wait for the binding to be visible from the caller's node.
  attempt=0
  until api "http://${caller_node}:8080/api/v1/registrations" 2>/dev/null | grep -q "\"flow_id\":\"${transport}://${CALLEE}"; do
    attempt=$((attempt + 1))
    if [ "${attempt}" -ge 15 ]; then
      failed=$((failed + 1))
      failures="${failures} ${name}"
      echo "    failed - the callee never registered over ${transport}"
      node_stop "cluster-${name}-callee"
      return 0
    fi
    sleep 1
  done

  caller_ok=0
  register_caller alice.csv alice "${uac_port}" "${caller_node}" "${RESULTS}/cluster-${name}-uac-register.log" || caller_ok=1
  sipp "${UAC}" \
    -sf /e2e/scenarios/invite_bye.xml -inf /e2e/alice.csv -au alice -ap alice-secret \
    -p "${uac_port}" -cid_str "${name}-%u-%p@%s" \
    -m 1 -r 1 -timeout 30s -timeout_error \
    -trace_err -error_file "/results/cluster-${name}.err" \
    -nostdin "${caller_node}:5060" >"${RESULTS}/cluster-${name}.log" 2>&1 || caller_ok=1

  # The callee exits on BYE, or after thirty idle seconds, with a status saying whether
  # it saw the whole call.
  callee_status=0
  service_wait "cluster-${name}-callee" || callee_status=1

  if [ "${caller_ok}" -eq 0 ] && [ "${callee_status}" = "0" ]; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed - see ${RESULTS}/cluster-${name}.log and cluster-${name}-callee.log"
  fi
}

# One client with a flow to each node (RFC 5626): reg-id 1 to node A, the caller's node, and
# then reg-id 2 to node B, which is tried first as the latest registered.
run_two_flows() {
  name="$1"
  uac_scenario="$2"
  expect_flow="$3"
  shift 3

  case "${name}" in
    *${FILTER}*) ;;
    *) return 0 ;;
  esac

  echo "  ${name}"

  allocate_port
  uac_port="${next_port}"
  allocate_port
  dereg_port="${next_port}"
  callee_log="${RESULTS}/cluster-${name}-callee.log"

  sipp "${UAS}" \
    -sf /e2e/scenarios/deregister.xml -inf /e2e/bob.csv -au bob -ap bob-secret \
    -p "${dereg_port}" -cid_str "${name}-uas-dereg-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "${NODE_A}:5060" >"${RESULTS}/cluster-${name}-uas-deregister.log" 2>&1 || true

  service_start "cluster-${name}-callee" python3 test/e2e/flow_callee.py \
    --host "${NODE_A}" --second-host "${NODE_B}" --bind "${CALLEE}" --transport tcp --user bob --password bob-secret \
    --instance "urn:uuid:$(cat /proc/sys/kernel/random/uuid)" --expect-flow "${expect_flow}" "$@"

  # Both bindings must be in the store when the call is made, a closed flow's too: without it
  # the call would go to the other flow for want of any choice.
  attempt=0
  until grep -q '^ready$' "${callee_log}" 2>/dev/null &&
    [ "$(api "http://${NODE_A}:8080/api/v1/registrations" 2>/dev/null | grep -o "\"flow_id\":\"tcp://${CALLEE}" | wc -l | tr -d ' ')" = "2" ]; do
    attempt=$((attempt + 1))
    if [ "${attempt}" -ge 15 ]; then
      failed=$((failed + 1))
      failures="${failures} ${name}"
      echo "    failed - the callee's two flows were never both registered - see ${callee_log}"
      node_stop "cluster-${name}-callee"
      return 0
    fi
    sleep 1
  done

  caller_ok=0
  register_caller alice.csv alice "${uac_port}" "${NODE_A}" "${RESULTS}/cluster-${name}-uac-register.log" || caller_ok=1
  sipp "${UAC}" \
    -sf "/e2e/scenarios/${uac_scenario}" -inf /e2e/alice.csv -au alice -ap alice-secret \
    -p "${uac_port}" -cid_str "${name}-%u-%p@%s" \
    -m 1 -r 1 -timeout 30s -timeout_error \
    -trace_err -error_file "/results/cluster-${name}.err" \
    -nostdin "${NODE_A}:5060" >"${RESULTS}/cluster-${name}.log" 2>&1 || caller_ok=1

  callee_status=0
  service_wait "cluster-${name}-callee" || callee_status=1

  if [ "${caller_ok}" -eq 0 ] && [ "${callee_status}" = "0" ]; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    failures="${failures} ${name}"
    echo "    failed - see ${RESULTS}/cluster-${name}.log and cluster-${name}-callee.log"
  fi
}

relayed_total() {
  api "http://$1:8080/metrics" 2>/dev/null | awk '/^athenasip_media_packets_relayed_total /{print $2}'
}

echo "Running scenarios..."

# The control: both ends on node A, which is the single-node call on the cluster's stack.
run_pair one-node-invite-bye "${NODE_A}" uas.xml "${NODE_A}" invite_bye.xml 30s

# Bob is held by node B, and Alice calls through node A.
run_pair across-invite-bye "${NODE_B}" uas.xml "${NODE_A}" invite_bye.xml 30s

# And the reverse, so each node is both first and second hop.
run_pair across-reversed-invite-bye "${NODE_A}" uas.xml "${NODE_B}" invite_bye.xml 30s

# Media across the two: the first node anchors and the second does not, so node A's relay
# carries the packets and node B's carries none.
case "across-media" in
  *${FILTER}*)
    a_before=$(relayed_total "${NODE_A}")
    b_before=$(relayed_total "${NODE_B}")

    run_pair across-media "${NODE_B}" uas_media.xml "${NODE_A}" invite_media.xml 40s

    a_relayed=$(($(relayed_total "${NODE_A}") - ${a_before:-0}))
    b_relayed=$(($(relayed_total "${NODE_B}") - ${b_before:-0}))

    echo "  across-media-anchored-once (${a_relayed} packets through node A, ${b_relayed} through node B)"

    if [ "${a_relayed}" -gt 0 ] && [ "${b_relayed}" -eq 0 ]; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} across-media-anchored-once"
      echo "    failed - the first node anchors the media and the second leaves it alone"
    fi
    ;;
esac

# The single-node scenarios with the callee on the other node: cancel while ringing,
# busy, an INVITE with no offer, hold and resume, and no answer.
run_pair across-cancel-ringing "${NODE_B}" uas_ringing.xml       "${NODE_A}" cancel_after_180.xml     30s
run_pair across-busy           "${NODE_B}" uas_busy.xml          "${NODE_A}" invite_busy.xml          30s
run_pair across-delayed-offer  "${NODE_B}" uas_delayed_offer.xml "${NODE_A}" invite_delayed_offer.xml 30s
run_pair across-hold-resume    "${NODE_B}" uas_hold.xml          "${NODE_A}" invite_hold.xml          30s

# A callee on a connection: on the caller's own node as the control, then on the other
# node, over TCP and over WebSocket.
run_flow one-node-tcp-flow  tcp "${NODE_A}" "${NODE_A}"
run_flow across-tcp-flow    tcp "${NODE_B}" "${NODE_A}"
run_flow one-node-ws-flow   ws  "${NODE_A}" "${NODE_A}"
run_flow across-ws-flow     ws  "${NODE_B}" "${NODE_A}"

# One client with a flow to each node: reached down the other node's flow, reached down this
# node's when that one has closed, and rung once when it is busy.
run_two_flows across-two-flows        invite_bye.xml  2
run_two_flows across-two-flows-closed invite_bye.xml  1 --close-second
run_two_flows across-two-flows-busy   invite_busy.xml 2 --answer 486

# Call records: one per call, written by the caller's node to the shared store, so both
# nodes list the same records and a call that crossed names both nodes.
case "across-call-records" in
  *${FILTER}*)
    from_a=$(api "http://${NODE_A}:8080/api/v1/call-records?limit=1000" 2>/dev/null)
    from_b=$(api "http://${NODE_B}:8080/api/v1/call-records?limit=1000" 2>/dev/null)

    count_a=$(printf '%s' "${from_a}" | grep -o '"id":' | wc -l | tr -d ' ')
    count_b=$(printf '%s' "${from_b}" | grep -o '"id":' | wc -l | tr -d ' ')
    crossed=$(printf '%s' "${from_b}" | grep -o '"nodes":\["node-a","node-b"\]' | wc -l | tr -d ' ')

    echo "  across-call-records (${count_a} from node A, ${count_b} from node B, ${crossed} naming both nodes)"

    if [ "${count_a}" -gt 0 ] && [ "${count_a}" = "${count_b}" ] && [ "${crossed}" -gt 0 ]; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} across-call-records"
      echo "    failed - both nodes should list the same records, and a call across them should name both"
    fi
    ;;
esac

# BLF across the cluster (RFC 4235, docs/design/presence.md): Carol's key for Bob is held by
# node B, and Alice calls Bob through node A. Node A writes the call record and says so on the
# bus; node B must light Carol's key and put it out again.
case "across-blf" in
  *${FILTER}*)
    allocate_port
    watch_port="${next_port}"

    sipp_start cluster-blf-watch "${WATCHER}" \
      -sf /e2e/scenarios/blf_watch.xml -inf /e2e/carol-watches-bob.csv -au carol -ap carol-secret \
      -p "${watch_port}" -cid_str "across-blf-watch-%u-%p@%s" \
      -m 1 -r 1 -timeout 60s -timeout_error \
      -trace_err -error_file "/results/cluster-across-blf-watch.err" \
      -nostdin "${NODE_B}:5060"
    sleep 2

    run_pair across-blf-call "${NODE_B}" uas.xml "${NODE_A}" invite_bye.xml 30s

    watch_status=0
    sipp_wait cluster-blf-watch "${RESULTS}/cluster-across-blf-watch.log" || watch_status=1

    echo "  across-blf (Carol's key on node B, the call through node A)"
    if [ "${watch_status}" = "0" ]; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} across-blf"
      echo "    failed - see ${RESULTS}/cluster-across-blf-watch.log and cluster-node-b.log"
    fi
    ;;
esac

# Timer B is 64*T1 and this one waits it out.
run_pair across-invite-timeout "${NODE_B}" uas_silent.xml "${NODE_A}" invite_timeout.xml 60s carol.csv carol alice-to-carol.csv

# Last, because it kills node A. Bob registers through node A, node A dies mid-registration,
# Bob registers again through node B as an RFC 3263 client would, and a new call through
# node B reaches him well inside his registration interval. A call node A was still setting
# up when it died is closed in the store by node B.
case "failover" in
  *${FILTER}*)
    echo "  failover"

    allocate_port
    bob_port="${next_port}"
    allocate_port
    uac_port="${next_port}"

    sipp "${UAS}" \
      -sf /e2e/scenarios/register.xml -inf /e2e/bob.csv -au bob -ap bob-secret \
      -p "${bob_port}" -cid_str "failover-reg-a-%u-%p@%s" \
      -m 1 -r 1 -timeout 20s -timeout_error \
      -nostdin "${NODE_A}:5060" >"${RESULTS}/cluster-failover-register-a.log" 2>&1

    # Carol answers nothing, so node A's call to her is still being set up when it dies.
    allocate_port
    carol_port="${next_port}"
    allocate_port
    orphan_port="${next_port}"

    sipp "${UAS}" \
      -sf /e2e/scenarios/register.xml -inf /e2e/carol.csv -au carol -ap carol-secret \
      -p "${carol_port}" -cid_str "failover-orphan-reg-%u-%p@%s" \
      -m 1 -r 1 -timeout 20s -timeout_error \
      -nostdin "${NODE_B}:5060" >"${RESULTS}/cluster-failover-orphan-register.log" 2>&1
    sipp_start cluster-uas-orphan "${UAS}" \
      -sf /e2e/scenarios/uas_silent.xml -inf /e2e/carol.csv -au carol -ap carol-secret \
      -p "${carol_port}" -m 1 -r 1 -timeout 60s -nostdin "${NODE_B}:5060"
    register_caller alice-to-carol.csv alice "${orphan_port}" "${NODE_A}" "${RESULTS}/cluster-failover-orphan-uac-register.log" || true
    sipp_start cluster-uac-orphan "${UAC}" \
      -sf /e2e/scenarios/invite_timeout.xml -inf /e2e/alice-to-carol.csv -au alice -ap alice-secret \
      -p "${orphan_port}" -cid_str "failover-orphan-%u-%p@%s" \
      -m 1 -r 1 -timeout 60s -nostdin "${NODE_A}:5060"
    sleep 3

    node_stop cluster-node-a KILL
    killed_at=$(date +%s)

    # Their record stays open; the addresses they hold are the next sipp runs'.
    sipp_stop cluster-uas-orphan "${RESULTS}/cluster-failover-orphan-uas.log"
    sipp_stop cluster-uac-orphan "${RESULTS}/cluster-failover-orphan-uac.log"

    sipp "${UAS}" \
      -sf /e2e/scenarios/register.xml -inf /e2e/bob.csv -au bob -ap bob-secret \
      -p "${bob_port}" -cid_str "failover-reg-b-%u-%p@%s" \
      -m 1 -r 1 -timeout 20s -timeout_error \
      -nostdin "${NODE_B}:5060" >"${RESULTS}/cluster-failover-register-b.log" 2>&1
    registered=$?

    sipp_start cluster-uas-failover "${UAS}" \
      -sf /e2e/scenarios/uas.xml -inf /e2e/bob.csv -au bob -ap bob-secret \
      -p "${bob_port}" -cid_str "failover-uas-%u-%p@%s" \
      -m 1 -r 1 -timeout 30s -timeout_error \
      -trace_err -error_file "/results/cluster-failover-uas.err" \
      -nostdin "${NODE_B}:5060"
    sleep 2

    register_caller alice.csv alice "${uac_port}" "${NODE_B}" "${RESULTS}/cluster-failover-uac-register.log" || true
    sipp "${UAC}" \
      -sf /e2e/scenarios/invite_bye.xml -inf /e2e/alice.csv -au alice -ap alice-secret \
      -p "${uac_port}" -cid_str "failover-%u-%p@%s" \
      -m 1 -r 1 -timeout 30s -timeout_error \
      -trace_err -error_file "/results/cluster-failover.err" \
      -nostdin "${NODE_B}:5060" >"${RESULTS}/cluster-failover.log" 2>&1
    called=$?
    elapsed=$(($(date +%s) - killed_at))

    # Its whole call, unless the caller failed and there may be none to finish.
    answered=1
    if [ "${called}" -eq 0 ]; then
      sipp_wait cluster-uas-failover "${RESULTS}/cluster-failover-uas.log" && answered=0
    else
      sipp_stop cluster-uas-failover "${RESULTS}/cluster-failover-uas.log"
    fi

    echo "    node A killed; Bob registered through node B and was called ${elapsed}s later"

    # register.xml asks for 3600 seconds; a minute is the bound that means something.
    if [ "${registered}" -eq 0 ] && [ "${called}" -eq 0 ] && [ "${answered}" -eq 0 ] && [ "${elapsed}" -lt 60 ]; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} failover"
      echo "    failed - see ${RESULTS}/cluster-failover*.log"
    fi

    # The call sweep runs every 75 seconds with the default sip.media_timeout.
    echo "  failover-orphan-closed"
    closed=1
    for _ in $(seq 1 40); do
      if api "http://${NODE_B}:8080/api/v1/call-records?limit=1000" 2>/dev/null | grep -q '"id":"failover-orphan-'; then
        closed=0
        break
      fi
      sleep 5
    done

    if [ "${closed}" -eq 0 ]; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      failures="${failures} failover-orphan-closed"
      echo "    failed - node B never closed the record of the call node A was setting up"
    fi
    ;;
esac

echo
echo "${passed} passed, ${failed} failed"

if [ "${failed}" -ne 0 ]; then
  echo "Failed:${failures}"
  exit 1
fi
