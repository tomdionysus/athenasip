# AthenaSIP - Conferencing

What the node must gain for three or more people to be on one call, and the order it is
built in. Written 2026-10-26 against `develop` at `2d82de9`. The decisions it builds on are
The maintainer's, in `TODO/ACTIVE.md` under Decisions:

- (2026-09-17) Conferencing is RFC 4579 focus routing. FreeSWITCH `conference` is the first
  focus; an SFU (Janus, mediasoup, LiveKit, or rtpengine publish/subscribe) comes later
  behind the same URI scheme.
- (2026-09-17) `MediaEngine` carries a `conference` capability, and `Call` is multi-party
  from the start: participants, and an optional conference focus.
- (2026-10-03) Web video calling and conferencing are first class; nothing built may assume
  a call is audio only.
- (2026-10-11) All state lives in the datastore.
- (2026-12-31) The node is the focus. That supersedes the first decision above: a FreeSWITCH
  behind a trunk becomes an option. "The node is the focus" below is the design for it.
  "The shape" and "Where it plugs in" still describe the trunk focus.

The questions this design cannot settle on its own are at the end, under Decisions to
make. The steps before them need no answer.

## What a user sees

Three colleagues dial `conf-sales` from their desk phones, or tap it in a softphone, and
hear each other. A fourth joins by dialling the same name; the softphone's roster shows
who is in the room as people come and go. A receptionist's BLF key for `conf-sales` lights
while anyone is in it. A browser joins the same room with video, and sees the others who
have it.

Nothing about a phone has to be configured: a conference is a name in the realm, dialled
like a colleague.

## The shape

RFC 4579 separates the two things a conference needs: a *focus*, the SIP endpoint every
participant has a dialog with, which mixes or forwards the media; and the *conference
URI*, which names the room and is what a participant dials. The focus answers INVITEs to
the conference URI, puts `isfocus` in its Contact so clients know what they joined, and is
the notifier for the `conference` event package (RFC 4575), whose NOTIFYs carry the roster.

For a trunk focus this node is a proxy. It never mixes media and is not the focus. Its job is:

1. **To know what a conference URI is**, so a request to one is routed to the focus and
   not to a subscriber, and so a name that is a room is refused to a REGISTER.
2. **To route to the focus**: an INVITE, a SUBSCRIBE for `conference`, a REFER, each
   proxied to the focus as a call to a trunk is, with the node's challenges, Record-Route,
   flow tokens and media anchoring exactly as for any call. Towards the focus the leg is
   the conference URI's; towards the participant it is the participant's as ever.
3. **To hold the conference on the call records**: each participant's call is one record,
   as it is today, with `Call::focus` set to the conference URI, so the API can list a
   conference as the calls whose focus is the same URI. The BLF key for the room follows
   from that, through the `dialog` package, with the room as presentity.
4. **To give the roster to the API**, from the focus's own RFC 4575 NOTIFYs, by being a
   watcher of the conference itself (step 6).

The focus is a **trunk**: a SIP peer the node sends calls to, with credentials, a URI, an
outbound proxy, TLS and `inbound_addresses`, kept over `/api/v1/trunks` and read by the
routing policy. Nothing of the trunk mechanism changes; a focus is a trunk whose
`attributes` say so:

```json
{
  "name": "rooms",
  "uri": "sip:freeswitch.example:5080;transport=tcp",
  "inbound_addresses": ["10.0.0.5/32"],
  "attributes": {
    "focus": {
      "prefix": "conf-",
      "realms": ["example.com"]
    }
  }
}
```

`athenasip.trunks` reads it, as it reads `prefixes` and `numbers`: a Request-URI whose
user starts with `conf-` in one of the realms named (every realm when none is) goes to the
trunk with the user part kept, `conf-sales@freeswitch.example`, which a FreeSWITCH dialplan
hands to `conference conf-sales@default`. This is the same shape as the SFU to come: a
different trunk, the same attribute, the same script.

