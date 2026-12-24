# AthenaSIP - End-to-end harness

sipp clients on real sockets against a node, asserting what the RFCs require. The node,
and for `cluster.sh` its Redis, broker and flow callee, run as processes on loopback
addresses of their own (`host.sh`); no Compose and no network of their own. On a build
machine the harnesses run as one step, in the trixie container the builds use:

```
tools/ci.sh release    # the node
tools/ci.sh e2e        # run.sh and cluster.sh, each also --lua, and trunk.sh
```

The step keeps each pass's logs in `build-ci-e2e/<pass>/`. By hand, a harness wants a node
binary (`build-ci-release/athenasip`, then `build/athenasip`, or `ATHENASIP_BIN`, with
`ATHENASIP_LIBRARY` for a `libdannan` not installed), `curl`, and for `cluster.sh`
`redis-server` and `mosquitto`. `run.sh` and `cluster.sh` want `python3` too, and
`run.sh` `openssl`.

```
test/e2e/run.sh                 # every scenario, one node, built-in relay
test/e2e/run.sh --rtpengine     # the same, with rtpengine on the media path
test/e2e/run.sh register        # only scenarios whose name contains "register"
test/e2e/cluster.sh             # two nodes, calls across them
test/e2e/cluster.sh across      # only cluster scenarios whose name contains "across"
test/e2e/run.sh --lua           # any of the above on the standard Lua scripts
test/e2e/cluster.sh --lua
test/e2e/trunk.sh               # trunks to sipp as a carrier
```

`--lua` writes each node's configuration again with `policy.url: lua://` and no scripts
of its own, so the node runs the standard scripts, which must decide as `builtin://`
does: the scenarios are the same, and one that fails only with `--lua` is the scripts
disagreeing (`lua.sh`).

