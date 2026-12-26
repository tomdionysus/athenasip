# AthenaSIP - Troubleshooting

Find the symptom, then the log line or response code, then the fix. Log lines are quoted
as the node writes them; `<...>` stands for the part that varies.
[How a call works](how-a-call-works.md) explains the steps these come from.

## Where to look

| Tool | What it tells you |
|---|---|
| The log | Each refusal is logged with its reason and the code sent. Keep `log.level` at `debug` or `info` while investigating. |
| `sip.log_messages: true`, with `log.level: debug` | Every SIP message in full, including the SDP. Digest headers are redacted. |
| `athenasip --check` | Tries the datastore, event bus, media engine, routing scripts, every certificate and, in a cluster, each peer, and locates each trunk. Safe beside a running node. |
| `athenasip --check-trunks` | Whether each trunk's carrier answers an OPTIONS, and how fast. Sends to the carriers, so it is not part of `--check`. |
| `athenasip --explain FILE` | What the routing policy decides for a request, step by step, against the live data ([Scripting](scripting.md#trying-a-request)) |
| `athenasip --print-config` | The configuration the node actually reads, with defaults filled in, and which file it came from. |
| `GET /api/v1/registrations` | Who is registered, from where, until when |
| `GET /api/v1/calls` | Calls in progress on this node, with media packet counts |
| `GET /api/v1/nodes` | The nodes this node knows of, and their status |
| `GET /api/v1/media`, `/api/v1/media/reoffers` | The media engine; callees that refused the first media offer |
| `GET /api/v1/trunks` | Each trunk, and whether the node registering it has it registered |

The status endpoints need a session with the `view-cluster-status` role; looking up a
realm or its subscribers needs the realm roles ([Authentication](authentication.md)).

## Cannot register

| Response | Log | Cause and fix |
|---|---|---|
| 401, again and again | `REGISTER for <aor> with a Digest response that does not match - challenging` | Wrong password, or the client's authentication user name differs from its user name. Reset the password over the API. |
| 401, again and again | `REGISTER for unknown subscriber <aor> - challenging` | No such subscriber in that realm. Check the user part and that the subscriber exists under `/api/v1/realms/<realm>/subscribers`. |
| 401, again and again | `REGISTER with a nonce this realm did not mint - challenging` | The nonce the client answered was not minted under this realm's `nonce_secret`. In a cluster, check every node uses the same `redis://` datastore, so they share the realm. |
| 401 with `stale=true`, then 200 | `REGISTER with an expired nonce - challenging as stale` | Normal: the client took longer than the realm's `nonce_expiry` (default 300 s) to answer and signs a fresh nonce. If it never gets to 200, its clock or the node's is far out, or it keeps answering the old nonce. |
| 403 | `REGISTER for <uri>, a domain not served here, and sip.forward_register is never - 403` | The client registers to a domain that is not a realm on this node. Create a realm with that exact name, or set the client's domain to an existing realm. |
| 404 | `REGISTER for unserved domain <domain> - 404` | The domain after `@` in the client's address is not a realm here. Same fix as 403. |
| 423 | `REGISTER asked for <n>s, below the realm minimum - 423` | The client asked for a shorter registration than the realm's `registration_minimum`. Lengthen it in the client, or lower the realm's setting. |
| 403 Too Many Bindings | `REGISTER for <aor> would hold <n> bindings, above the <max> allowed - 403` | The address of record already holds the realm's `registration_max_bindings` (10 by default). Stale bindings go when their client removes them (Expires 0) or when they expire; or raise the realm's setting (in the console, Most phones registered at one address). |
| 423 | `REGISTER asked for push with <n>s, too brief to be woken in time - 423` | A push client must register for at least `push.refresh` + 60 seconds (240 by default). |
| 555 | `REGISTER asked for <service> push, which is not served or lacks what it needs - 555` | The client asked for a push service not in `push.urls`, or its Contact lacks `pn-param` where the service needs one. See [Push does not wake a phone](#push-does-not-wake-a-phone). |

No response at all usually means the client cannot reach the node: check the listener is
up (the log says `Listening on <address>:<port> (<transport>://)` at start), the firewall, and that the
client uses the transport and port the node listens on.

## Calls fail

| Response | Log | Cause and fix |
|---|---|---|
| 403 | `Request from <caller> authenticated as <user> - 403` | The caller proved it is one subscriber but calls as another. The client's `From` and its authentication user name must match. |
| 403 | `Refused an INVITE from <caller> at <address> to <uri> - 403` | Written at most once a minute, with the number of others since the last; `athenasip_invites_refused_total` in `/metrics` counts them all, and at `debug` each has a line of its own with the reason. Most often neither end is in a realm on this node, so it will not relay. Usually the caller's domain is not the realm name. |
| 404 | `No subscriber for <uri> - 404` | Nobody of that name in the callee's realm. |
| 480 | `No bindings for <uri> - 480` | The callee exists but is not registered. Check `GET /api/v1/registrations`. A client on TCP, TLS or WebSocket is registered only while its connection is open: `Removed the binding of <uri> with its connection` in the debug log says it closed. |
| 480 | `Nothing to send <uri> to - DNS has no SIP service there` | Calling a domain elsewhere that has no SIP service in DNS, or the node has no nameserver. |
| 480 | `<contact> did not register again within push.timeout - 480` | The callee's phone was pushed and did not wake in time. |
| 408 | `No response from target - trying the next` | The callee's device did not answer at all, and no other device did better. Often a phone whose NAT mapping has closed: set `behaviour.qualify_interval` (say 30) to keep it open. |
| 482 | `Request has been here before with nothing changed - 482` | A routing loop: the request came back to this node unchanged. |
| 483 | `Max-Forwards exhausted - 483` | The request passed through too many servers, usually a loop between two of them. Check what routes to what. |
| 488 | `<uri> refused the offer it was made - offering the other profile` | The callee refused the kind of media offered; the node tries the other kind once. A 488 that reaches the caller means the second offer was refused too, or there was no other kind to offer: the builtin relay offers plain RTP only. See [Media](media.md). |
| 500 | (from the callee's side) | The node never passes on a 503 for a call. A 503 from the next server is tried against the next DNS target, and if none is left it reaches the caller as 500. |
| 503 | Service Unavailable, with `Retry-After` | The node holds `sip.max_transactions` transactions, its cluster is not founded, or the cluster's data has not reached the node yet: the log says which. |

A callee with several devices: they are tried one at a time, newest registration first.
A device that keeps ringing holds the others back until the caller gives up or the node's
timer C (`sip.timers.c_invite_proxy_ms`, four minutes) runs out.

## One-way or no audio

The call connects but somebody hears nothing. Look at the call while it is up:
`GET /api/v1/calls` shows each end's `packets_in`. An end at zero is not reaching the
media engine. [Media](media.md#is-media-flowing) has the other tools.

| Cause | How to tell | Fix |
|---|---|---|
| `media.builtin.public_address` not set, or set to an address the phones cannot reach | The rewritten SDP (`sip.log_messages`) names `0.0.0.0`, `127.0.0.1` or a private address | Set it to the address phones reach the node on |
| The media ports are not open or forwarded | `packets_in` zero for the far end; SDP looks right | Open UDP `port_min` to `port_max` (builtin) or rtpengine's range, and forward it on the router |
| The engine declined the SDP | `Media engine declined the session description, passing it through - <reason>` | With builtin, a browser or SRTP call needs rtpengine. `no relay ports available` means the range is too small. |
| Media is not anchored | `behaviour.media_anchor` is `false` for the realm (`GET /api/v1/realms/<realm>`, `behaviour_effective`) | Set it to `true` for phones behind NAT |
| LAN phones given the public address | Phones on the node's own network get no audio, outside phones do | List the LAN in `sip.localnet` |
| rtpengine advertises the wrong address | The SDP names an address phones cannot reach | Fix rtpengine's `--interface`, or set `media.rtpengine.media_address` |
| A browser behind strict NAT | Browser calls fail through some networks only | Add a TURN server to `http.api.ice_servers` and set `turn_shared_secret` |

## Key presses do nothing

The call has audio but a voicemail menu or an IVR ignores the keys. Each leg of a call
sends key presses one way, RFC 4733 events, SIP INFO or tones, and the far end has to get
them the way it listens for them. `GET /api/v1/calls` shows what the node decided for each
leg as `participants[].dtmf`; [Behaviour](behaviour.md#dtmf) has the rules.

| Cause | How to tell | Fix |
|---|---|---|
| The two legs differ and the engine cannot convert | `Call <id> sends key presses as <a> on one leg and <b> on the other, and builtin cannot convert` in the log | Set both ends to one method, or use rtpengine, which converts |
| A phone sends INFO but the node thinks it sends tones | Its leg shows `inband`; the phone's log shows INFO sent and answered 200 | Set the subscriber's `behaviour.dtmf` to `info` (in the console, Key presses under the subscriber's Media): nothing in an offer says INFO |
| Events towards a leg set to `info` are not turned into INFO | `media.rtpengine.dtmf_events` is unset, or names an address rtpengine cannot reach | Set it to an address and port rtpengine can send to ([Media](media.md#dtmf)) |
| A carrier takes events but the phone sends tones | The phone's leg shows `inband`, the carrier's `rfc4733`, and rtpengine is in use | Nothing: rtpengine detects the tones and sends events. If the carrier still hears nothing, the phone's tones are too short or quiet; set the phone to RFC 4733. |

## A browser cannot connect

- **A page served over HTTPS can only open `wss://`.** Enable a secure WebSocket listener:
  `websocket.tls: true`, or `websocket.secure_port` beside the plain one.
- **The browser must trust the certificate**, and it must name the host name the page
  connects to. A browser does not ask about a WebSocket certificate; it just fails. The
  snakeoil certificate in `tls/` is trusted by nobody; use a real one
  ([Certificates](certificates.md#certificates-for-clients)). The node logs
  `TLS handshake failed: <reason>` for each refused attempt.
- **The certificate files must load.** `athenasip --check` shows a `websocket certificate`
  line. At start, `Cannot load WebSocket TLS certificates` (with `websocket.tls`) or
  `Cannot load the certificates for 'websocket.secure_port': set them in the websocket
  section or the tls section` stops the node.
- **The console's softphone** also needs the admin listener on HTTPS (`http.tls`), because
  a browser grants no microphone to a plain HTTP page.
- **It registers but there is no audio.** Browsers send WebRTC media, which the builtin
  relay cannot handle. Use rtpengine ([Media](media.md)).

## A listener cannot open or accept

| Log | Cause and fix |
|---|---|
| `Failed to bind acceptor: Address already in use`, then `Could not start the HTTP listener on <address>:<port>` | Something else holds the admin port, often another node that has not finished stopping. The node does not start. Stop the other, or change `http.port`. |
| `Accept error: Too many open files`, or the same reason after `Accept Error:` from a SIP listener, about ten times a second | The process is out of file descriptors. Connections wait until some are free. Raise `LimitNOFILE` in the service's unit. |

## Push does not wake a phone

| Log | Cause and fix |
|---|---|
| `REGISTER asked for <service> push, which is not served or lacks what it needs - 555` | The service is not in `push.urls`, or the client sent no `pn-param` where the service needs one, or (APNs) the app belongs to another team. |
| `Push service <url> did not start` at startup | The service's section is incomplete or its key file cannot be read. The node does not start. |
| `The push to <contact> failed - <reason>` | The push service refused. Check the service-account file (FCM), the key, key ID, team ID and `environment` (APNs: `sandbox` for a development build), or the VAPID key (Web Push). |
| `<contact> did not register again within push.timeout - 480` | The push was sent, but the app did not register again in time. Raise `push.timeout` (up to 30 seconds), and check the app registers on waking. |

An iOS app using VoIP push is never pushed to refresh its registration; it must do that
itself. [Configuration](configuration.md#push) has each service's settings.

## A BLF key or a buddy stays dark

| Log or answer | Cause and fix |
|---|---|
| The SUBSCRIBE is answered 403 | The watcher is in another realm, or a script's `watch` hook refused it ([Presence and BLF](presence.md#who-may-watch-whom)). |
| The SUBSCRIBE reaches the watched phone instead of being answered by the node | Presence is off, the key subscribes to a package the node does not serve (set the key's type to BLF), or the datastore cannot hold presence: `<datastore> cannot hold presence` at startup, and a failed `presence` line in `athenasip --check`. |
| `<watcher>'s subscription to <presentity> has expired` | The phone stopped refreshing it. Check that it is still registered. |

`GET /api/v1/presence/subscriptions` says whether the subscription is held and by which
node; `GET /api/v1/realms/{realm}/subscribers/{user}/presence` says what the watchers are
being told.

## Routing scripts

With `lua://`, a script that fails answers the caller 500 and logs where. `athenasip --check`
loads the scripts the way the node does, and `athenasip --explain` shows what they decide
for one request.

| Response or symptom | Log | Cause and fix |
|---|---|---|
| The node does not start | `The scripts did not load - <file>:<line>: <error>` | A syntax or runtime error in a script, or `init()` failing. Fix the line and start again. |
| 500 | `The policy could not route <method> to <uri> - <file>:<line>: <error>`, with a traceback; `The policy could not authorise ...` from `authorize` | A hook raised. A failing `on_failure` is taken as `"next"` instead. |
| 500 | `route() ran past its limit of <n> instructions` or `route() took longer than <n> ms` | A loop that does not end, or a store that is slow. Raise `policy.lua.instruction_limit` or `timeout_ms` only for a script that needs it. |
| A change to a script makes no difference | `The policy did not reload, and the rules in force stay - <error>` | The new scripts did not load; the old ones still run. Or the node was never told: `systemctl reload athenasip`. |
| Nodes of a cluster decide differently | Their `policy.fingerprint` in the node status differs, and the console's Overview marks them | They run different scripts. Copy the same ones to each and reload each. |

## Trunks

[Your first trunk](quick-start/first-trunk.md#when-it-does-not-work) has the common cases.

| Response or symptom | Log | Cause and fix |
|---|---|---|
| `registration.state` is `failed` | `Cannot register to trunk <name> - <reason>` | `no answer` or `no flow to <address>`: the carrier cannot be reached, a firewall or the `uri`. `the carrier refused the trunk's credentials`: the username or password. |
| `--check` says `FAIL  trunk <name>  <uri> - DNS gives nowhere to send it` | | The trunk's `uri`, or its `proxy`, names a host with no SIP service in DNS and no address. Check the spelling, or give the carrier's address as `proxy`. |
| `--check-trunks` says `no answer in 4 s` | | The carrier is not reachable from this host on that transport and port, or ignores OPTIONS from an address it does not know. A firewall on either side is the usual cause. |
| Nothing registers | No `Registering to trunk` line on any node | The trunk has no `register.enabled`, or the datastore cannot hold the lease (`Cannot read the trunks - <error>`, `Cannot take the lease on trunk <name> - <error>`). |
| A trunk stops being registered | `The lease on trunk <name> ran out before it could be renewed` | The node could not reach the datastore for as long as the lease lasts. It registers again once a node can take the lease. |
| TLS to the carrier fails | `Cannot load <file> for TLS to a trunk - <error>` | The trunk's `tls_ca` cannot be read by the service user. |
| TLS to the carrier fails | `TLS to <host> failed - ... application verification failure` | The carrier serves an RSA certificate, which is refused. Set `tls_allow_rsa: true` on the trunk to accept it from that carrier ([certificates](certificates.md#no-rsa)). |
| A listener does not start | `<file>: the certificate ... has an RSA key. RSA is refused` | RSA is refused in what the node serves. Issue an EC certificate (certbot does by default) and leave RSA cross-certificates out of the chain. |
| A call out is 404 | `No trunk carries <number> - 404` | No trunk's `prefixes` match the number, after `country` is applied. |
| A call out is 403 | `Trunk <name> refused this node's credentials - 403` | The carrier rejected the answer to its challenge: the credentials, or a carrier that also checks the From (`from_domain`, `caller_id`). |
| A call out is 403 | `Trunk <name> challenged with nothing this node can answer` | The carrier asks for a Digest algorithm the node does not support, or the trunk has no username. |
| A call in is 404 | `Trunk <name> brought in <number>, which goes nowhere - 404` | The number is in no `numbers` list and the trunk has no `default`. Add it as the carrier sends it. |
| A call in is challenged | (a 407 to the carrier) | It came from an address not in the trunk's `inbound_addresses`. |

## Cluster nodes do not see each other

Run `athenasip --check` on each node; it reports the bus, every peer, and what peers
found when they tried this node.

| `--check` says | Cause and fix |
|---|---|
| `FAIL  events ...` | The broker is unreachable. Check `events.url`. |
| `peers  no other node has said it is up on the event bus`, with another node running | The nodes are not on the same bus: a different broker, a different `events.mqtt.prefix`, or `events.url` left at `local://`. |
| `FAIL  peer <node>  <address>:5062 - Connection refused` | The peer's inter-node listener is not running or a firewall blocks `peers.listen.port`. |
| `FAIL  peer <node>  ... - certificate verify failed` or similar | The peer's certificate does not name the address in its `peers.listen.advertise`, or the two nodes' certificates come from different authorities. Issue it again with the right `--san` and `--replace`. |
| `FAIL  reached by peers  <nodes> tried this node's inter-node listener and could not reach it` | Peers cannot connect to this node's `peers.listen.advertise` address and port. The log says `No other node can reach this node's inter-node listener; it is marked unreachable and is not forwarded to`. |
| `FAIL  public address  sip.public_address is <a> but <stun server> sees <b>` | The configured address is not the one the outside world sees. |
| The same, with `<b>` a private address, behind a home or office router | A router that hairpins answers STUN to its own public name from inside. Check from outside the network before changing `sip.public_address`. |

Also check:

- Every node has its own `sip.node_id`. Two nodes with one name also share an MQTT
  client identifier (unless `events.mqtt.client_id` is set), and the broker keeps
  disconnecting one of them.
- All nodes use the same `redis://` datastore. A subscriber made on one node and missing
  on another means they do not.
- At startup, `'cluster' needs ca, cert and key: athenasip --ca-init and --ca-node make
  them (docs/certificates.md)` means a file is not named under `cluster`, and
  `Cannot load the cluster certificates` that one cannot be read.
- `the cluster's certificates are ML-DSA-65 only` means a certificate is from an older
  AthenaSIP, whose cluster keys were P-256, or was made by hand with another key. Make a
  new CA and certificates: [Moving a cluster from P-256](certificates.md#moving-a-cluster-from-p-256).

[Running a cluster](clustering.md) is the setup from the start.