Nothing the node does is specific to FreeSWITCH. What FreeSWITCH needs is a dialplan
extension matching `^conf-(.*)$` that runs `conference $1@default` and a SIP profile that
accepts the node as a trusted peer (its `inbound_addresses` the other way round). The
[conference quick start](../quick-start/conference.md) writes that dialplan out. The
conference profile is the dialplan's to name (`$1@default`); the node reads no `profile`.

## Where it plugs in

**Routing** (`src/policy/`, `scripts/athenasip/trunks.lua`). `trunks.route` already sends a
number out by the trunk that carries it. It gains: a Request-URI that is a conference URI
of a focus trunk in the caller's realm goes to that trunk by `a.route.trunk(trunk, {user =
request.uri.user, focus = request.uri})`, for any method. `builtin://` does not: what a
room is belongs to policy (decision 2), so a node that wants rooms runs `lua://`, and the
builtin policy goes on reading trunks only to answer their challenges. The node reads the
`focus` attribute itself only for the API's views (the rooms a client may dial, and the
focuses as a view on the trunks).

**The target** (`policy::Target`, `src/policy/policy.h`; `Proxy::Target`, `src/proxy.h`).
A target gains `focus`, the conference URI the request is for. The proxy sets
`Call::focus` from it when the call is registered (`Core::call_register`), which the
record already carries (`src/datastores/redis_datastore.cpp`, `obj["focus"]`). Nothing
else in the proxy changes: a call to a focus is a call to a trunk.

**The registrar.** A REGISTER for an address of record that is a conference URI of the
realm is refused 403: a room is not a subscriber. The registrar asks the policy's
`register` hook already; `standard.lua` refuses the name, and `builtin://` knows no rooms.

**The room's name.** The call records the room as `sip:` + the user part as dialled + `@`
+ the host lowercased, with no port, parameters or headers (`SIPUri::canonical_address`),
and the API canonicalises the `{uri}` it is asked for the same way, so a client that dialled
`sip:conf-sales@EXAMPLE.com;transport=ws` finds its room as `sip:conf-sales@example.com`.

**The notifier** (`src/notifier.*`). A SUBSCRIBE for `conference` is forwarded to the
focus by the routing above, as any package the node is not the notifier for is forwarded
today. For the `dialog` package with the room as presentity, the notifier counts the calls
whose `focus` is the room: `Notifier::dialogs_of` takes a presentity and the open calls;
it gains the rule that a call's focus is a presentity of its own, confirmed while anyone
is in the room.

**The roster** (step 6). The node subscribes to the conference at the focus, as a watcher,
once a first participant's call to it is confirmed, through the local UA (`src/local_ua.*`
builds a request of the node's own in a dialog; this is a new dialog, so it is the trunk
registrar's model instead, `TrunkRegistrar::_send`, a UAC of the node's own with its
Call-ID and CSeq). The NOTIFYs' `conference-info` (RFC 4575 section 5) are parsed for the
`users` and kept on a record beside the calls, read by `GET /api/v1/conferences/{uri}`.
The subscription ends when the last participant's call closes.

**The media engine.** Unchanged for a focus elsewhere: each participant's leg is anchored
towards the focus as towards a carrier, and a browser's WebRTC is converted to what the
focus takes by the engine, as `media_profile` on the trunk says (`rtp` by default). The
`conference` capability stays false on both engines until an engine mixes itself (step
8), which is what makes this node a focus and is out of this design's scope.

## State, and where it lives

| Fact | Record | Written by |
|---|---|---|
| A focus and its rooms | The trunk, `attributes.focus` | The operator, over the API |
| Who is in a room, as the node sees it | Each participant's call record, `focus` | The node the participant reached |
| Who is in a room, as the focus says | `conference:<uri>` beside the calls, the last `conference-info` | The node watching the focus, under a lease named by the room |
| The node's subscription to the focus | Its dialog, as a trunk registration is held: the node's own, not a record | The watching node |

One node watches each room at a time, under a lease as one node registers a trunk; when
it stops, the next participant's node takes the lease and subscribes afresh. The focus's
NOTIFYs are the signal and the record; the bus carries `conferences/<uri>/changed` so a
console on another node reloads.

## The API

