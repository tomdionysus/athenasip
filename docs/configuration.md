# AthenaSIP - Configuration

One YAML file, over which `secrets.yaml`, the environment and the command line may each be
laid ([Where a setting comes from](#where-a-setting-comes-from)). With no `--config`, the
node reads:

1. `$ATHENASIP_CONFIG`, when it is set
2. otherwise `/etc/athenasip/config.yaml`, when it exists
3. otherwise `~/.athenasip/config.yaml`

A file named by `--config` or `$ATHENASIP_CONFIG` must exist. With none of the others, the
settings may all come from the environment and the command line.

[`config/config.example.yaml`](../config/config.example.yaml) shows the settings in place,
and the [reference](configuration-reference.md) lists every one with its default and limits.
An unknown `behaviour` value, a missing required key or an unparseable value stops the
node at startup. A key the node does not know is logged as a warning naming the key that
was probably meant (`'udp.prot' is not a setting, and is ignored - did you mean
'udp.port'?`), and ignored.

An editor can check the file as it is written. `athenasip --print-schema` prints the
settings as a JSON Schema, the same as
[`configuration.schema.json`](configuration.schema.json); with the YAML language server
(VS Code's YAML extension, among others), save it beside the file and name it on the
file's first line:

```sh
athenasip --print-schema > /etc/athenasip/configuration.schema.json
```

```yaml
# yaml-language-server: $schema=configuration.schema.json
```

## Minimal configuration

```yaml
sip:
  node_id: sip-0001

udp:
  port: 5060
```

`sip.node_id` is the only required key. A listener section that is present is enabled and
needs a `port`; a node with no listener section listens for nothing. The plugin URLs
default to `memory://`, `local://` and `builtin://`, which need no external service. The
admin API and console need an [`http`](#http) section.

## Where a setting comes from

Each of these overrides the ones above it, one setting at a time:

1. the default
2. the configuration file
3. `secrets.yaml` in the same directory as that file, when there is one: the same keys, for
   what should not be in a file that is shared or kept in version control
4. the environment: `ATHENASIP_` and the key in capitals, with `_` for each `.`
5. the command line: `--` and the key, with `-` for each `.` and `_`

| Key | Variable | Option |
|---|---|---|
| `udp.port` | `ATHENASIP_UDP_PORT=5060` | `--udp-port 5060` or `--udp-port=5060` |
| `sip.log_messages` | `ATHENASIP_SIP_LOG_MESSAGES=true` | `--sip-log-messages` |
| `sip.localnet` | `ATHENASIP_SIP_LOCALNET=10.0.0.0/8,192.168.0.0/16` | `--sip-localnet 10.0.0.0/8 --sip-localnet 192.168.0.0/16` |

- A list given in the environment or on the command line replaces the whole list below it.
- A setting that holds, or may hold, a credential has a variable and no option, since other
  users of the machine can read a command line. The [reference](configuration-reference.md)
  names them; `datastore.url` and `events.url` are among them.
- `http.api.ice_servers`, `plugins.path`, and the settings of a driver loaded from
  `plugins.path`, are read from the files only. So is the older `cluster` section.
- Giving any setting of a listener makes its section, which enables the listener.
- The node logs which settings the environment and the command line gave, and from which
  variable or option, never the value. `--print-config` lists them the same way at its top.

## Inspecting a node

| Command | What it does |
|---|---|
| `athenasip --print-config` | Prints the effective configuration (files, environment, command line and defaults resolved) as YAML, names where it came from, and exits. Plugin sections are copied through as written. The output is itself a configuration: saved and loaded, it runs the same node. |
| `athenasip --print-schema` | Prints every setting with its type, default and limits as a JSON Schema; `--print-schema=markdown` prints the [reference](configuration-reference.md). Reads no file. |
| `athenasip --check` | Tries the datastore, event bus, media engine, each certificate a listener needs and, in a cluster, a mutual-TLS handshake with each node that reports itself up. Prints `ok` or `FAIL` per item; exits 0 if all passed, 1 otherwise. With a `stun:` server in `http.api.ice_servers`, also asks it what address the node is seen from and compares that with `sip.public_address`. Push services are not tried. Starts and changes nothing, so it is safe beside a running node. Passwords in URLs are masked. |

```
ok    configuration        /etc/athenasip/config.yaml
ok    datastore            redis 0.0.1 at redis://:***@127.0.0.1:6379/3
ok    events               mqtt 0.0.1 at mqtt://10.101.1.10:1883
FAIL  peer node-b          10.0.0.2:5062 - Connection refused
```

## `sip`

| Key | Default | Meaning |
|---|---|---|
| `node_id` | required | This node's name, unique across the cluster. Used on the event bus and in `GET /api/v1/nodes`. |
| `public_address` | unset | The address written into `Via`, `Record-Route` and `Service-Route` and published in the node list. Set it when the node binds `0.0.0.0` in a container, behind a load balancer or behind NAT; leave it unset on a single-homed host. Unset, a node in a cluster can find it for itself: see [The node's own address](architecture.md#the-nodes-own-address). |
| `localnet` | `[]` | Prefixes on the node's own side of the router, e.g. `["192.168.0.0/16", "10.0.0.0/8"]`. A peer inside one is given the node's local address and port instead of `public_address` (Asterisk's `localnet`). A bare address is a prefix of one. |
| `allow_unencrypted` | `true` | Permit SIP over plain UDP, TCP and WS. When `false`, the node refuses to start with a `udp`, `tcp` or plain `websocket` listener enabled (including a plain `websocket.port` beside `secure_port`), and dials only TLS. |
| `forward_register` | `subscribers` | A REGISTER for a domain this node does not serve (RFC 3261 10.3 step 1). `subscribers` forwards it, by DNS (RFC 3263), for a sender who is one of this node's subscribers: one already registered here over a reliable connection, or one answering a 407 for this node's realm. The node puts itself on the Path, so the far registrar's calls come back down the same connection. `never` answers 403. Either way nobody else's REGISTER is relayed. |
| `log_messages` | `false` | Log every SIP message in full (headers and body) rather than its first line. Digest headers are logged as `<redacted>`. Logged at `debug`, so `log.level` must be `debug` too. |
| `connect_timeout_ms` | `4000` | How long to spend opening a connection to a next hop the node has no flow to (RFC 3261 16.6 step 7). |
| `flow_idle_timeout` | `300` | Seconds a UDP flow, or a connection that registered nobody, may sit idle before the node closes it. `0` never closes one for that. A connection a subscriber registered over is kept however quiet (RFC 5626 keeps it alive). The peer's next datagram makes a new flow. |
| `flow_first_message_timeout` | `30` | Seconds a TCP, TLS or WebSocket connection may stay open without a whole message arriving. `0` never closes one for that. |
| `max_connections` | `10000` | The flows the node holds at once, UDP sources included; one more is closed. `0` is no cap. |
| `max_connections_per_source` | `64` | The flows one address may hold at once; one more is closed. `0` is no cap. |
| `media_timeout` | `300` | Seconds an anchored call may carry no RTP or RTCP before the node releases it. `0` is off. |
| `session_expires` | `1800` | Session interval (RFC 4028 8.1) added to an INVITE that carried none. `0` adds none. Below 90 is refused and the default kept; below 1800 is accepted with a warning. |
| `session_min_se` | `90` | Shortest session interval the node accepts. Below 90 is refused and the default kept. |
| `max_call_duration` | `0` | Longest any call is held, in seconds. `0` is no cap. |
| `require_session_timer` | `false` | Add `Require: timer` when the caller did not advertise support. An endpoint without RFC 4028 then answers 420 and the call fails. |
| `timers` | see below | RFC 3261 transaction timers. |

### Addresses behind NAT

```yaml
sip:
  public_address: 203.0.113.5
  localnet: ["192.168.0.0/16", "10.0.0.0/8"]
udp:
  port: 5060
  public_port: 5080   # the port the router forwards, when it differs
```

Peers outside `localnet` are given `public_address` and the listener's `public_port`;
peers inside are given the local address and bound port. The builtin media relay follows
the same rule for the address it writes into SDP. rtpengine chooses its own addresses.

### Ending dead calls

An endpoint that loses power sends no BYE. Four settings bound how long the node holds
such a call:

| Setting | Reaches | Misses |
|---|---|---|
| `media_timeout` | Calls this node anchors | Media that goes end to end |
| `session_expires` | Calls whose callee implements RFC 4028 | Two endpoints that do not |
| `max_call_duration` | Every call | Cannot tell a live call from a dead one |
| `require_session_timer` | Every call that is set up | Fails calls to endpoints without RFC 4028 |

The first two cover most deployments. When `media_timeout` or `max_call_duration` fires,
the node sends each end a BYE and releases the call. When a session timer lapses it releases
the call and sends nothing: RFC 4028 8.3 forbids a proxy's BYE there, and the ends run their
own timers.

A caller that asks for an interval below `session_min_se` and advertises
`Supported: timer` is answered 422 with `Min-SE`. One that does not advertise it has its
interval raised to `session_min_se` on the way through. The node never names a refresher.

### `timers`

Change these only with a specific reason. A to K are multiples of T1 or T4 (RFC 3261 17).

| Key | Default | Timer |
|---|---|---|
| `t1_rtt_ms` | `500` | T1, round-trip estimate (ms) |
| `t2_max_retransmit_interval_ms` | `4000` | T2, retransmission ceiling (ms) |
| `t4_network_propagation_ms` | `5000` | T4, longest a message stays in the network (ms) |
| `a_invite_initial` | `1` x T1 | A, INVITE client retransmit interval |
| `b_invite_timeout` | `64` x T1 | B, INVITE client timeout |
| `d_invite_duration` | `64` x T1 | D, INVITE client wait for response retransmissions |
| `e_non_invite_initial` | `1` x T1 | E, non-INVITE client retransmit interval |
| `f_non_invite_timeout` | `64` x T1 | F, non-INVITE client timeout |
| `k_non_invite_duration` | `1` x T4 | K, non-INVITE client wait for response retransmissions |
| `g_server_invite_initial` | `1` x T1 | G, INVITE server final-response retransmit interval |
| `h_server_invite_timeout` | `64` x T1 | H, INVITE server wait for ACK |
| `i_server_invite_duration` | `1` x T4 | I, INVITE server wait for ACK retransmissions |
| `j_server_non_invite_duration` | `64` x T1 | J, non-INVITE server wait for request retransmissions |
| `c_invite_proxy_ms` | `240000` | C, how long a proxied INVITE may stay provisional (RFC 3261 16.6 step 11), in ms. Must be larger than 180000; a smaller value is refused and the default kept. |

### Routing to a host name

Not configurable. A request URI that names a host is resolved per RFC 3263: NAPTR, then
SRV, then A/AAAA, trying each target in turn. The nameservers come from
`/etc/resolv.conf`; each query is tried for five seconds, twice round, and answers are
cached for their TTL.

## Listeners

Each of `udp`, `tcp`, `tls` and `websocket` is optional.

| Key | Default | Meaning |
|---|---|---|
| `enable` | `true` if the section is present | Whether the listener starts |
| `address` | `0.0.0.0` | Bind address |
| `port` | required when enabled | Bind port. Conventionally 5060 for `udp` and `tcp`, 5061 for `tls`. |
| `public_port` | the bound port | The port a router forwards to this listener |

`tcp`, `udp` and plain `websocket` are unencrypted.

### `tls`

| Key | Meaning |
|---|---|
| `cert_pem_filename` | PEM server certificate |
| `key_pem_filename` | PEM private key |

Also the fallback certificate for `websocket` and `http.tls`.

### `websocket`

SIP over WebSocket (RFC 7118).

| Key | Default | Meaning |
|---|---|---|
| `tls` | `false` | Make this listener `wss`. Needs `cert_pem_filename` and `key_pem_filename` in this section. |
| `secure_port` | `0` (none) | A second, `wss` listener beside the plain one. Uses this section's certificate, or the `tls` section's. Must differ from `port`. Ignored when `tls` is `true`. |
| `cert_pem_filename`, `key_pem_filename` | unset | Certificate and key for the secure listener |

A page served over HTTPS may only open `wss`, so a browser client needs one of the two.

## `cluster`

The inter-node listener: SIP over mutual TLS between nodes.
[Certificates](certificates.md) covers making the files.

| Key | Default | Meaning |
|---|---|---|
| `enable` | `false` | Whether this node is part of a cluster |
| `address` | `0.0.0.0` | Bind address |
| `port` | `5062` | Bind port |
| `advertise` | derived | The name or address peers dial; the node's certificate must name it. Unset, it is the bind address, or `sip.public_address` when bound to `0.0.0.0`. |
| `ca`, `cert`, `key` | required when enabled | Cluster CA certificate, this node's certificate and its key |

## Plugins: `datastore`, `events`, `media`

Each takes a `url` whose scheme selects the driver, and an optional section named after
the driver for what a URL cannot express. [Plugins](plugins.md) describes the contract.

### `datastore`

| URL | Driver |
|---|---|
| `memory://` (default) | In-process. Nothing survives a restart. Single node only. |
| `redis://[user:password@]host[:port][/db]` | [Redis](https://redis.io/). Shared by a cluster and survives restarts. Port defaults to 6379. `rediss://` and `redis+ssl://` are the same driver over TLS. |

### `events`

| Key | Default | Meaning |
|---|---|---|
| `url` | `local://` | `local://` keeps events in-process. `mqtt://[user:password@]host[:port][,host[:port]...]` publishes to a broker (port 1883 by default), or the first of several that answers, which is also how nodes discover each other. |
| `status_interval` | `30` | Seconds between retained node-status messages. `0` publishes once at startup. |

`events.mqtt`:

| Key | Default | Meaning |
|---|---|---|
| `client_id` | `athenasip-<node_id>` | MQTT client identifier; must be unique on the broker |
| `keep_alive` | `30` | MQTT keep-alive, seconds |
| `connect_timeout_ms` | `5000` | How long startup waits for the broker before failing |
| `username`, `password` | unset | Broker credentials, if not in the URL |
| `prefix` | `athenasip/` | Topic level prepended to everything published and subscribed, so clusters can share a broker |

[Events](events.md) lists the topics.

### `media`

| URL | Driver |
|---|---|
| `builtin://` (default) | Relays plain RTP from the node's own process. Declines offers that need ICE, DTLS or SRTP; the SDP then passes through untouched and media goes end to end. |
| `rtpengine://host[:port]` | [rtpengine](https://github.com/sipwise/rtpengine) over its ng control port (2223 by default). Required for WebRTC and SRTP. With `media.rtpengine.engines` the host may be left out. |

`media.builtin`:

| Key | Default | Meaning |
|---|---|---|
| `bind_address` | `0.0.0.0` | Where the relay binds |
| `public_address` | `0.0.0.0` | The address written into SDP. Must be reachable by endpoints: on a NAT'd host, the public address. May be a host name, resolved at start and every minute; while it does not resolve, the relay declines. |
| `port_min`, `port_max` | `22000`, `23000` | RTP port range. Behind NAT, forward the whole range. |

`media.rtpengine`:

| Key | Default | Meaning |
|---|---|---|
| `engines` | none | More engines, as `host[:port]`, making a pool with the URL's. See [Media](media.md#more-than-one-engine). |
| `timeout_ms` | `500` | Wait for one ng reply before asking again |
| `attempts` | `3` | Total tries per request. An engine that gives no answer in all of them is taken out of the pool until it answers a ping. |
| `ping_interval` | `10` | Seconds between pings of every engine |
| `media_address` | unset | Address rtpengine should advertise. Leave unset to let rtpengine's interface configuration decide. May be a host name. A leg inside `sip.localnet` is given the node's local address instead. |
| `dtmf_events` | unset | `host:port` this node listens on for the key presses rtpengine hears, which it sends on as SIP INFO to a leg set to `info` ([Media](media.md#dtmf)). An address rtpengine can reach; port `0` picks one. Unset, key presses towards an INFO leg are not converted. |

Whether media is anchored at all is [`behaviour.media_anchor`](#behaviour).

## `policy`

Who may call, and where a request goes.

| Key | Default | Meaning |
|---|---|---|
| `url` | `builtin://` | `builtin://` or `lua://` |

`builtin://` serves this node's realms and nothing more, with no script: a caller whose
From is in a realm here proves it with Digest, anybody may call into a realm here, a
request for a realm here goes to its subscriber's devices and any other request goes to
its Request-URI.

`lua://` makes those decisions Lua scripts, in `policy.lua`; with no script of your own
it runs the standard one, which does exactly what `builtin://` does.
Trunks to carriers need `lua://`, with the standard `athenasip.trunks` script or your own:
[Your first trunk](quick-start/first-trunk.md). [Scripting](scripting.md) has the
settings, the hooks and the library. Changing `url` takes a restart; changing the scripts
takes `systemctl reload athenasip`.

## `plugins`

| Key | Default | Meaning |
|---|---|---|
| `path` | unset | A directory, or a list of them, holding plugin modules (`.so`, `.dylib`, `.dll`) to load at start. See [Building a module](plugins.md#building-a-module); `athenasip --list-plugins` shows what loaded. |

## `push`

Push notifications ([RFC 8599](https://www.rfc-editor.org/rfc/rfc8599)) wake a client that
is asleep, as a phone's operating system puts a SIP app to sleep. A client asks for push
by putting `pn-provider`, `pn-prid` and, for some services, `pn-param` on the Contact of
its REGISTER. Off unless `urls` names a service.

| Key | Default | Meaning |
|---|---|---|
| `urls` | `[]` | The push services this node uses, one driver each: `apns://`, `fcm://`, `webpush://`. Each takes a section named after it, below. |
| `timeout` | `10` | Seconds a call waits for the client to wake and register again before the next target is tried, or the caller gets 480. 1 to 30. |
| `refresh` | `180` | Seconds before a push binding expires that the client is pushed to refresh it. Over 120. A client asking for push must register for at least `refresh` + 60 seconds, or it gets 423. |

What the node does:

- A REGISTER asking for a service this node runs is answered 200 with
  `Feature-Caps: *;+sip.pns="<service>"`, and the binding is marked for push. A service it
  does not run, or a Contact missing what the service needs, is 555.
- A call or other new request for a push binding sends a push and holds the request until
  the client registers again, then sends it down the new connection. Any node of a cluster
  can do this, and the client may register again through any node.
- A push binding stays when the client's connection closes, unlike any other: it is what
  wakes the client.
- The `pn-*` parameters are never shown in the admin API or on the event bus.

`push.fcm`, for Android through [Firebase Cloud Messaging](https://firebase.google.com/docs/cloud-messaging).
The client's `pn-param` is the Firebase project ID and `pn-prid` its registration token:

| Key | Default | Meaning |
|---|---|---|
| `service_account` | required | Path to the service-account JSON file the Firebase console gives you |
| `ttl` | `60` | Seconds FCM keeps trying to deliver the push |
| `api_base` | `https://fcm.googleapis.com` | Only to go through a proxy |
| `ca_file` | system roots | Extra CA certificates to trust |

`push.webpush`, for browsers ([RFC 8030](https://www.rfc-editor.org/rfc/rfc8030)). The
client's `pn-prid` is its push subscription URL and it has no `pn-param`. The node signs
each push with its VAPID key ([RFC 8292](https://www.rfc-editor.org/rfc/rfc8292)) and gives
the public half to clients as `+sip.vapid`:

| Key | Default | Meaning |
|---|---|---|
| `vapid_private_key` | required | Path to a P-256 private key in PEM: `openssl ecparam -name prime256v1 -genkey -noout -out vapid.pem` |
| `subject` | required | A `mailto:` or `https:` URI the push service can contact you at |
| `ttl` | `60` | Seconds the push service keeps trying |
| `ca_file` | system roots | Extra CA certificates to trust |

`push.apns`, for iOS through the [Apple Push Notification service](https://developer.apple.com/documentation/usernotifications/sending-notification-requests-to-apns).
The client's `pn-param` is the Team ID and the topic, separated by the first period
(`DEF123GHIJ.com.example.app.voip`), and `pn-prid` its device token. A topic ending in
`.voip` gets a VoIP (PushKit) push, only ever for a call: iOS cuts off an app that takes a
VoIP push without ringing, so such a client is not pushed to refresh its registration and
must refresh it itself. Any other topic gets a background push (`content-available`,
priority 5). The node signs a token with the team's APNs key and sends over HTTP/2, keeping
one connection open to Apple. A binding for another team's app is 555:

| Key | Default | Meaning |
|---|---|---|
| `key_file` | required | Path to the APNs key (`AuthKey_<key ID>.p8`) from Certificates, Identifiers & Profiles > Keys in the Apple developer account |
| `key_id` | required | The key's ten-character ID, shown beside it there |
| `team_id` | required | The developer team's ten-character ID, as the app's `pn-param` starts |
| `environment` | `production` | `sandbox` for an app built for development, which APNs knows by a different host |
| `ttl` | `60` | Seconds APNs keeps trying to deliver the push. `0` is deliver now or not at all |
| `api_base` | from `environment` | Only to go through a proxy |
| `ca_file` | system roots | Extra CA certificates to trust |

## `behaviour`

```yaml
behaviour:
  media_anchor: true
  media_profile: mirror
  qualify_interval: 0
  rewrite_contact: false
```

| Key | Default | Meaning |
|---|---|---|
| `media_anchor` | `true` | Route media through the media engine |
| `media_profile` | `mirror` | What a leg is offered: `mirror`, `transport`, `rtp`, `webrtc` or `srtp` |
| `qualify_interval` | `0` | Seconds between OPTIONS to each registered client; `0` is never, otherwise 5 to 86400 |
| `rewrite_contact` | `false` | Rewrite forwarded Contacts to the address a message came from |

These are the server defaults. Realms and subscribers override them over the admin API.
[Behaviour](behaviour.md) explains each setting and the overrides.

## `log`

| Key | Default | Values |
|---|---|---|
| `level` | `debug` | `debug`, `info`, `warn`, `error` |
| `format` | `text` | `text`, or `json` for one object per line |

```json
{"at":"2026-10-03T19:44:20Z","level":"info","scope":"channel tls://10.101.1.164:33083","message":"Connected"}
```

`scope` is the component that wrote the line, nested scopes joined with `/`; it is absent
when there is none.

## `calls`

| Key | Default | Meaning |
|---|---|---|
| `history_retention` | `2592000` (30 days) | Seconds a call record is kept in the datastore. `0` keeps them for ever. |

A call that ends leaves a record, whether it was answered or not: busy, no answer and a wrong
number are there too. One kind is counted and not kept: an INVITE this node's policy refused, or
challenged, before sending it on, from a caller who proved nothing. That is nearly always a scanner.
`athenasip_invites_refused_total` in `/metrics` counts them by code, and the log has a line for them
at most once a minute. `GET /api/v1/call-records` lists the records, newest first, with the trunk
each side ran over, and the console shows them on Calls.

## `presence`

| Key | Default | Meaning |
|---|---|---|
| `enable` | `true` | The node is the notifier for `presence` and `dialog`, and takes PUBLISH. `false` proxies SUBSCRIBE and PUBLISH to the devices, as any request. |
| `min_expires` | `60` | The shortest subscription or publication, in seconds; 423 below it. |
| `max_expires` | `3600` | The longest granted, in seconds. |
| `reconcile` | `30` | Seconds between each node's rereading of what its subscriptions watch, which catches a change the event bus did not carry. `0` never. |

[Presence and BLF](presence.md) has what a watcher is told and who may watch whom.

## `http`

The admin API and the console. Without this section neither is served.

```yaml
http:
  address: 0.0.0.0
  port: 8080
  tls:
    enable: true
    port: 8443
  api:
    enable: true
  files:
    path: "../admin/"
```

| Key | Default | Meaning |
|---|---|---|
| `address` | `127.0.0.1` | Plain HTTP bind address. Loopback unless set, since plain HTTP carries passwords and session tokens in clear; the node warns at start when it binds anything else |
| `port` | required | Plain HTTP port. When it cannot be opened the node does not start. |
| `allowed_origins` | `[]` | Web origins whose pages may call the API and read the files, for a console served elsewhere such as [Tir Admin](console-plugin.md): `["https://console.example.com"]`. Exactly as a browser sends them: no path, no default port, no `*`. The node's own page needs no entry. |
| `tls.enable` | `false` | Add an HTTPS listener serving the same API and console |
| `tls.address` | `http.address` when that is set, otherwise `0.0.0.0` | HTTPS bind address |
| `tls.port` | `8443` | HTTPS port |
| `tls.cert_pem_filename`, `tls.key_pem_filename` | the `tls` section's | HTTPS certificate and key. With neither available the node does not start. |

The console's softphone needs HTTPS (a browser grants no microphone otherwise) and
therefore a `wss` listener.

### `http.api`

Enabled when the section is present. Users sign in with `POST /api/v1/auth/login`; see
[Authentication](authentication.md). `http.api.tokens` is refused at startup.

| Key | Default | Meaning |
|---|---|---|
| `enable` | `true` | Serve `/api/v1`, and `/metrics` in the Prometheus text format ([Media](media.md#is-media-flowing)) |
| `session_lifetime` | `43200` | Seconds a login lasts. Cannot be `0`. |
| `session_idle` | `3600` | Seconds a login survives unused. `0` is off. |
| `rate_limits` | see below | Request limits |
| `ice_servers` | `[]` | STUN and TURN URLs handed to web clients by `GET /api/v1/subscriber/{realm}/config`, e.g. `- url: "stun:stun.example.com:3478"` |
| `turn_shared_secret` | unset | coturn `static-auth-secret`. The node mints time-limited TURN credentials under it. Without it a `turn:` URL is served with no credential, and the node warns at startup. |
| `turn_credential_ttl` | `3600` | Seconds a minted TURN credential is valid. Cannot be `0`. |

`rate_limits` entries take `burst` (requests allowed at once) and `per_minute` (refill
rate). `0` in either turns that limit off. A refusal is `429` with `Retry-After`.

| Limit | Applies to | Keyed by | Default |
|---|---|---|---|
| `open` | No credential, an unknown endpoint, an unresolved token | source address | `{ burst: 30, per_minute: 30 }` |
| `login_source` | The login, on top of `open` | source address | `{ burst: 10, per_minute: 5 }` |
| `login_user` | The login, on top of `open` | username | `{ burst: 5, per_minute: 1 }` |
| `session` | A signed-in caller | session | `{ burst: 60, per_minute: 300 }` |

Limits are per node and in memory. Behind a reverse proxy every caller has the proxy's
address: turn `open` and `login_source` off and limit at the proxy.

### `http.files`

Enabled when the section is present.

| Key | Default | Meaning |
|---|---|---|
| `enable` | `true` | Serve static files from the admin listener. `/api/` and `/metrics` are routed first. |
| `path` | unset | Document root: the built console |
| `spa` | `true` | Answer a `GET` or `HEAD` for a path with nothing behind it with `index.html`, so client-side routes survive a reload. Never applied under `/api/` or to a path with a file extension. |

## Not in the file

Realms, subscribers and users are provisioned over the admin API
([`api/openapi.yaml`](api/openapi.yaml)) and stored in the datastore, so a cluster shares
them.
