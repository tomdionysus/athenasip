# AthenaSIP - Events

A node publishes what it is doing to its event system: `local://` keeps events in the
process, `mqtt://` publishes them to a broker, where they are also how nodes discover each
other. Configuration is under [`events`](configuration.md#events).

Events carry observability, presence and discovery. No SIP message travels over the bus
and nothing on the call path waits for it.

## Topic rules

- Levels are separated by `/`, as in MQTT. No topic begins with `/` and none contains dots.
- The topic names the thing; the payload says what happened to it.
- Every topic is built by `src/events/topics.h`. Do not assemble one from string literals.

## Topics

| Topic | Published when | Retained | Payload |
|---|---|---|---|
| `nodes/<node_id>/status` | Every `events.status_interval` seconds, on stop, and by the broker if the node dies | yes | [Node status](#node-status) |
| `nodes/<node_id>/channels/<transport>/<endpoint>` | A channel opens or closes | no | `{"status":"registered","at":"<zulu>"}` or `{"status":"closed","at":"<zulu>"}` |
| `nodes/<node_id>/transactions/<transaction_id>` | A transaction is created or destroyed | no | `registered` or `unregistered` |
| `subscribers/<uri>/status` | A subscriber registers | no | `{"contact":"<uri>","node":"<node_id>","registered":"<zulu>"}` |
| `calls/<call_id>/register` | A call is created | no | The call id |
| `calls/<call_id>/state` | A call changes state | no | The state |
| `calls/<call_id>/unregister` | A call ends | no | The call id |
| `trunks/<name>/status` | The node registering a trunk starts, succeeds or fails | yes | [Trunk status](#trunk-status) |
| `trunks/changed` | A trunk is created, changed or deleted over the API; every node reads the trunks at once instead of at its next scan | no | The trunk's name |
| `security/auth_failed` | A Digest answer over SIP did not verify ([Guessing](authentication.md#guessing)) | no | `{source, aor, reason, node, at}` |
| `security/banned` | An address is banned for repeated failures; every node holds it | no | `{source, seconds, node, at}` |
| `security/aor_closed` | An address of record is closed to strangers for repeated failures; every node holds it | no | `{aor, seconds, node, at}` |
| `security/ban_lifted`, `security/aor_reopened` | An administrator lifted a ban or reopened an AOR (`DELETE /api/v1/security/...`); every node does the same | no | `{source}` or `{aor}`, and `node` |
| `presence/<aor>/changed` | A subscriber's presence may have changed: a binding written or removed, a call it is on written, a publication made or removed | no | [Presence changed](#presence-changed) |

`<transport>` is `udp`, `tcp`, `tls`, `ws` or `wss`. `<endpoint>` is `host:port`.

Only the node and trunk statuses are retained. A consumer that was not subscribed when any other event
was published has missed it.

## Node status

```json
{"status":"ok","node":"sip-0001","version":"0.8.0","datastore":"redis 0.0.1","at":"2026-09-27T09:58:59Z","uptime":188790,"status_interval":30,
 "transports":[{"transport":"tls","address":"10.101.1.20","port":5061,"uri":"sips:10.101.1.20:5061;transport=tls"}],
 "media":{"engine":"builtin 0.0.1","capabilities":["bridge"],"produces":["rtp"]},
 "cluster":{"address":"10.101.1.20","port":5062}}
```

| Field | |
|---|---|
| `status` | `ok`; `degraded` (running, but the datastore is unreachable); `stopped` (published by the node on shutdown); `down` (the MQTT will, published by the broker when the node vanished) |
| `node` | `sip.node_id` |
| `version` | The server version, as `athenasip --version` prints it |
| `datastore` | Driver name and version, or `none` |
| `at` | When the node composed the message. In a `down` that is startup, so date a `down` by receipt. |
| `uptime` | Seconds since the node started serving; `0` in a will |
| `status_interval` | `events.status_interval`: seconds until the next report, `0` if it never repeats |
| `transports` | One entry per enabled SIP listener, at `sip.public_address` when set; empty in a will |
| `media` | Engine name and version, its capabilities (`bridge`, `conference`, `record`, `transcode`) and the profiles it produces (`rtp`, `webrtc`, `srtp`); `null` with no engine; absent in a will |
| `cluster` | Where peers reach the inter-node listener; absent outside a cluster and in a will |
| `policy` | `{"driver": "lua 1.0.0", "fingerprint": "<sha-256>"}`: the policy, and for `lua://` a SHA-256 of the scripts it loaded. Nodes of one cluster should agree. |

Every node subscribes to `nodes/+/status`, and `GET /api/v1/nodes` lists what it has
heard. A report not repeated within three status intervals is stale; a monitor should
apply the same rule using the `status_interval` in the message.

Consumers must ignore fields they do not know.

## A channel is not a registration

On the `channels` topics, `registered` means a transport flow entered the node's channel
registry: a TCP, TLS or WebSocket connection, or a UDP peer address. It says nothing about
authentication.

- A flow appears as soon as anything connects or sends a datagram.
- One flow can carry several registrations.
- A binding made over UDP outlives its flow, and so does one for push or with a Path. Any
  other goes when its connection closes.
- A UDP flow is forgotten after `sip.flow_idle_timeout` seconds idle and publishes
  `closed`; the peer's next datagram publishes `registered` again.

For who is registered, use `GET /api/v1/registrations` or `subscribers/+/status`.

## Subscribing

MQTT wildcards apply: `+` matches one level; `#` matches the rest and must come last.

| Filter | Matches |
|---|---|
| `nodes/+/status` | Node status, for discovery and monitoring |
| `nodes/sip-0001/#` | Everything one node publishes |
| `subscribers/+/status` | Every registration |
| `calls/+/unregister` | Every call ending |
| `presence/+/changed` | Every presentity whose state may have changed |

Use the narrowest filter that works: `#` under a prefix delivers every payload shape below
it.

## Watching from a browser

`GET /api/v1/events` serves `nodes/#`, `subscribers/#`, `calls/#`, `presence/#` and `trunks/#` as Server-Sent Events,
one event per message named by its topic. The console follows it and reads the API again when an event concerns what
it shows; the payloads are not the API's objects.
It needs the `view-cluster-status` role, and is in the [API description](api/openapi.yaml).

## Presence changed

A signal to look again, never the state ([Presence](design/presence.md)). Every node listens
on `presence/+/changed` and sends the watchers it holds the presentity's state, read back
from the datastore; a console reads it from
`GET /api/v1/realms/{realm}/subscribers/{user}/presence`. A lost signal costs at most
`presence.reconcile` seconds, after which each node notices on its own.

`<aor>` is the subscriber's address of record, percent-encoded where MQTT forbids a
character in a level (`+`, `#`, `/`) and wherever else it is not a letter, a digit or one
of `: @ . - _ ~`: `presence/sip:%2B442079460000@example.com/changed`.

The payload says why, for a log, and may grow fields:

| Payload | Cause |
|---|---|
| `{"binding":"written"}` or `{"binding":"removed"}` | The subscriber registered, or a binding was removed: unregistered, or its connection closed |
| `{"call":"<call_id>"}` | A call it is on was written, or closed by the orphan sweep |
| `{"publication":"<etag>"}` | It published, or a publication was removed (RFC 3903) |

## MQTT

```yaml
events:
  url: "mqtt://user:password@127.0.0.1:1883"
  mqtt:
    prefix: "athenasip/"
```

| Topic | Detail |
|---|---|
| Prefix | Prepended on publish and subscribe and stripped on delivery, so one broker can carry several clusters. A missing trailing `/` is added. |
| Client identifier | Must be unique on the broker, or the broker disconnects the older connection. Defaults to `athenasip-<node_id>`. |
| Startup | The node waits up to `connect_timeout_ms` for the broker and does not start without it. After that the client reconnects on its own. |
| More than one broker | `mqtt://broker-1:1883,broker-2:1883` lists brokers, `host:port` pairs separated by commas, an IPv6 address in brackets (`mqtt://[2001:db8::5]:1883`), each port defaulting to the scheme's. The node connects to the first that answers and, when it loses that one, tries each in turn, waiting 1, 2, 4, 8 and then 16 seconds between rounds, each with up to half a second of jitter. A pair of brokers needs no load balancer. Credentials and query parameters apply to every broker. |
| TLS | `mqtts://host` speaks TLS 1.2 or later to the broker, on 8883 unless a port is given, verifying its certificate against the system's roots and `mqtt.ca_file`, and its name against the host. Without it, cluster events and the broker credentials cross the network in clear: keep a plain `mqtt://` broker on a private network with ACLs. |

`client_id`, `keep_alive`, `connect_timeout_ms` and `prefix` are also accepted as URL query
parameters; the `events.mqtt` section wins where both are given.

## Trunk status

```json
{"trunk":"acme","node":"sip-0001","state":"registered","detail":"200 OK","expires_at":1791200000,"at":"2026-10-08T09:58:59Z"}
```

| Field | |
|---|---|
| `trunk` | The trunk's name |
| `node` | The node registering it; one node of a cluster at a time |
| `state` | `registering`, `registered` or `failed` |
| `detail` | Why it failed, or the response that answered |
| `expires_at` | Unix seconds when the carrier's binding lapses; `0` unless registered |
| `at` | When the node composed the message |

`GET /api/v1/trunks` gives the same, as each trunk's `registration`.