- `GET /api/v1/conferences`: every room with anyone in it: the URI, the focus trunk, the
  participants as the calls say (identity, since when) and as the focus says (the RFC 4575
  `users`, when watched), `view-cluster-status`.
- `GET /api/v1/conferences/{uri}`: one room.
- `DELETE /api/v1/conferences/{uri}/calls/{call}`: a participant removed, by the node's own
  BYE to both ends of that call (`LocalUA::hang_up`), `manage-cluster`. Muting and the
  like are the focus's and not proxied.
- `GET /api/v1/subscriber/{realm}/config` gains `conferences`: the prefix a client dials
  and the rooms it may list, for a softphone's "join a room" screen.

The OpenAPI document carries them; the console's screen is the admin session's.

## Configuration

Nothing in `config.yaml`: a focus is a trunk, over the API, so every node sees it. The
realm's `attributes` may name a default room for a group of subscribers (a script's
business, not the node's).

## The node is the focus (the maintainer, 2026-12-31)

AthenaSIP is the conference server: an RFC 4579 focus and conference factory of its own,
serving RFC 4575 `conference-info`, with the media in a `MediaEngine`. A trunk with
`attributes.focus` still sends a prefix to an outside server for whoever wants one (decision 5).
The shape is what someone who had built FreeSWITCH's `mod_conference` would build with Dannan
and Dagda underneath: keep what that design got right, and fix what one box could not.

**What `mod_conference` got right, and is kept.**
- A room is a named object that exists when the first participant arrives and goes with the
  last. Its behaviour comes from a profile: join and leave tones, "you are the only one here",
  music when alone, a PIN, a moderator who must be present, a lock, and DTMF caller controls
  (mute, volume, leave) over RFC 4733.
- Audio for SIP phones is mixed: each participant hears everyone but themselves (N-1).
  Encoding is done once for each codec group, not once for each participant, so a room of
  silent listeners costs one encode, not fifty. Who is talking is found by energy, smoothed
  over a few frames.
- Every state change is an event, and RFC 4575 is the standard form of that event.

**What one box could not do, and Dannan and Dagda let us fix.**
- *The room outlives its node.* The room record and its roster live in the datastore, never
  in the process. The node that hosts a room's media holds a lease on it, `conference/<room>`,
  with an *epoch* (Dagda's lease order: a higher epoch wins, and every takeover raises it).
  Whatever is done under the lease carries the epoch: roster writes, the `conference-info`
  version, recordings. A stale holder's writes are refused. If the holder is lost, the next
  node takes the lease at epoch + 1, rebuilds the room from the roster, and re-INVITEs each
  participant to its own media (RFC 3261 14; an ICE restart for WebRTC legs, RFC 8445 9).
  The dialog state is already in the datastore, which makes that possible. The cost is a gap
  of a second or two in the media. FreeSWITCH loses the room.
- *Any node answers for any room.* An INVITE to a room may arrive at any node. A node that does
  not hold the room's lease forwards the INVITE over the cluster's mutual TLS to the node that
  does, as it does today for a subscriber registered elsewhere. So the dialog and the media are
  on the same node, and a failover moves both together. The event bus is not used to set up a
  call.
- *The room is placed, not pinned.* The first participant's node takes the lease when it has
  room, judged from its advertised load (the room count, participants, cores; a Dannan advert
  in the stack, a datastore counter elsewhere). Otherwise the room goes to the next node by
  rendezvous over the roster (Dannan placement, spread across failure domains). An operator can
  pin a realm's rooms to chosen nodes.
- *Rooms cross sites (later).* Participants at two sites each join their own site's node. That
  node joins the owner's room as one participant: an RFC 4579 cascade, a SIP leg between two
  foci with DTLS-SRTP. It carries only the active speakers' streams and one mix (RFC 7667 3.7,
  a switching mixer in a cascade). Dannan's reachability gives the path where the sites have
  NAT between them. Standard SIP and RTP between the nodes; no protocol of our own.

