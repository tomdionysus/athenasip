#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# Sourced by the harnesses. A caller registers in a sipp run of its own, from the port its call then uses: sipp
# answers every challenge in a run with one -auth_uri (sipp-entry.sh), and a REGISTER's Request-URI is not an
# INVITE's.
#
#   register_caller <csv> <user> <port> <node> <log>
#
# From ${UAC}, the caller's address (host.sh).
#
# The caller's bindings are cleared first (Contact: *, RFC 3261 10.2.2), as the callee's are: each call registers
# from a new port, which adds a binding (10.3 step 7), and an address of record holds ten at most. The clearing
# goes from the port after the caller's (the harnesses allocate ports two apart): sipp numbers its branches afresh
# each run, so a REGISTER from the same port would match the clearing's transaction (17.2.3) and be answered as its
# retransmission.

register_caller() {
  sipp "${UAC}" \
    -sf /e2e/scenarios/deregister.xml -inf "/e2e/$1" -au "$2" -ap "$2-secret" \
    -p "$(($3 + 1))" -cid_str "caller-dereg-$3-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "$4:5060" >"$5.deregister" 2>&1 || true
  sipp "${UAC}" \
    -sf /e2e/scenarios/register.xml -inf "/e2e/$1" -au "$2" -ap "$2-secret" \
    -p "$3" -cid_str "caller-reg-$3-%u-%p@%s" \
    -m 1 -r 1 -timeout 20s -timeout_error \
    -nostdin "$4:5060" >"$5" 2>&1
}
