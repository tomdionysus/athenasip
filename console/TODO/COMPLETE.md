# AthenaSIP Admin - Completed Work

What exists and works, by release. The commit history has the detail.

## With the server's next minor release

- **The Phone keeps several registrations (2026-12-25).** On an https page, with no WebSocket typed, it keeps the realm's
  `outbound.flows` (RFC 5626), each to a different node, with the other nodes as spares. It is registered while any is up,
  calls on the first that is, and takes a call on any. `docs/softphone.md` says where only one is kept.
- **The Phone registers for the realm's lifetime (2026-12-25).** It names none in its REGISTER, so the node grants the
  realm's `registration.expires` (RFC 3261 10.2.1.1) and JsSIP renews by that. It asked for 600 s before. This holds with a
  typed WebSocket too.
- **The automated browser call rings (2026-12-25).** The callee waits 3 s before answering (`ATHENA_INTEROP_RING_SECONDS`)
  in the second call, and both ends are checked to be still ringing, so a call that fails only after ringing is caught.
- **A new realm's nonces last 5 minutes (2026-12-25).** The console filled in an hour, where the server's default is 300 s.
  Realms already made keep what they have: set Nonce lifetime in the realm's dialogue.
- **Key presses and the limit on phones (2026-12-25).** A realm and a subscriber say how phones send key presses (DTMF):
  automatic, RFC 4733 events, SIP INFO or tones, or as the server or the realm does. A subscriber with a method of its own
  is marked in the list. A realm also has the most phones that may register at one address, 0 for no limit. None of it is
  offered where the node does not report it; a new realm is judged by one the node already has.
- **The API client is generated (2026-12-25).** `npm run generate:api` writes `src/api/generated.ts` from the server's
  OpenAPI document: a type for each schema and a request for each operation. `types.ts` keeps the console's names over
  them and says which fields an older node leaves out. A test fails when the file is behind the document.
- **Presence (2026-12-25).** SIP has a Presence page for View cluster status: who watches whom, for presence or for
  calls, on which node and for how long. Each subscriber's row has a Presence button: open or closed and why, its calls,
  and what its clients published. A node that does not serve presence is said to be so, not shown as a failure.
- **Screens follow the node (2026-12-25).** Overview, Registrations, Trunks and Calls read again when an event on
  `GET /events` concerns them, over one stream the console shares. With no stream they poll. Calls still polls every
  2 s while a relayed call is live. `docs/architecture.md`, Following the node, has the rules and the reasons.
- **Hang up on Calls (2026-12-25).** An answered call has a Hang up button for a user with Manage cluster. It asks first,
  then marks the call Ending until both ends have answered and it leaves the list. A call that had already ended is no
  error. A ringing call has no button: only its caller can cancel it.
- **Trunks and ended calls on Calls (2026-12-25).** A live call names the trunk it came in or went out by. Below, the
  calls that have ended: who, when, how long, which nodes and which trunk; read again when a live call ends.
- **Trunks (2026-12-25).** SIP has a Trunks page for Manage trunks: each trunk with its registration, the node that
  holds it and why one failed; add, change and remove. A change sends only the fields that were changed. The password is
  never shown, a blank one keeps the one held, and removing it is a box of its own. Attributes are edited as JSON.
- **Attributes on realms and subscribers (2026-12-25).** Edited as JSON in the realm's dialogue and in one of the
  subscriber's own, and sent only when changed. Not offered where the node does not report them.
- **A node on a different policy is marked (2026-12-25).** Overview shows each node's routing policy, and marks a node
  whose scripts are not those most of the serving nodes run; with no majority it marks them all. Nodes that are stopped,
  down, stale or have reported no policy are left out.

## 0.4.2 (2026-10-13)

- **No call without a microphone.** On a page that is not a secure context the phone fails a
  call at once and declines an incoming one with 488, saying why, where JsSIP used to hang.
  The phone run refuses a page that is neither https nor loopback.
- **TURN from the nodes.** A test pins the nodes' TURN entries, with their transport, as
  passed to the browser unchanged.
- **Docs for node 0.12.0.** Presence and BLF added to what the console does not manage yet.

## 0.4.1 (2026-10-08)

- **The sixth role.** The console knows `manage-trunks` (node 0.10.0), so editing a user who
  holds it no longer drops it on save. Manage cluster now says what it permits.
- **Docs for node 0.10.0.** Which node the console needs (0.9.0 or later), and what the node
  does that the console does not manage yet: routing scripts and their reload, trunks,
  attributes, ending calls and the event stream.

## 0.4.0 (2026-10-08)

- **The Phone.** A top-level browser phone for any signed-in user, held by the shell so a call
  outlives a change of screen: dial pad and tones, audio and video, answer, decline, mute,
  hold, ringing and notifications, device choice, a silence warning, recent calls from
  `/call-records` and a realm directory. Remembers everything but the password, and reads
  nothing its user's roles do not allow.
- **The phone run.** `e2e/phone-call.spec.ts` calls a real phone with video and asserts the
  media. The harness page takes `video=1`, and the readout gains `video()`.
- **Signed with the line.** The Phone and the softphone read `/subscriber/{realm}/config` with
  HTTP Digest using the line's own SIP credentials (SHA-256, MD5 over plain http), so the
  console user needs no role for it. Follows the node's removal of `/client/config`.
- **The suite.** `npm run test:athenasip` for the server's `test/suite/run.sh`, and
  `e2e/node.spec.ts`: sign-in and roles, provisioning through the Digest config, and the
  console's Phone registering and calling against a live node with `/events` watched.
- **Password recovery** named on the sign-in page: `athenasip --reset-password`.
- **Docs and comments** rewritten short and current.

## 0.3.0 (2026-10-03)

- **Sign-in and users.** Username and password, five roles, role-aware navigation, a Users
  screen, your own page at `/me`, session expiry warning. No configured tokens.
- **Realms and subscribers** with inheritable behaviour: media anchoring and profile, OPTIONS
  probing, contact rewriting; a subscriber's own media profile.
- **Live view.** Calls with per-leg rates and one-way audio flagged; the media engine and its
  re-offers; probed clients; the cluster on Overview.
- **Node 0.8.0.** `/subscribers`, cascading realm delete, rate limits handled everywhere.
- **The softphone.** ICE and WebSocket from `/client/config`, wss from https, video, a working
  far-end meter, a plain message when the page is not a secure context.
- **The relay phase** of the browser-to-browser run, through coturn.

## 0.2.0 (2026-09-23)

- **Rebuilt** on Vite, TypeScript and Vitest with macha-client's visual language, against the
  server's admin API through `AdminApi`, with an in-memory fake for development and tests.
- **The softphone** as a driveable controller and harness page (`softphone.html`), and the
  first browser-to-browser call through AthenaSIP and rtpengine.

## Before 0.2.0

A Create React App prototype against hardcoded fixtures, replaced by the rebuild.