**The media: `MediaEngine`'s `conference` capability** (decision 6). The existing
`join`/`leave`/`roster`, which no driver implemented, became a room interface (step 5c):
`room_open(room, epoch)`, then `member_add(room, leg, sdp)`, which answers with SDP, `member_update`
for a leg's new offer, `member_remove` and `room_close`; `member_set(room, leg, {mute, deaf,
volume})` comes with step 6. Events come back for talking, media starting and
ending, and keyframe needs. The engine never touches the datastore or SIP. The focus does
those. `builtin://` implements it by hand in-tree, and `rtpengine` or any other engine can
implement the same interface.
- *Browsers (WebRTC):* forwarded, never decoded. Server ICE-lite (RFC 8445 2.5), DTLS-SRTP
  (RFC 5764, OpenSSL for DTLS and libsrtp2 for SRTP), and a BUNDLE of tracks, one per remote participant (RFC 9143). Simulcast layers
  are chosen per receiver (RFC 8853, `rid` RFC 8851) from its bandwidth estimate (transport-cc,
  REMB). Keyframe requests go through to the sender (PLI and FIR, RFC 4585 and RFC 5104).
  Talking is read from the audio-level header (RFC 6464) without decoding. A screen is just
  another video track.
- *SIP phones:* audio is mixed. G.711 and G.722 are written here. A browser's Opus is decoded (libopus, decision 8)
  for the mix, and the mix is encoded back to Opus for browsers that ask for it. A phone with
  video gets the active speaker's stream when its codec matches, and nothing is transcoded.
- *Rooms in the data:* the room record (`realm`, name, profile, lock, PIN hash, the lease
  epoch), and one record for each member (leg, display name, roles, mute and deaf, talking, the
  media it sends). Both are written conditionally, with the change notice driving RFC 4575.
  A `conference-info` version is a datastore counter under the room's epoch, so full and
  partial notifications (RFC 4575 4.6) stay in order across a failover. Any node can serve a
  SUBSCRIBE for any room.

**Standard control, no proprietary parts.** A room address is a SIP URI. Ad hoc rooms come from
a factory URI: INVITE the factory, be moved to a new room, then REFER the others in (RFC 4579
5.4 and 5.5). Removing someone is a REFER with `method=BYE`. The roster and mute state are RFC
4575. The admin API and Lua policy hooks (`on_conference_join` for a PIN or a lock) do what no
SIP standard covers. CCMP (RFC 6503) and BFCP (RFC 8855) are left for later.

## The order it is built in

Each step ends with its tests passing and is a commit of its own, the tests written from
the RFCs first and watched failing. Steps 1 to 4 need no focus to prove; 5 onward need a
FreeSWITCH, which `docker-compose.yml` gains, and sipp as a participant.

1. **A focus is a trunk**: `attributes.focus` documented in `docs/scripting.md` under
   Trunks without writing Lua, `trunks.is_conference(uri)` and `trunks.focus_for(uri)`, the
   route for any method with `focus` on the target, and the registrar refusing the name,
   in `athenasip.standard` alone (decision 2). `tests/policy`, `tests/registrar_test.cpp`.
2. **`Call::focus` from the target**, shown by `/api/v1/calls` and grouped by
   `/api/v1/conferences`, and the `dialog` package confirmed for the room while a call has
   it as focus (a BLF key for a room). `tests/proxy_test.cpp`, `tests/api`,
   `tests/notifier_dialog_test.cpp`.