sipp runs natively when it is on the path (Debian's `sip-tester`), and otherwise from
`Dockerfile.sipp`, one container at a time on the host's network; `E2E_SIPP=native` or
`image` chooses. Either way `sipp-entry.sh` gives each run the `-auth_uri` its scenario's
challenges need. `--rtpengine` runs a pool of two rtpengines the same way: as processes
when `rtpengine` is on the path (Debian's `rtpengine-daemon`, userspace only, no
configuration file), from the image `docker/rtpengine` builds otherwise; `E2E_RTPENGINE`
chooses. It must come before a name filter.

The configurations keep the addresses they were written with, 172.31.0.x, and are
rendered for the run onto `E2E_NET` (default `127.31.0.`): the last octet is the role, so
`.10` is always the node (`node_render` in `host.sh`). The scenarios check addresses by
their last octet only.

Logs land in `test/e2e/results/`: one per sipp end, plus each node's and service's own
(`athenasip.log`, `trunk-node.log`, `cluster-node-a.log`, `cluster-redis.log`, ...).

## One node

Each end has an address of its own, so a callee registers at an address the node can
route back to.

| | Address | |
|---|---|---|
| the node | `E2E_NET`10 | `memory://` and `local://` |
| the callee | `E2E_NET`20 | |
| the caller | `E2E_NET`21 | |
| the BLF watcher | `E2E_NET`22 | |
| rtpengine | `E2E_NET`30, 31 | with `--rtpengine` only, a pool of two |

The node starts with `--add-user`, which creates the administrator `e2e-admin`. `run.sh`
signs in as it and provisions the realm `example.com` and subscribers `alice`, `bob`,
`carol`, `dave`, `erin` and `fay` over the admin API. It adds a `push:` section to the node's
configuration, with a VAPID key and a certificate for the callee's push service made for the
run (`openssl`).

| Scenario | What it proves | Reference |
|---|---|---|
| `register` | A REGISTER is challenged, answered with Digest, and the binding comes back with its expiry and a Service-Route | RFC 3261 10, 22.4; RFC 3608 |
| `register-wrong-password` | A wrong password is challenged again and never accepted | RFC 3261 22.4 |
| `register-retransmit` | A retransmitted request is answered from the transaction, not handed to the registrar again | RFC 3261 17.2.2 |
| `relay-refused` | A stranger's INVITE to another domain is refused 403 and nothing leaves the node | RFC 3261 22.3 |
| `invite-bye` | A whole call: INVITE, 407 answered with credentials, 180, 200, ACK, BYE, with Record-Route bringing the BYE back through the node | RFC 3261 13, 16.6 |
| `cancel-ringing` | A CANCEL after 180 is answered 200 and the INVITE ends 487 | RFC 3261 9.1, 9.2 |
| `busy` | A 486 from the callee reaches the caller unchanged | RFC 3261 21.4.24 |
| `media` | Both descriptions point at the node's relay and RTP flows through it | RFC 8866 5.7 |
| `media-relayed` | The engine's counters show the `media` call was relayed, not declined | |
| `dtmf-events` | A telephone-event pressed by the caller arrives at the callee as one, through either engine | RFC 4733 2.5 |
| `dtmf-info-to-events` | With `--rtpengine`: Dave, set to `dtmf: info`, presses a key as SIP INFO; the node answers it and the callee hears a telephone-event | RFC 6086 4; RFC 4733 |
| `dtmf-events-to-info` | With `--rtpengine`: the caller's telephone-event reaches Dave as an INFO, and not in his audio as well | |
| `dtmf-events-to-tones` | With `--rtpengine`: the caller is answered with telephone-event although Erin, set to `dtmf: inband`, is not offered it, and Erin hears the tones | RFC 3264 6.1; ITU-T Q.23 |
| `dtmf-tones-to-info` | With `--rtpengine`: the tones Erin, set to `dtmf: inband`, presses reach Dave as an INFO, and not in his audio as well | ITU-T Q.23 |
| `dtmf-callee-events-to-info`, `dtmf-callee-tones-to-info` | With `--rtpengine`: Dave is the caller, and is told by INFO of the key the callee presses, as a telephone-event or as tones, without hearing it | RFC 6086 4 |
| `dtmf-*-heard` | What `dtmf.py` heard at the media port of the callee, or of Dave where he is the caller: audio, and exactly the digits expected, in the way expected and no other | |
| `delayed-offer` | An INVITE with no body: the offer comes in the 200 and the answer in the ACK, and the node anchors both | RFC 3261 13.2.1; RFC 3264 5 |
| `hold-resume` | Two re-INVITEs in the dialog: hold offers `sendonly` and is answered `recvonly`, resume offers `sendrecv`, and the direction survives the relay | RFC 3264 8.4; RFC 6337 5.3; RFC 3261 12.2.1.1 |
| `push-wakes` | Fay's phone registers for Web Push and drops its connection; Alice's call sends one push, signed with the key the registration was given, and is held; the phone registers again over a new connection and the call is completed there (`push_callee.py`, which is the phone and the push service) | RFC 8599 5.3, 5.6, 12; RFC 8030 5; RFC 8292 |
| `push-never-wakes` | The same, but the phone stays asleep: Alice is held for `push.timeout` and then told 480, after one push | RFC 8599 5.6.2 |
| `presence` | A PUBLISH is given an entity tag and refreshed by it with no body; a SUBSCRIBE to the publisher's own presence is sent what it published; Expires: 0 ends the subscription with a final NOTIFY and then removes the publication | RFC 3903 4, 6; RFC 3856; RFC 6665 4.1.2.3, 4.2.1.2 |
| `blf`, `blf-call` | Carol's BLF key for Bob (the watcher, `E2E_NET`22) is sent Bob's line as free, then confirmed while Alice calls him, then free again when the call ends | RFC 4235 3.7.1, 4.1 |
| `invite-timeout` | An unanswered INVITE is retransmitted, gives up at timer B, and the caller is told 408 | RFC 3261 17.1.1.2 |

`media-relayed` exists because a call completes whether or not the engine anchored it: a
declined description travels on untouched and the two ends reach each other directly.
It reads `athenasip_media_packets_relayed_total` from `/metrics` for the built-in relay
and rtpengine's log for rtpengine.

`invite-timeout` takes 32 seconds (timer B is 64*T1, T1 is 500ms) and runs last.

## Two nodes

`cluster.sh` runs two nodes sharing one Redis and one Mosquitto, joined with certificates
from `--ca-init` and `--ca-node` (written under `test/e2e/work/cluster/`).

| | Address |
|---|---|
| Redis | `E2E_NET`2 |
| Mosquitto | `E2E_NET`3 |
| Node A | `E2E_NET`10 |
| Node B | `E2E_NET`11 |
| the callee, the caller | `E2E_NET`20, 21 |
| the flow callee | `E2E_NET`22 |
| the BLF watcher | `E2E_NET`23 |

| Scenario | What it proves |
|---|---|
| `one-node-invite-bye` | The control: both ends on node A |
| `across-invite-bye`, `across-reversed-invite-bye` | A call to a subscriber the other node holds, in each direction |
| `across-media`, `across-media-anchored-once` | Media crosses, through the first node's relay and not the second's |
| `across-cancel-ringing`, `across-busy`, `across-delayed-offer`, `across-hold-resume`, `across-invite-timeout` | The single-node scenarios, across the two nodes |
| `one-node-tcp-flow`, `across-tcp-flow`, `one-node-ws-flow`, `across-ws-flow` | A callee reachable only down the TCP or WebSocket connection it registered on (`flow_callee.py`) |
| `across-two-flows`, `across-two-flows-closed`, `across-two-flows-busy` | One client with a flow to each node (RFC 5626): it is reached down the other node's flow, down this node's when that one has closed, and is rung once when it is busy |
| `across-call-records` | Both nodes list the same call records, and a call across them names both |
| `across-blf`, `across-blf-call` | Carol's BLF key for Bob held by node B (the watcher, `E2E_NET`23) lights and goes dark for a call Alice makes through node A: node A's call record and its signal on the bus are what node B notifies from |
| `failover` | Last, because it kills node A: the callee registered through node A registers again through node B, and a new call reaches it within a minute |

## Trunks

`trunk.sh` runs one node on `athenasip.trunks` (`policy.url: lua://` with a one-line
`main.lua`), sipp as a carrier at `E2E_NET`20 and the subscribers at `E2E_NET`21. It
creates two trunks over the API, both to the carrier: `acme` (username `4420`, registers,
`prefixes: ["+44"]`, `priority: 10`, caller ID `+442071234567`, which also brings
`+442071234567` in to Bob) and `backup` (`priority: 20`, `dial_format: digits`).

| Scenario | What it proves | Reference |
|---|---|---|
| `trunk-register` | The node registers to the trunk, answers the carrier's 401 with the trunk's credentials (checked by the carrier), registers its username as the Contact, and the API says `registered` | RFC 3261 10, 22.2 |
| `trunk-out` | Alice dials `02071234567`; it leaves by `acme` as `+442071234567`, the carrier's challenge is answered by the node and never reaches Alice, and the From and P-Asserted-Identity carry the trunk's caller ID | RFC 3261 22.2; RFC 3325 9.1 |
| `trunk-failover` | `acme` answers 503 and the call goes out by `backup`, in its digits-only format | RFC 3261 16.7 |
| `trunk-in` | The carrier calls the Contact the node registered with the number in the To; it is not challenged, and reaches Bob | |

The carrier challenges the INVITE with 401 rather than 407: sipp's `verifyauth` reads
`Authorization` only. A 407 is answered the same way and is covered by
`tests/proxy_trunk_test.cpp`.

## Adding a scenario

A scenario that needs a callee is a pair: a `uas_*.xml` that answers in a particular
way, and a caller scenario that asserts on what comes back. Add a `run_one` or
`run_pair` line to `run.sh`; the callee is registered and deregistered for you. In `run.sh` and
`cluster.sh` a pair passes only when both ends finish their scenarios, so what the callee checks counts. A callee waits for
the caller's BYE with a `recv`, never after a pause as long as the caller's: sipp fails a call whose BYE
arrives during a pause.

Each end reads its realm, user, password and the user it dials from a CSV in this
directory. A new subscriber needs a CSV and a line in `run.sh`'s provisioning.

Assert on what the RFC requires, not on what the node currently does. An `ereg` with
`check_it="true"` fails the scenario when the pattern is missing, unless a `<nop>` comes
after it: sipp judges a call by the last action result it stored, and a `<nop>` always stores
its own, so the failure is lost. `tools/ci.sh e2e` catches that by failing a pass on "Failed
regexp" in any `.err` file; a run of `run.sh` by hand does not.

Give every sipp run its own source port (`allocate_port`). sipp derives its branch from
the call number, so two runs from one port look like a retransmission of one transaction
(RFC 3261 17.2.3).
