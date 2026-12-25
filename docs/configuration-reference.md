# AthenaSIP - Configuration reference

Every setting, its default and its limits. [configuration.md](configuration.md) explains
them; this page is generated from the settings the server reads by
`athenasip --print-schema=markdown`, so edit `src/config_schema.cpp` rather than this.
`athenasip --print-schema` prints the same as a JSON Schema
([configuration.schema.json](configuration.schema.json)), which an editor can check a
file against as it is written.

A setting may also be given in the environment or on the command line, under a name made
from its key: `udp.port` is `ATHENASIP_UDP_PORT` and `--udp-port`
([Where a setting comes from](configuration.md#where-a-setting-comes-from)). These hold, or
may hold, a credential, so they have no flag:

- `datastore.url`
- `events.url`
- `events.mqtt.password`
- `push.urls`
- `push.webpush.vapid_private_key`
- `http.api.turn_shared_secret`

## `sip`

The node, and how it treats SIP.

| Setting | Takes | Default | |
|---|---|---|---|
| `sip.node_id` | text | required | This node's name. Unique in the cluster. |
| `sip.public_address` | text | none | The address this node tells others to reach it on. Needed in a container, behind NAT or a balancer; empty falls back to the bind address, or to one peers have seen this node at. |
| `sip.localnet` | list | `[]` | Prefixes on this node's side of the router, such as 192.168.0.0/16. A far end inside them is given the local address and port; everyone else the public ones. |
| `sip.websocket_allowed_origins` | list | `[]` | The web origins whose pages may open a SIP WebSocket here, such as https://console.example.com. Empty allows any; a request with no Origin, as a phone sends, is always allowed, and so is this node's own origin: https:// and sip.public_address, bare or with the WebSocket port. |
| `sip.allow_unencrypted` | true or false | `true` | False refuses to start with a udp, tcp or plain websocket listener. |
| `sip.forward_register` | one of `subscribers`, `never` | `subscribers` | A REGISTER for a domain this node does not serve (RFC 3261 10.3): subscribers forwards one from this node's own subscribers; never answers 403. |
| `sip.log_messages` | true or false | `false` | Log every message in full, not only its first line, at debug: with log.level above debug it logs nothing. Credentials are redacted. |
| `sip.session_expires` | 0, or 90 or more | `1800` | RFC 4028: the session interval, in seconds, put on a call that asked for none. 0 inserts none. |
| `sip.session_min_se` | integer, 90 or more | `90` | RFC 4028: the shortest session interval a call may negotiate, in seconds. |
| `sip.require_session_timer` | true or false | `false` | Add Require: timer when the caller did not. NOT RECOMMENDED by RFC 4028: every call to an endpoint without the extension fails. |
| `sip.max_call_duration` | integer | `0` | The longest any call is held, in seconds; each end is then sent a BYE. 0 is no limit. It cuts live calls too. |
| `sip.media_timeout` | integer | `300` | Seconds an anchored call may carry no media before each end is sent a BYE. 0 turns it off. RTCP counts, so a call on hold is not silent. |
| `sip.connect_timeout_ms` | integer | `4000` | How long opening a connection to a next hop may take, in milliseconds. |
| `sip.flow_idle_timeout` | integer | `300` | Seconds a UDP flow, or a connection that registered nobody, may sit idle before it is closed. 0 never closes one for that. Keep it above 32 (64 * T1). |
| `sip.flow_first_message_timeout` | integer | `30` | Seconds a TCP, TLS or WebSocket connection may stay open without a whole message arriving. 0 never closes one for that. |
| `sip.max_connections` | integer | `10000` | The flows the node holds at once, UDP sources included; one more is closed. 0 is no cap. |
| `sip.max_connections_per_source` | integer | `64` | The flows one address may hold at once; one more is closed. 0 is no cap. |
| `sip.max_transactions` | integer | `50000` | The transactions held at once; a new request past it is answered 503 with Retry-After. 0 is no cap. |

### `sip.auth_limits`

Digest guessing over SIP, per node: a burst allowance, then a rate per minute, 0 in either turning that limit off (docs/authentication.md, Guessing).

| Setting | Takes | Default | |
|---|---|---|---|
| `sip.auth_limits.ban_seconds` | integer | `900` | How long a ban or a closed AOR lasts, in seconds. 0 bans nothing. |

#### `sip.auth_limits.failures_source`

Wrong answers from one address; past it the address is banned for ban_seconds.

| Setting | Takes | Default | |
|---|---|---|---|
| `sip.auth_limits.failures_source.burst` | integer | `10` | Allowed at once. |
| `sip.auth_limits.failures_source.per_minute` | integer | `5` | Allowed per minute after that. |

#### `sip.auth_limits.failures_aor`

Wrong answers for one address of record; past it the AOR is closed for ban_seconds to addresses that have not lately authenticated as it.

| Setting | Takes | Default | |
|---|---|---|---|
| `sip.auth_limits.failures_aor.burst` | integer | `10` | Allowed at once. |
| `sip.auth_limits.failures_aor.per_minute` | integer | `5` | Allowed per minute after that. |

#### `sip.auth_limits.challenges_source`

Challenges sent to one address; past it a request needing one is answered 403.

| Setting | Takes | Default | |
|---|---|---|---|
| `sip.auth_limits.challenges_source.burst` | integer | `200` | Allowed at once. |
| `sip.auth_limits.challenges_source.per_minute` | integer | `600` | Allowed per minute after that. |

### `sip.timers`

The RFC 3261 section 17 timers. a to k are multiples of T1 or T4, not milliseconds. Leave them alone.

| Setting | Takes | Default | |
|---|---|---|---|
| `sip.timers.t1_rtt_ms` | integer, 1 to 65535 | `500` | T1, the round-trip estimate, in milliseconds. |
| `sip.timers.t2_max_retransmit_interval_ms` | integer, 1 to 65535 | `4000` | T2, the longest retransmit interval, in milliseconds. |
| `sip.timers.t4_network_propagation_ms` | integer, 1 to 65535 | `5000` | T4, the longest a message stays in the network, in milliseconds. |
| `sip.timers.a_invite_initial` | integer, 1 to 65535 | `1` | Timer A, the first INVITE retransmit, in T1. |
| `sip.timers.b_invite_timeout` | integer, 1 to 65535 | `64` | Timer B, the INVITE transaction timeout, in T1. |
| `sip.timers.d_invite_duration` | integer, 0 to 65535 | `64` | Timer D, the wait for response retransmits, in T1. |
| `sip.timers.e_non_invite_initial` | integer, 1 to 65535 | `1` | Timer E, the first non-INVITE retransmit, in T1. |
| `sip.timers.f_non_invite_timeout` | integer, 1 to 65535 | `64` | Timer F, the non-INVITE transaction timeout, in T1. |
| `sip.timers.g_server_invite_initial` | integer, 1 to 65535 | `1` | Timer G, the first INVITE response retransmit, in T1. |
| `sip.timers.h_server_invite_timeout` | integer, 1 to 65535 | `64` | Timer H, the wait for an ACK, in T1. |
| `sip.timers.i_server_invite_duration` | integer, 0 to 65535 | `1` | Timer I, the wait for ACK retransmits, in T4. |
| `sip.timers.j_server_non_invite_duration` | integer, 0 to 65535 | `64` | Timer J, the wait for non-INVITE retransmits, in T1. |
| `sip.timers.k_non_invite_duration` | integer, 0 to 65535 | `1` | Timer K, the wait for response retransmits, in T4. |
| `sip.timers.c_invite_proxy_ms` | integer, 180001 or more | `240000` | Timer C, how long a proxied INVITE may ring, in milliseconds. Over three minutes (RFC 3261 16.6 step 11). |

## `udp`

SIP over UDP. No section, no listener.

| Setting | Takes | Default | |
|---|---|---|---|
| `udp.enable` | true or false | `true` | A listener whose section is present is enabled unless this is false. |
| `udp.address` | text | `0.0.0.0` | The address to bind. |
| `udp.port` | integer, 0 to 65535 | required | The port to bind. Required unless enable is false. |
| `udp.public_port` | integer, 0 to 65535 | `0` | The port a router forwards to this listener, for what the node tells others. 0 is the bound port. |

## `tcp`

SIP over TCP. No section, no listener.

| Setting | Takes | Default | |
|---|---|---|---|
| `tcp.enable` | true or false | `true` | A listener whose section is present is enabled unless this is false. |
| `tcp.address` | text | `0.0.0.0` | The address to bind. |
| `tcp.port` | integer, 0 to 65535 | required | The port to bind. Required unless enable is false. |
| `tcp.public_port` | integer, 0 to 65535 | `0` | The port a router forwards to this listener, for what the node tells others. 0 is the bound port. |

## `tls`

SIP over TLS. No section, no listener.

| Setting | Takes | Default | |
|---|---|---|---|
| `tls.enable` | true or false | `true` | A listener whose section is present is enabled unless this is false. |
| `tls.address` | text | `0.0.0.0` | The address to bind. |
| `tls.port` | integer, 0 to 65535 | required | The port to bind. Required unless enable is false. |
| `tls.public_port` | integer, 0 to 65535 | `0` | The port a router forwards to this listener, for what the node tells others. 0 is the bound port. |
| `tls.cert_pem_filename` | text | none | The certificate, PEM. |
| `tls.key_pem_filename` | text | none | The certificate's key, PEM. |

## `websocket`

SIP over WebSocket (RFC 7118), for browsers. No section, no listener.

| Setting | Takes | Default | |
|---|---|---|---|
| `websocket.enable` | true or false | `true` | A listener whose section is present is enabled unless this is false. |
| `websocket.address` | text | `0.0.0.0` | The address to bind. |
| `websocket.port` | integer, 0 to 65535 | required | The port to bind. Required unless enable is false. |
| `websocket.public_port` | integer, 0 to 65535 | `0` | The port a router forwards to this listener, for what the node tells others. 0 is the bound port. |
| `websocket.tls` | true or false | `false` | Serve wss on port, with this section's certificate and key or, where those are empty, the tls section's. A page served over https can only use wss. |
| `websocket.secure_port` | integer, 0 to 65535 | `0` | A second, wss listener beside a plain one. 0 is none. Unused when tls is true. |
| `websocket.cert_pem_filename` | text | none | The wss certificate, PEM. Empty uses the tls section's. |
| `websocket.key_pem_filename` | text | none | The wss certificate's key, PEM. Empty uses the tls section's. |

## `peers`

SIP between nodes: mutual TLS under the cluster CA (docs/certificates.md), on the inter-node listener and on the flows this node opens to its peers.

| Setting | Takes | Default | |
|---|---|---|---|
| `peers.enable` | true or false | `false` | Join a cluster. Needs a shared datastore, an event bus, and tls.ca, tls.certificate and tls.key. |

### `peers.listen`

The inter-node listener, named as Dannan names a listener's settings.

| Setting | Takes | Default | |
|---|---|---|---|
| `peers.listen.address` | text | `0.0.0.0` | The address to bind. |
| `peers.listen.port` | integer, 0 to 65535 | `5062` | The port to bind. |
| `peers.listen.advertise` | text | none | What other nodes dial. The node's certificate must name it. Empty is the bind address, or sip.public_address on a wildcard bind. |

### `peers.tls`

The cluster's certificates, used by the listener and by the flows this node opens.

| Setting | Takes | Default | |
|---|---|---|---|
| `peers.tls.ca` | text | none | The cluster CA's certificate, from athenasip --ca-init. Never RSA. |
| `peers.tls.certificate` | text | none | This node's certificate, from athenasip --ca-node. Never RSA. |
| `peers.tls.key` | text | none | This node's key. |

## `cluster`

Moved to peers (2026-11-30). These keys are still read, with a warning, where there is no peers section.

| Setting | Takes | Default | |
|---|---|---|---|
| `cluster.enable` | true or false | `false` | Moved to peers.enable. |
| `cluster.address` | text | `0.0.0.0` | Moved to peers.listen.address. |
| `cluster.port` | integer, 0 to 65535 | `5062` | Moved to peers.listen.port. |
| `cluster.advertise` | text | none | Moved to peers.listen.advertise. |
| `cluster.ca` | text | none | Moved to peers.tls.ca. |
| `cluster.cert` | text | none | Moved to peers.tls.certificate. |
| `cluster.key` | text | none | Moved to peers.tls.key. |

## `datastore`

Where users, registrations and calls are kept. Each driver may have a section of its own here, named after it.

| Setting | Takes | Default | |
|---|---|---|---|
| `datastore.url` | text | required | memory:// keeps nothing over a restart and serves one node; a cluster shares redis://. |

### `datastore.redis`

The redis:// and rediss:// datastore. The URL names the server; this says how to talk to it.

| Setting | Takes | Default | |
|---|---|---|---|
| `datastore.redis.ca_file` | text | none | For rediss://: more CA certificates to trust for the server, beside the system's. The server's name is checked against its certificate. |

## `events`

The event bus: observability, presence and discovery. Each driver may have a section of its own here.

| Setting | Takes | Default | |
|---|---|---|---|
| `events.url` | text | required | local:// stays in this process; nodes find each other over mqtt://. |
| `events.status_interval` | integer | `30` | Seconds between this node's status reports on the bus. 0 reports once. |

### `events.mqtt`

The mqtt:// event bus. The URL names the broker; this says how to talk to it.

| Setting | Takes | Default | |
|---|---|---|---|
| `events.mqtt.client_id` | text | none | The MQTT client identifier, unique on the broker. Empty is athenasip-<sip.node_id>. |
| `events.mqtt.keep_alive` | integer, 1 to 65535 | `30` | MQTT keep-alive, in seconds. |
| `events.mqtt.connect_timeout_ms` | integer, 1 or more | `5000` | How long startup waits for the broker before failing, in milliseconds. |
| `events.mqtt.username` | text | none | The broker username, if not in the URL. |
| `events.mqtt.password` | text | none | The broker password, if not in the URL. |
| `events.mqtt.prefix` | text | `athenasip/` | Put before every topic, so clusters can share a broker. |
| `events.mqtt.ca_file` | text | none | For mqtts://: more CA certificates to trust for the broker, beside the system's. The broker's name is checked against its certificate. |

## `media`

The media engine that relays calls. Each driver may have a section of its own here.

| Setting | Takes | Default | |
|---|---|---|---|
| `media.url` | text | `builtin://` | builtin:// relays RTP; WebRTC (ICE, DTLS, SRTP) needs rtpengine://host:port. |

### `media.builtin`

The builtin:// relay: plain RTP from the node's own process.

| Setting | Takes | Default | |
|---|---|---|---|
| `media.builtin.bind_address` | text | `0.0.0.0` | Where the relay binds. |
| `media.builtin.public_address` | text | `0.0.0.0` | The address written into SDP, which endpoints must reach: on a host behind NAT, the public one. May be a host name, resolved at start and every minute. |
| `media.builtin.port_min` | integer, 0 to 65535 | `22000` | The bottom of the RTP port range. Behind NAT, forward the whole range. |
| `media.builtin.port_max` | integer, 0 to 65535 | `23000` | The top of the RTP port range. Above port_min, or both take their defaults. |

### `media.rtpengine`

The rtpengine:// media engine, over its ng control port.

| Setting | Takes | Default | |
|---|---|---|---|
| `media.rtpengine.engines` | list | `[]` | More engines, as host or host:port, making a pool with the URL's. A call stays on the engine it started on. |
| `media.rtpengine.timeout_ms` | integer, 1 or more | `500` | How long to wait for one ng reply before asking again, in milliseconds. |
| `media.rtpengine.attempts` | integer, 1 or more | `3` | Tries per request. An engine that answers none of them leaves the pool until it answers a ping. |
| `media.rtpengine.ping_interval` | integer, 1 or more | `10` | Seconds between pings of every engine. |
| `media.rtpengine.media_address` | text | none | The address rtpengine advertises. Empty leaves it to rtpengine's interfaces. A leg inside sip.localnet is given the node's local address. |
| `media.rtpengine.dtmf_events` | text | none | host:port this node listens on for the key presses rtpengine hears, which become SIP INFO for a leg set to info (behaviour.dtmf). An address rtpengine can reach; port 0 picks one. Empty is off. |

## `policy`

Who may call, and where a request goes. Each driver may have a section of its own here.

| Setting | Takes | Default | |
|---|---|---|---|
| `policy.url` | text | `builtin://` | builtin:// serves this node's realms and nothing more, with no script. lua:// runs scripts (docs/scripting.md). |

### `policy.lua`

The lua:// policy: routing and authorisation as Lua scripts (docs/scripting.md).

| Setting | Takes | Default | |
|---|---|---|---|
| `policy.lua.path` | list | `[]` | Directories searched, in order, for the entry script and for require. The standard scripts are searched last. |
| `policy.lua.entry` | text | `main.lua` | The script that defines the hooks. With none on the path, the standard one, which behaves as builtin://. |
| `policy.lua.instruction_limit` | integer, 1000 or more | `1000000` | Lua instructions one hook call may run, not counting time waiting on the store. |
| `policy.lua.timeout_ms` | integer, 1 or more | `5000` | How long one hook call may take, waiting included, in milliseconds. |
| `policy.lua.memory_limit_mb` | integer, 1 or more | `64` | Megabytes the scripts may hold. |

## `plugins`

Plugin modules, loaded at start.

| Setting | Takes | Default | |
|---|---|---|---|
| `plugins.path` | list, or one value | `[]` | Directories of plugin modules (.so, .dylib, .dll). |

## `push`

RFC 8599 push notifications. Off with no urls. Each driver may have a section of its own here.

| Setting | Takes | Default | |
|---|---|---|---|
| `push.urls` | list | `[]` | One push service per entry: apns://, fcm://, webpush://. |
| `push.timeout` | integer, 1 to 30 | `10` | Seconds a request waits for the client to re-register after a push (RFC 8599 5.6.2). |
| `push.refresh` | integer, 121 or more | `180` | Seconds before a push binding expires that a push asks the client to refresh it (RFC 8599 5.5). A push binding must then ask for at least this plus 60. |

### `push.apns`

Apple Push Notification service, for apns:// in push.urls.

| Setting | Takes | Default | |
|---|---|---|---|
| `push.apns.key_file` | text | required | The APNs key Apple issues (AuthKey_<key ID>.p8). |
| `push.apns.key_id` | text | required | The key's ten-character ID. |
| `push.apns.team_id` | text | required | The developer team's ten-character ID. |
| `push.apns.environment` | one of `production`, `sandbox` | `production` | sandbox for an app built for development. |
| `push.apns.ttl` | integer, 0 or more | `60` | Seconds APNs keeps trying to deliver the push. 0 is now or not at all. |
| `push.apns.api_base` | text | none | Only to go through a proxy: an https URL. Empty follows environment. |
| `push.apns.ca_file` | text | none | More CA certificates to trust, beside the system's. |

### `push.fcm`

Firebase Cloud Messaging, for fcm:// in push.urls.

| Setting | Takes | Default | |
|---|---|---|---|
| `push.fcm.service_account` | text | required | The service-account JSON file the Firebase console gives you. |
| `push.fcm.ttl` | integer, 0 or more | `60` | Seconds FCM keeps trying to deliver the push. |
| `push.fcm.api_base` | text | `https://fcm.googleapis.com` | Only to go through a proxy. |
| `push.fcm.ca_file` | text | none | More CA certificates to trust, beside the system's. |

### `push.webpush`

Web Push (RFC 8030) with VAPID (RFC 8292), for webpush:// in push.urls.

| Setting | Takes | Default | |
|---|---|---|---|
| `push.webpush.vapid_private_key` | text | required | A P-256 private key, PEM: openssl ecparam -name prime256v1 -genkey -noout -out vapid.pem. |
| `push.webpush.subject` | text | required | A mailto: or https: URI a push service can reach you at. |
| `push.webpush.ttl` | integer, 0 or more | `60` | Seconds the push service keeps trying. |
| `push.webpush.ca_file` | text | none | More CA certificates to trust, beside the system's. |
| `push.webpush.allow_private_destinations` | true or false | `false` | Push to a subscription URL that resolves to a private, loopback or link-local address. Off, so a subscriber cannot make the node POST to a service inside its network; on for a push service of your own on such an address. |

## `behaviour`

The defaults for what differs between SIP servers. A realm overrides any of them over the API.

| Setting | Takes | Default | |
|---|---|---|---|
| `behaviour.media_anchor` | true or false | `true` | Relay media through the media engine. False leaves it end to end, which fails behind NAT. |
| `behaviour.media_profile` | one of `mirror`, `transport`, `webrtc`, `rtp`, `srtp` | `mirror` | What each leg's media is offered as: mirror gives each leg what it offered; the others are explained in docs/behaviour.md. |
| `behaviour.dtmf` | one of `auto`, `rfc4733`, `info`, `inband` | `auto` | How a leg sends key presses: RFC 4733 telephone-events, SIP INFO or tones in the audio. auto reads it from what the leg offers. The engine converts between legs that differ; docs/behaviour.md. |
| `behaviour.qualify_interval` | 0, or 5 to 86400 | `0` | Seconds between OPTIONS to a registered client. 0 is never. |
| `behaviour.rewrite_contact` | true or false | `false` | Rewrite a registering client's Contact to the address it was seen at. |

## `log`

What the node logs, and how.

| Setting | Takes | Default | |
|---|---|---|---|
| `log.level` | one of `all`, `debug`, `info`, `warn`, `error` | `debug` | The least severe message logged. all is debug. |
| `log.format` | one of `text`, `json` | `text` | One line of text per message, or one JSON object. |

## `presence`

The node as the notifier for the dialog package (BLF) and presence (docs/design/presence.md).

| Setting | Takes | Default | |
|---|---|---|---|
| `presence.enable` | true or false | `true` | False proxies SUBSCRIBE and PUBLISH to the devices, as any request. |
| `presence.min_expires` | integer, 1 or more | `60` | The shortest subscription or publication accepted, in seconds; 423 below it. |
| `presence.max_expires` | integer, 1 or more | `3600` | The longest subscription or publication granted, in seconds. |
| `presence.reconcile` | integer, 0 or more | `30` | Seconds between each node's rereading of the state its subscriptions watch, catching what the event bus did not carry; 0 never. |

## `calls`

The record of calls.

| Setting | Takes | Default | |
|---|---|---|---|
| `calls.history_retention` | integer | `2592000` | Seconds an ended call's record is kept. 0 keeps records for ever. |

## `http`

The admin API, the console and the file server. No section, no listener.

| Setting | Takes | Default | |
|---|---|---|---|
| `http.address` | text | `127.0.0.1` | The address plain HTTP binds. Loopback unless set, since it carries passwords and session tokens in clear; a node warns when it binds any other without TLS. |
| `http.port` | integer, 0 to 65535 | required | The port to bind. |
| `http.allowed_origins` | list | `[]` | The web origins whose pages may call the API and read the files (CORS), such as https://console.example.com, for a console served elsewhere. Exactly as a browser sends them: no path, no default port, no *. Empty allows none; the node's own page needs no entry. |

### `http.tls`

An HTTPS listener beside the plain one. Browsers give the microphone only to a secure page.

| Setting | Takes | Default | |
|---|---|---|---|
| `http.tls.enable` | true or false | `false` | Serve HTTPS. |
| `http.tls.address` | text | none | The address HTTPS binds. Empty is http.address when that is set, otherwise every interface. |
| `http.tls.port` | integer, 0 to 65535 | `8443` | The port to bind. |
| `http.tls.cert_pem_filename` | text | none | The certificate, PEM. Empty uses the tls section's. |
| `http.tls.key_pem_filename` | text | none | The certificate's key, PEM. Empty uses the tls section's. |

### `http.api`

The admin and client API (docs/api/openapi.yaml).

| Setting | Takes | Default | |
|---|---|---|---|
| `http.api.enable` | true or false | `true` | Serve the API when its section is present. |
| `http.api.session_lifetime` | integer, 1 or more | `43200` | An admin session's absolute lifetime, in seconds. |
| `http.api.session_idle` | integer | `3600` | How long an admin session may sit unused, in seconds. 0 turns the check off. |
| `http.api.ice_servers` | list | `[]` | STUN and TURN URLs handed to web clients, each a URL or a map with url. They do not affect this node's own media. |
| `http.api.turn_shared_secret` | text | none | The secret shared with the TURN server (coturn's static-auth-secret), from which expiring credentials are minted. Empty serves turn: URLs without credentials. |
| `http.api.turn_credential_ttl` | integer, 1 or more | `3600` | How long a minted TURN credential lasts, in seconds. |

#### `http.api.rate_limits`

A burst allowance, then a rate per minute. 0 in either turns that limit off.

#### `http.api.rate_limits.open`

Open routes, unknown endpoints and credentials that do not resolve, by source address.

| Setting | Takes | Default | |
|---|---|---|---|
| `http.api.rate_limits.open.burst` | integer | `30` | Requests allowed at once. |
| `http.api.rate_limits.open.per_minute` | integer | `30` | Requests allowed per minute after that. |

#### `http.api.rate_limits.login_source`

Sign-ins, by source address.

| Setting | Takes | Default | |
|---|---|---|---|
| `http.api.rate_limits.login_source.burst` | integer | `10` | Requests allowed at once. |
| `http.api.rate_limits.login_source.per_minute` | integer | `5` | Requests allowed per minute after that. |

#### `http.api.rate_limits.login_user`

Sign-ins, by username.

| Setting | Takes | Default | |
|---|---|---|---|
| `http.api.rate_limits.login_user.burst` | integer | `5` | Requests allowed at once. |
| `http.api.rate_limits.login_user.per_minute` | integer | `1` | Requests allowed per minute after that. |

#### `http.api.rate_limits.session`

A signed-in caller, by session.

| Setting | Takes | Default | |
|---|---|---|---|
| `http.api.rate_limits.session.burst` | integer | `60` | Requests allowed at once. |
| `http.api.rate_limits.session.per_minute` | integer | `300` | Requests allowed per minute after that. |

### `http.files`

A static file server, for the console.

| Setting | Takes | Default | |
|---|---|---|---|
| `http.files.enable` | true or false | `true` | Serve files when the section is present. |
| `http.files.path` | text | none | The directory served. |
| `http.files.spa` | true or false | `true` | Answer a path that matches no file with index.html, so a single-page app's routes survive a reload. Never for /api/ or a path with a file extension. |