3. **A participant removed** over the API, by the local UA.
4. **The subscriber's configuration**: `conferences` in `/api/v1/subscriber/{realm}/config`.
5. **The focus answers, audio only**: a room record and a member record in each datastore,
   `isfocus` on the answer, the focus routed by `std.room_for` as a local focus beside the
   trunk kind, and `builtin://`'s room mixing G.711 (N-1, encoding once per codec group). sipp
   as three participants with RTP: one leaves, and the room closes with the last.
   `test/e2e/run.sh --conference`, written from RFC 4579 first. Built in this order, each a
   commit with its tests red first:
   - *a. The records.* `types::Room` (realm, name, profile, lock, the lease epoch, a version) and
     `types::Member` (the room, the leg's `types::Dialog` with the focus as callee, display name,
     mute and deaf, the node holding it, when it joined). `Datastore` gains `room_get`,
     `room_put` (conditional on the version it read), `room_delete`, `member_put`,
     `member_delete` and `member_list`, and `lease_epoch`, which is `lease` with the epoch
     raised on every change of holder. In memory and Redis, each with the same tests.
   - *b. The policy.* A realm serves rooms of its own when `attributes.conference.prefix` is
     set: off unless an operator sets it. `std.room_for(uri, realm)` answers the realm's own
     room, tried before `std.focus_for`'s trunk, `a.route.focus(uri)` makes a target of kind `Focus`, the registrar refuses a
     room's name as before, and `/api/v1/focuses` lists a realm's own focus beside the trunks,
     with `kind` `local` or `trunk`. `tests/policy`, `tests/api`.
   - *c. The focus.* A fifth transaction user. An INVITE routed to `Focus` takes the room's
     lease, opens the room in the engine and adds the member, and answers 200. The answer has
     the engine's SDP and a Contact with `isfocus` (RFC 4579 4.1, RFC 3840) carrying a
     parameter that names the room, so in-dialog requests come back to it from any node, as
     the notifier's do. The 2xx is sent again until its ACK comes (RFC 3261 13.3.1.4), with a
     BYE after 64*T1 without one. Re-INVITE and UPDATE are answered from the engine. A BYE
     removes the member and closes the room with the last. OPTIONS in the dialog is answered.
     In one node only; forwarding to the holder is step 7. `tests/focus_test.cpp`, with
     injected time.
   - *d. The mix.* `builtin://`'s room: one RTP socket per member, a 20 ms tick from the timer
     source, PCMU and PCMA decoded to linear, a short jitter buffer per member, each talker
     sent the sum of the others, and every listener who is not talking sent one shared
     encode per codec. Energy over a few frames says who is talking. `tests/media`.
   - *e. The harness.* sipp as three participants playing RTP from a pcap, the room read
     through the API while they are in it, one leaving, the last closing it.
6. **The roster, from our own records**: SUBSCRIBE to `conference`, full and partial
   `conference-info` in versioned order (RFC 4575), served by any node. The API's rooms and
   participants, mute and removal through it, and the profile's tones and PIN.
7. **The lease with an epoch, and failover**: `Datastore::lease` gains the epoch (memory,
   redis, then dagda); forwarding to the holder; the holder stopped in `cluster.sh`, the room
   taken over and every leg re-INVITEd.
8. **Browsers**: ICE-lite, DTLS-SRTP, BUNDLE, simulcast forwarding, PLI and FIR, RFC 6464;
   Opus into and out of the mix for phones. The console's phone in a room with two desk phones.
9. **The factory and REFER** (RFC 4579 5.4 and 5.5), and DTMF caller controls.
10. **Rooms across sites**: the cascade, and placement from load. Recording after that.

The trunk focus keeps steps 1 to 4 as they are. Its roster, read from an outside focus's
NOTIFYs, is no longer needed for the node's own rooms. It comes after step 10, if anyone asks.

## Decisions made (the maintainer, 2026-10-26)

1. **A focus is a trunk.** `/api/v1/focuses` is a view on the trunks that carry a `focus`
   attribute: the same records, listed and read by that name, with the attribute's fields
   beside the trunk's. No record of its own.
2. **`builtin://` does not route conferences.** The point of `lua://` is that this behaviour
   is configurable: conferencing is `athenasip.standard`'s, so a node that wants rooms runs
   `lua://` (the standard scripts need no script written). The node reads a trunk's `focus`
   attribute for its API views only, never to route or to refuse a REGISTER; the equivalence
   test covers the conference tests under `lua://` alone. Step 1 was first built with a
   builtin exception and is taken back to this.
3. **Mute state from the start.** The node watches each room at its focus for RFC 4575
   `conference-info` (step 6) as part of the feature, not an option: the roster the API
   gives is the focus's, with the call records as what the node routed.
4. **The prefix is the operator's.** The quick start shows `conf-` and says a numeric prefix
   such as `8` suits phones that cannot dial letters.

Further decisions (the maintainer, 2026-12-31):

5. **The node is the focus.** A trunk focus stays as an option, and the FreeSWITCH quick start
   becomes the optional page.
6. **Conference media is a `MediaEngine` capability**: hand-written in `builtin://`, and open to
   any engine.
7. **Browsers and SIP phones from the first version**: an SFU for WebRTC and a mix for phones.
8. **libopus and libsrtp2** are dependencies, for the conference media only, from step 8.

## Proposed: meetings by email address, with Anghammarad (2026-12-31)

The maintainer's order: video meetings in the manner of a webmail's own, keyed on a person's
email address, integrated with Anghammarad (the stack's mail server), not on by default, and
built from published standards alone, with nothing proprietary. Agreed in shape with
Anghammarad's session; nothing is built.

1. **The mail address is the call address.** `alice@example.com` is `sip:alice@example.com`
   (RFC 3261). A mail domain that turns meetings on is a realm here, and each mailbox a
   subscriber. Anghammarad is the source of truth: it pushes each change through the API
   and runs a reconciliation that mends any difference; those subscribers are marked as
   the domain's, so the console does not edit them.
2. **One sign-in.** The webmail's meeting view speaks SIP over WebSocket (RFC 7118) with
   WebRTC media, and authenticates with a bearer token (RFC 8898), not a second password.
   One token form for whoever signed the person in, Anghammarad or Lugh: a JWT access
   token (RFC 9068) signed EdDSA, `sub` the address, `aud` the realm, short-lived, its
   keys in a JWKS (RFC 7517) found by the issuer's metadata (RFC 8414). A realm names the
   issuers it trusts. Never RSA. Lugh's agreement is still to be asked.
3. **A meeting is a room.** `sip:meet-abc-defg-hij@example.com`, a focus prefix on the
   realm, with an `https` join link that opens the webmail's meeting view. Anghammarad
   reserves the prefix in its mail namespace, read from `GET /api/v1/focuses`, so no
   mailbox takes it and mail to a room is refused. A meeting is made by choosing a code,
   random and long enough not to be guessed, since the address is how one joins: no call
   here makes a room, which exists when the focus accepts its name (RFC 4579). Rooms made
   ahead, with an owner, a lobby or a lock, would be step 8's design.
4. **The focus is a selective forwarder.** An open-source SFU behind the focus trunk,
   standard WebRTC multistream (RFC 7667, BUNDLE RFC 8843, simulcast RFC 8853, audio
   levels RFC 6464), with one mixed stream for SIP phones that dial in. The node stays a
   proxy, as above; this is step 8's engine, chosen when it is designed.
5. **Invitations and calendars.** An event carries the meeting as iCalendar `CONFERENCE`
   (RFC 7986), the `sip:` URI and the `https` link; over JMAP, JSCalendar
   `virtualLocations` (RFC 8984). Anghammarad's calendars are its own design.
6. **Anyone may join.** SRV and NAPTR for the domain (RFC 3263) let any SIP client reach an
   address or a room; a browser alone uses the link.
7. **Presence.** The webmail shows a contact's state from the node's presence (RFC 3856,
   PIDF RFC 3863), over the same WebSocket.
8. **Off by default.** One setting per mail domain on Anghammarad's side, naming the node's
   API and the realm; unset, the webmail shows nothing of calls or meetings.

What it needs here: bearer-token authentication for SIP (RFC 8898) against a realm's
trusted issuers; the console's SIP and WebRTC client (`console/src/softphone`, over JsSIP)
factored into a package Anghammarad's build consumes; subscribers owned by a domain; and
the SFU focus of step 8. Decided (the maintainer, 2026-12-31): it comes after Milestone 7's
steps 5 to 8, which it needs (the roster and the SFU focus).

## What this does not do

- No canvas compositing (FreeSWITCH's `mux` video): it costs a decode and an encode for every
  participant for every frame. Browsers lay out the tiles. A phone that can show only one video
  stream gets the active speaker.
- No video transcoding in the first version.
- No floor control (BFCP) and no sidebars yet.
