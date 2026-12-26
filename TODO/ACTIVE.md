# AthenaSIP - Active Work

Work happens on `develop`; `main` carries the last release, `0.14.1` (2026-12-01), tagged and
on node-b from its arm64 package (node-c has `0.13.2`, stopped). `0.13.0` is the last released on
GitHub and in the apt repository for amd64 and arm64; `0.13.1` to `0.14.1` wait there for the
maintainer. Every release from `0.5.0` on is tagged. Line numbers refer to the current tree;
update them as files move.

**Stood down (2026-12-26, about 19:40Z), on the maintainer's order**, relayed by the coordinating session, for every project
but four. Start nothing until that session says work starts again. Nothing of ours runs, waits or holds cores.
On resuming, in this order:

- Queue the driver run again: `sh build/flows/cluster-driver.sh > build/flows/cluster-driver.out 2>&1` in the background. Its
  frozen trees are ready; the green one's `src` and `tests` equal `84e2ada`, and only documents changed after it.
- Then item 1 below as written: judge the counts, send them and the release diff to the coordinating session, and run
  step 1's red and the Redis red still owed.
- Two remotes since 2026-12-26: `origin` (GitHub) and `forge` (`git.tomcully.com`). Every branch but the five old
  `dependabot/*` ones, and every tag, was pushed to both and compared at 20:42Z: 51 refs each. `build/flows/push-both.sh`
  does it again. The unreleased mend went to both too ("Publish all now", the maintainer, relayed). The forge is still
  being mended (Dannan, Dagda and Ilmarinen only): ask the coordinating session before pushing to it again.
- Left as they were, uncommitted and never compiled: `build/mask` (`feature/print-config-mask`) and `build/sdk`
  (`feature/sdk-headers`). Both wait behind item 1.

**Resume here (2026-12-26).** All development was stopped on the maintainer's order early on 2026-12-26 and the stop was
lifted at 14:41Z, for every project, both through the coordinating session. The order now:

1. Conform to the cluster design, draft 4g (no objection up to its entry 134, read on sha256 `dac72932`), before other work. `TODO/2026-12-26-cluster-store.md` has the mapping, the ports' shape and
   the order. It is on `feature/cluster-store` (worktree `build/cluster`, off `feature/binding-close`, which it
   contains). Written, and none of it compiled or run yet:
   - Contract version 26, the registrar, both drivers, PUBLISH, their tests and the docs (`d265cbc`).
   - The `ClusterStore` port, its fake and the `dagda://` driver over it; the records' JSON form in
     `src/datastores/records.{h,cpp}`; the datastore contract tests.
   - Phones answered 503 and store commands refused while the cluster is not founded, or its data has not reached the
     node (`plugins::is_waiting`, `9501fb5`).
   - The `ClusterBus` port, its fake and the `dannan://` event system over it.
   - `cli::found` over the port `cli::Founder`; the `--found` flag comes with the adapter, and no release before it.

   To run on corvus-neptune, its wait cancelled at the stand-down: `build/flows/cluster-driver.sh` (output `build/flows/cluster-driver.out`): the 503 test
   and the taken-name tests red over `build/flows/red-driver/`, then the new code's named tests and the whole suite once over
   `build/flows/green-driver/` (its code equal to the branch's). It holds step 1's changes and `feature/binding-close`, so its suite
   is the green of all three. Step 1's own run (`build/flows/cluster-step1.sh`) was stopped at 17:53Z, about 16% built, when
   the scheduler asked for its cores: only its red (`build/flows/red-cluster/`, the tests its script names) is still to
   run, after this one, since a session has one wait at a time.

   Written after that and added to the same run, red and green: a creation answers 409 only when the name is taken. Every
   driver says so with `plugins::Reason::exists` (contract version 26); the API answers 503 when the store cannot say now
   or does not know, 500 for the rest, and `--add-user` goes by the reason. Failed reads were right already.

   Waiting: the adapters on the releases of Dagda and Dannan with contract version 2 (the headers can be read already),
   founding on Dannan's found act. The several-keys rule (4.7) is on hold until its model passes; we do not need it.
2. `feature/binding-close` (with node-b's mend): its own run on corvus-mars gave way to Lugh at 15:01Z, 9% built, and is
   not repeated; item 1's green suite is its gate. When that passes: judge any test that closes a stream channel against
   the binding decision, run the Redis tests' red still owed (`build/flows/spin-again.sh`), put the counts in
   `TODO/COMPLETED.md` and send them to the coordinating session. The mend then stays on its branch, gated, and goes out
   with item 1's work, which contains it; no merge or release of its own is asked for.
3. Everything else below waits behind these.

The releases of Dannan and Dagda on the 4f design replace the planned Dannan 0.16.0 and Dagda 0.9.0 (the maintainer,
2026-12-26 16:00Z, relayed), so AthenaSIP moves its pins once, to contract version 2. Where this file says Dannan
0.16.0 or 0.17.0, read that release, and check there what it carries. node-b's mend waits for it too: "Wait
for the 4f line" (the maintainer, 2026-12-26, relayed). There is no patch release on the present pins, and AthenaSIP on
node-b stays down until the contract 2 release, which carries the mend.

Ruled by the maintainer on 2026-12-26, relayed: "Removal stops it". A node's settings never let in a token, credential or
administrator the cluster's data shows as removed. We let nobody in from the settings (`http.api.tokens` is refused), and
`--add-user` on a removed name makes a new administrator with a new identity, so nothing changes in the code.

Ruled by the maintainer on 2026-12-26, relayed: removing an administrator is final, even against a later edit made on a
cut-off side; every other edit of one is merged, the later winning.

Entries up to 134 are answered: no objection, no condition. The hold does not cover our merged commits of several keys
(Dannan, 2026-12-26, relayed); it stands for the engine's own decided changes over several keys or sets, and we make none.
We read no seed, so 128 asks nothing of us, and we rename nothing that is claimed by name. A register's value kept aside is
logged and never applied. Dagda refuses a put on a key this node
knows to be removed for good; one whose removal has not arrived is saved here and lost at the merge, for the adapter to log.

Questions for the maintainer go to the coordinating session. `athenasip.com` is left alone, on the maintainer's direct word.
The dated state below was written on 2026-12-25. Start a fresh session, and before its context passes about 200k
tokens write the handoff here and ask the maintainer for a `/clear`.

- State: hosted CI passed in full on `20eebc0`, which is `develop` (run 51774022800, 2026-12-25). Push again only when the last
  push's run has ended, since a push cancels the run in progress.
- The console's API client is generated from the OpenAPI document, and the API's tests hold the server to that document
  (2026-12-25, in `TODO/COMPLETED.md`).
- The console offers `dtmf` and `registration_max_bindings` (2026-12-25, in `TODO/COMPLETED.md`).
- The console gives a new realm the node's nonce lifetime, 300 s, not 3600 s (2026-12-25, in `TODO/COMPLETED.md`). Realms
  already made in the console keep 3600 s until someone edits them: say so in the next minor's release notes.
- The automated browser call rings before it is answered, and passed (2026-12-25, in `TODO/COMPLETED.md`).
- The Phone keeps the realm's `outbound.flows` registrations, each to a different node (2026-12-25, in
  `TODO/COMPLETED.md`), merged.
- First: node-b's `0.14.1` span one thread at 100% of a core for days and answered its callers 500 (A node that spins, below).
  Its service was stopped on the maintainer's order (2026-12-25, 15:28Z, through the coordinating session): it is
  disabled at boot too since about 16:00Z, on the maintainer's yes (relayed). Do not start or enable it without the
  maintainer's yes; both come with the contract 2 release. The cause is found and the
  coordinating session told; the mend is on `feature/redis-large-replies` (worktree `build/spin`, off `develop`), red first,
  and its state is below. It is released on the maintainer's yes.
- In progress: a binding goes when its connection closes (A binding outlives the connection it was made on, below), on
  `feature/binding-close` (worktree `build/dtmf`), with node-b's mend merged into it. The new binding tests ran red against
  stub bodies on jupiter (2026-12-25): 10 failed as they should, 6 that guard bindings which stay passed. Its suite is
  item 2 above. After the merge into `develop`, the four things for node-b go to the coordinating session together.
- In progress beside it: `--print-config` masks its secrets, on `feature/print-config-mask` (worktree `build/mask`, off
  `develop`). Tests, code and docs are written, uncommitted, and nothing is built or run yet: `build/flows/red-mask/`
  (`src`, `tests`, stub bodies) red, then the worktree green, whole suite, after the binding work has its result. The same
  tree has the manual page, `docs/man/athenasip.1`, for a commit of its own.
- Next, in order: the SDK headers (written) and the arm64 Docker image (Smaller); then Milestone 7. The harness items left need no work now (The harnesses, below).
- The console's presence screens are built (2026-12-25, in `TODO/COMPLETED.md`). None of the console work since
  2026-12-24 has been looked at in a browser or tried against a real node.
- The admin was checked against the maintainer's ruling on admin interfaces (2026-12-25, in Decisions); the gaps and the
  plan for them are under The console. The coordinating session answered the same day: step A starts after node-b's release.
- The Tir Admin plugin's second step waits on Dannan 0.16.0's HTTP kit, its third, with which it goes live, on
  Lugh (The console).
- Dannan 0.16.0 is later than planned: it waits for Dannan's placement design (the maintainer, 2026-12-24, relayed).
  `dannan::config` does not depend on it; `../dannan/docs/upgrading.md` lists what 0.16.0 changes.
- Tir Admin's session mounted our module (`89761ba`) headless against the stand-in node and sign-on
  (2026-12-24, reported by it; we have not mounted it ourselves): all 8 steps pass in Chromium, Firefox and
  WebKit, and at 390 px all 13 sections fit in Firefox and WebKit. Nothing to change. WebKit's one slow load
  (over 8 s) did not recur in 18 timed loads of 0.6 to 1.4 s; shared cores are the likely cause, not proved.
  Not covered: a change going through after the passkey step-up, calls, sound and the softphone, a real node
  with Lugh's tokens. AthenaSIP stays a link in the live console until our API takes those tokens: tell that
  session when it does, and it mounts the module again.
- node-b has a default-deny inbound firewall, applied by the coordinating session (2026-12-25, relayed). Open to all:
  3478 tcp and udp, 5349 tcp, 5060 tcp and udp, 5061, 8088 and 8089 tcp, 22000 to 22200 udp (rtpengine), 24000 to 24100
  udp (TURN relay). Whether plain 5060 and 8088 stay open is with the maintainer. 5062 tcp opens to node-c only, once
  clustered. A real call has to prove the media range when the service is started. node-c did not answer ssh that day:
  its ports are owed before it starts. A new port needs its rule there first.
- Waits on the maintainer: starting node-b's service again, with the release that mends it (it takes the router fix too).
- The board keeps one wait a session; a second replaces the first. A claim can be taken back during a long
  job, and the notice comes only with this session's next tool call: look at the claim before starting more. A job that outlives its claim runs on without one (the listener
  build did, 09:25Z to 10:46Z on 2026-12-24; the repin's build on corvus-neptune did from 20:51Z or earlier to 21:18Z,
  its claim gone before its `until` of 21:28Z, cause not known; the binding tests' red build did on 2026-12-25, its claim
  of 12:32Z gone by 12:47Z with an `until` of 14:32Z): give a long job an honest `until`, look at the claim at
  every check-in, and stop the job if it is gone.
- corvus-mars ended three boots abruptly on 2026-12-24, 42 to 84 minutes in, nothing logged: no long job there until the
  maintainer has looked at it. In Docker on neptune and jupiter, root is remapped: run with `--userns host`.
- The harnesses are on the build cluster, with no Docker: `tools/ci.sh e2e`, after
  `tools/ci.sh release`, in the trixie container, runs `run.sh` (20), `--lua` (20 expected, last whole at 18),
  `--rtpengine` (34), `trunk.sh` (4), `cluster.sh` (22) and `cluster.sh --lua` (22), all passing
  on jupiter (`trunk.sh` on 2026-12-23, the rest on 2026-12-24). A pass fails on "Failed regexp" in any `.err` file. Hosted CI does not
  run `e2e` yet (the maintainer, 2026-12-02). It was launched by a script
  run as `docker run --rm --userns host -v $PWD/src:/src -v $PWD/e2e.sh:/e2e.sh:ro debian:trixie sh
  /e2e.sh` (the copy on jupiter is gone); but take whichever machine is free
  (Do not prefer nodes, below), rsync the tree and run `release` first.
- The node audit is with the coordinating session (Any number of nodes, below), which sequences its fixes with
  the maintainer: no code for them until then. What landed on 2026-12-24 is in `TODO/COMPLETED.md`.
- The repin to Dannan `0.15.0`, Boost 1.92.0 and ML-DSA-65-only cluster certificates is on `develop` (`9e5c620`,
  2026-12-24, in `TODO/COMPLETED.md`), for the next minor. Owed before that release: the migration note in
  `debian/changelog` and the release notes (every cluster makes a new CA and certificates first, all nodes in one window;
  `docs/certificates.md`, Moving a cluster from P-256), the Dockerfile built once, the e2e harnesses and the minor
  release's matrix. node-b and node-c get their new certificates with their deploys.
- On jupiter, kept for the next builds: `/root/athenasip-repin` and the image `athenasip-repin:deps` (trixie with Boost
  1.92.0, Redis and a broker), run by `build/flows/repin-suite.sh`, which gives the broker a TLS listener too. Remove both
  once no next build needs them.
- The Redis connect that hangs and the suite's rare abort are fixed on `develop` (2026-12-25, in `TODO/COMPLETED.md`), for
  the next minor. `0.14.1`, on node-b, has the Redis fault: started while Redis is down, it hangs and does not exit.
- `dannan::config` is on `develop` (`c0278fc`, in `TODO/COMPLETED.md`), for the next minor. For that release's migration note:
  toggles are written in lower case, since `enable: True` is now refused at start (Dannan will put accepting it to the
  maintainer as a 0.17.0 candidate); a plugin module must be rebuilt, since `plugins::Setting` grew a member; and an
  environment or command-line `peers.*` setting makes a `peers` section, so a file still using `cluster:` stops being read.
- Owed to AthenaPhone's session, which was not open on 2026-12-25: that a binding over TCP, TLS or ws will go when its
  connection closes, unless it has push parameters. Tell it before that lands (its retest passed; nothing else owed). Waited on: Mimir 0.3.0, for the quickstart's
  datastore.
- node-b, at the maintainer's word (2026-12-01): plain UDP and TCP on 5060 and ws on 8088 beside
  TLS and WSS, forwarded from outside to node-b only; its WebSocket origins include the socket's
  own (`https://<public name>:8089`). Rollback copies sit beside its config.

The stack: AthenaSIP is one of the Cluster Stack's projects (Decisions, 2026-11-20), and
`TODO/2026-11-20-stack-integration.md` is the plan for what it takes from Dannan, Dagda, Lir,
Mimir and Lugh. Dannan is pinned at `0.15.0` on `develop`, `0.12.3` in the last release (no RSA anywhere, as AthenaSIP); SIP between nodes
runs over its listener under `peers:`. In the stack AthenaSIP uses Dagda and Dannan in-process
for storage and messaging, every existing backend staying (Decisions, 2026-11-23); those drivers
wait on a Dagda built on the Dannan we pin (its changelog puts 0.8.0 on Dannan 0.14.x; its move to
0.15.0 is under way, 2026-12-22) and on its log (D9), which its changelog does not show as
shipped. node-c waits, stopped, for them. Pins move only at a
minor release or for a fix (`CLAUDE.md`, Tests).

**Do not prefer nodes** (the maintainer, 2026-11-23, through the coordinating session): a job that
needs cores takes whichever build machine has them free now, never a particular one for its warm
build tree, an earlier build or habit. rsync the tree there and build from scratch; a missing
compiler, tool or development package is installed there (claim 1 core, `nice -n 19 apt-get
install -y <pkg>`, a board note naming the package and the machine). Wait only when no machine has
the cores, naming every machine (`claim-board wait --any`). The one exception is a job that must
run on one machine (a service that lives there, or jupiter for TSan with clang 19), said in the
claim's job text. Every build and test run is on the build cluster, never on the maintainer's Mac
(the maintainer, 2026-11-22).

Working rules from the stack (2026-11-20, the maintainer through the coordinating session):
heavy builds and test runs go to the shared build cluster by the claim board, claimed only for
a job ready to run and released when it ends, work other projects wait on first; versions are
written in full, `x.y.z`, Boost's too; on a dependency's new version, read its release notes and
look again at what of ours it replaces; refer to other sessions by role in anything tracked.

Milestones 1 to 6 are complete, presence and the review's perimeter work too (`COMPLETED.md`
has every item with what shipped). This file was rationalised against the tree on 2026-10-26,
against the record and the docs on 2026-11-22, and its lists tidied on 2026-12-02 (finished
items moved to `COMPLETED.md`). What is open is in two lists: **Next**, which nothing blocks, in
the order to work it, and **Waiting on something**, each item with what it waits on.

**The live nodes**, neither production. node-a is gone for the foreseeable future (the
maintainer, 2026-11-30), with its probe timer and its trunk to node-b.
- `node-b` on 10.102.1.20 (reinstalled; AthenaSIP set up again on 2026-11-01): `0.14.1` from the
  arm64 package (2026-12-01), the realm `athenasip.com`, TLS 5061 and WSS 8089, and for testing
  UDP and TCP 5060 and ws 8088 (2026-12-01); Redis and Mosquitto on loopback, rtpengine (DTLS
  certificate P-256) and coturn (3478, TLS 5349), the admin API and console on loopback behind the
  shared HAProxy at `https://athenasip.com` (Let's Encrypt, ECDSA, chain to ISRG Root YE). Its
  cluster listener is up with the cluster's certificates; the cluster CA's private key is off the
  node, on the maintainer's Mac. Probe subscribers 1901 and 1902 (recreated 2026-11-30), password
  only in `/root/.athenasip-probe-password` there. Each deploy there needs the maintainer's yes.
- `node-c` (node-c.example.com, another site): `0.13.2`, rtpengine and coturn installed,
  stopped and disabled, waiting for the in-process drivers (The third node).
- TURN credentials are minted by each node under `http.api.turn_shared_secret` and handed out by
  `/api/v1/subscriber/{realm}/config`; node-b's coturn is reachable from outside once its router
  forwards the ports (Waiting on the maintainer, 3).

**What passed for `0.13.0`** (2026-11-20, on an arm64 build machine, Debian 13): `tools/ci.sh`
`check`, `release`, `asan` (with UBSan, leak checking off), `tsan` (1644 tests each, with Redis and
a broker), `fuzz` (nine targets, 60 s each, nothing found), the Debian package with lintian; and
every job of `ci.yml` on GitHub, amd64 and arm64. The harnesses were not run for it (they needed
Compose then); they run again since 2026-12-02 as `tools/ci.sh e2e`, so the next minor release
gates with them. The interop fixture and the suite with AthenaPhone have not run since `0.12.0`.

**Once things are stable, video calling is a primary feature** (the maintainer, 2026-10-03): nothing
built may assume a call is audio only.

Items are in priority order: work top to bottom, and say why when something is taken out
of turn. Move items to `COMPLETED.md` as they land, with a note on what shipped.

## Waiting on the maintainer

Nothing below can move until these are settled. They are here rather than scattered through
the lists because a session that has lost its context needs to see them first.

1. **`athenasip-admin` on GitHub** still has its history from before the 2026-11-20 scrub, in
   public. Its code is in `console/`. The maintainer deletes the repository (decided 2026-11-22);
   until then it stays here.
2. **The router forwards for node-c**, when it is to serve: at node-c's site, to node-c, TLS 5061
   and WSS 8089, TURN 3478 udp and tcp and 5349, RTP 22000-22200/udp and relay 24000-24100/udp,
   and whatever port Dannan's listener takes for the cluster. No Redis or MQTT forwards: the
   cross-site plan is set aside (Decisions, 2026-11-23).
3. **node-b** (2026-11-01): the router forwards to 10.102.1.20 (TCP 5061, 8089, 5349; UDP and
   TCP 3478; UDP 22000-22200 and 24000-24100) and TCP 80 to 10.102.1.50, after which the node is
   tested from outside; PROXY protocol v2 (Next, Found setting up node-b); and the
   certificate's renewal, by hand with a TXT record or automated with Route 53 credentials. It
   expires 2027-01-30.
   **The live domain is parked: the maintainer, 2026-12-24, "leave [it] for now".** Change nothing and do
   not ask again until they raise it. What was found: it does not resolve (2026-12-23, 22:56Z); the registry delegates it to
   two AWS name servers that refuse it, so the console, SIP by name and TURN by name fail for every
   client. node-b itself is up. The hosted zone those servers belonged to no longer exists (the DNS
   session read it, 2026-12-24). The maintainer says the zone is still in AWS and carries mail; if so it
   is another hosted zone, not yet found, with name servers of its own. Either the registrar is
   pointed at that zone's name servers, or the domain moves to the maintainer's own, which serve the
   apex, node-c's address and the `_sips._tcp` SRV, once any mail records are added there. Both are
   the maintainer's.
4. **GitHub housekeeping**: the `CODECOV_TOKEN` secret (until it exists the upload cannot fail the
   run; then `fail_ci_if_error: true` in `ci.yml`).
5. **Review finding 30**: subscriber ids are FNV-1a-64 (`Util::stable_id`); a new id is a
   migration of every stored subscriber and binding key, so it waits for a decision on how.
6. **Releases**: the GitHub releases and apt staging of `0.13.1` to `0.14.1` (tagged, the arm64
   packages built, `0.14.1` deployed); GitHub releases for `0.10.0` to `0.12.0` (notes written); the
   Docker image and the Homebrew tap (`blackravenltd/homebrew-athenasip`) for any release; whether
   images go to Docker Hub at all. athenasip.org's "Where it stands" says presence is not built
   and AthenaPhone is iOS and Android (review finding 48); the site is outside the repo.
7. **The Homebrew tap's name** (`blackravenltd/homebrew-athenasip`): whether it follows the
   repository to `tomdionysus` (the repository itself has, 2026-11-30).
8. **The phone, when the maintainer lends it**: the browser call to AthenaPhone with
   `ATHENA_INTEROP_PAGE_URL=https://10.102.1.50:8443` (plain http gives the page no
   microphone), and the hold, DTMF and transfer checks under Waiting on something.
   `phone.py` taps only while AthenaPhone is in front; its wireless adb port is found by mDNS.

## How to prove it

`docs/testing.md` is the whole of it: the layers, what each answers that the one
before it cannot, and the exact commands. The short version, cheapest first:

```
tools/ci.sh check|release|asan|tsan|fuzz   the release gate, on a build machine (CI runs
                                 the same steps on GitHub for develop and main)
./build-tests/athenasip_tests    the unit suite, with Redis and MQTT set or they skip
tools/ci.sh e2e                  every harness below, against the release step's node
test/e2e/run.sh [--rtpengine]    the sipp scenarios, the second with a real engine
test/e2e/cluster.sh              the same call across two nodes of a cluster
test/e2e/run.sh --lua            any harness on the standard Lua scripts
test/e2e/trunk.sh                trunks, with sipp as the carrier
test/suite/run.sh                everything that runs unattended, the siblings' specs too
test/interop/verify.py live.json the live nodes, every transport (node-b only until node-c serves)
test/interop/phone.py            calls to and from AthenaPhone on the test phone, over adb
test/interop/up.sh --rtpengine   a node to point a real client at
test/interop/browser.sh          two browsers calling, direct then relayed through coturn
e2e/phone-call.spec.ts           (console/) a headless browser calls a real phone
                                 through a named node, with video; somebody answers it
test/interop/UAT.md              the call a person has to make
```

All of them pass before a minor release (`x.y.0`) is tagged, once; `0.13.0` was the exception,
gated without the harnesses (What passed, above). A patch release and a branch get
`tools/ci.sh release` on the cluster, and hosted CI's sanitizers (the maintainer, 2026-12-01; the
stack's rule in `../CLAUDE-STYLE-2026.md`, with pins moved only at a minor release and long jobs
in the background with one wake-up). 0.14.1 was the first gated that way.

**The sanitizers by hand are for a minor release or an intractable bug** (the maintainer,
2026-09-30, 2026-10-03 and 2026-12-01), never routinely on a change. Hosted CI runs `asan` and
`tsan` on every push to `develop` and `main` since 2026-11-20; its result is read when it ends.

What replaces them is the thing they were standing in for: reason about lifetimes and
threading directly, and exercise the change against a running node. Nearly every bug found
in the work since 0.7.0 came from running something rather than from a checker - a
connection the node addressed by a name that would never resolve, a UDP flow whose close
was silently skipped, a TURN username no browser could use.

## Principles

1. **Multi-master, clusterable, HA SIP server.** Any node serves any subscriber.
   Registrations survive a node dying. A dialog's state is in the datastore (2026-10-11),
   but its signalling does not move to another node yet (Parked).
   State lives in the datastore (the maintainer, 2026-10-11): the nodes share the datastore and the
   event system, and that is what makes them a cluster. A node holds in memory only caches
   of records, timers and its transport flows; the bus signals changes and is not storage.
2. **Standards first.** RFC 3261 in full (sections 16 and 17, timers A-K), plus 3263,
   3327, 3581, 4028, 5626, 7118, 8866, and for WebRTC/conferencing 4575, 4579, 8843.
   Compliance is proven by a sipp harness, not asserted.
3. **Easy to install, configure and use** without a telecoms background. Sane defaults,
   a ten-line config, one docker-compose, a CLI that generates the cluster CA and node
   certificates, and an admin UI that works out of the box. Every feature ships with
   the tooling and documentation that makes it easy, or it is not done.
4. **IoC / plugin architecture.** `Datastore`, `EventSystem`, `MediaEngine`, `PushService`
   and `Policy` are plugin kinds behind one registry keyed by (kind, URL scheme). Two implementations
   per kind: one built-in for zero-config single node, one canonical for production.
5. **Canonical backends:** Redis (datastore), MQTT (events), rtpengine (media), Lua
   (policy, beside the built-in default).
6. **Web video calling and conferencing are first class.** AthenaPhone is the client
   for now; a web client follows. Everything in the signalling and media model must
   already allow for it.

## Decisions

- (2026-12-26, relayed) AthenaSIP's next release is the one on contract version 2, and node-b's mend goes out in it:
  "Wait for the 4f line". No patch release on the present pins; AthenaSIP on node-b stays down until then.

- **(2026-12-26, relayed by the coordinating session) The cluster design, draft 4f, is what every project conforms to first.**
  "the focus is on building out and integrating with the new Dannan/Dagda structure. All Tir projects must conform to it
  ASAP." The stable parts are built while the several-keys rule is modelled ("Build stable parts, model 4.7").
- **(2026-12-26, relayed) A PUBLISH with SIP-If-Match is decided, so it needs a majority; a cut-off node takes first
  publications only.** We answer 412 with the reason in a header, so that a phone publishes afresh. REGISTER's Call-ID and
  CSeq are each node's own guard, since every REGISTER carries them.
- **(2026-12-26, relayed) No exception for a set of one member:** what it decided while cut off counts as decided.

Dated, and not reopened without asking.

- (2026-12-26, ours) **A conditional PUBLISH no majority can decide is answered 412 with `Warning: 399 <node>
  "no_majority"`**, because the client then publishes anew, which needs no majority; `Warning` and not `Reason`, which
  RFC 3326 keeps out of a 412.
- (2026-12-26, ours) **One JSON form for the records**, shared by `redis://` and `dagda://`
  (`src/datastores/records.{h,cpp}`), so a field added to a record is added once.
- (2026-12-25) **Admin interfaces** (the maintainer, relayed by the coordinating session): "Generally, admin interfaces
  shouldn't care what they're served under. Especially, because the individual admin interfaces should really be just
  containers for the admin plugin for that system - the plugins can be combined in Tir Admin." And: "they're expected to
  use the common component library and have compatible styling - there shouldn't be visual or stylistic jarring between
  the different system admins." As that session reads it: the page is a thin shell over the plugin module; no host name in
  settings or tokens and no choice by Host; the look is `tir-admin-ui`'s, and what it lacks is asked of Tir Admin.
  Then, the same day and relayed: "No, drop path. Just domain. But - write in such a way as the resulting SPA does not assume
  it's under the root (relative links etc)". So an admin is served at the root of its own host name, never mounted under a
  prefix, and yet no code assumes the root (this replaces the same day's earlier answer, prefixes found at run time).
  And "Dark and light", both the library's.
- (2026-12-25) **The shared admin page keeps its token for the tab** (the maintainer, relayed by the coordinating session):
  "Survive reload, tab only (Recommended)", the option chosen for the standalone host in `tir-admin-ui`, meaning
  `sessionStorage`. It replaces the console's rule that tokens are in memory only when the console moves onto that host, and
  not before. Passwords stay in memory only.
- (2026-12-25) **Admin routing** (the maintainer, relayed by the coordinating session): "Routing for admin interfaces: Proper
  grown up RESTful paths, no amateur-hour hash or query routing, real paths, path base injection (that's what the admin shell
  is for), refreshes work properly, hard linking works properly. No exceptions." As that session reads it: the shell is given
  its base and hands it to the plugin (`host.basePath`), and every route, link, asset and API address is built on it. Its
  gate: `tir-admin-ui`'s source check, and three browser tests of the built admin under a base that is not `/` (a hard link
  to a deep screen, a refresh there, a link that keeps the base), red first; no admin work merges without them.
- (2026-12-25) **A stranger's refused INVITE is counted, not stored** (the maintainer, relayed by the coordinating
  session): "Count, don't store". An INVITE this node's own policy refuses, from a caller who is not authenticated and
  before it is sent on to anyone, goes into the metrics and a rate-limited log line, not the call history. Busy, no answer
  and wrong number stay in the history. Scanners' refused calls, kept 30 days, are what grew node-b's history.
  Our reading, not the maintainer's words: a routing script's 403, 603, 607 or 608 to such a caller is a refusal too. The
  coordinating session will put it to the maintainer.
- (2026-12-25) **A binding goes when its connection closes** (the maintainer, to a narrower proposal that kept a TCP or TLS
  binding made without outbound): "This doesn't make sense. There's always a close-notifiable stream socket unless we're
  using UDP. Close when it closes." So every binding made over TCP, TLS, ws or wss, outbound or not; UDP has no close and
  expires. Our reading, not the maintainer's words: a binding with push parameters stays, since a sleeping phone's
  connection is closed and the push that wakes it is sent by that binding (RFC 8599).
  Also our reading: a binding with a Path stays, since the connection is the edge proxy's and not the client's (RFC 3327).
- (2026-12-25) **`--print-config` masks secrets, with a flag to show them** (the maintainer): "Mask, with a flag to show".
  Its output gets pasted into reports; with the flag it can still be saved and loaded again.
- (2026-12-24) **Any number of nodes, none special** (the maintainer, relayed by the coordinating session): "All
  projects that store data need to be: any number of nodes. nodes can come and go. nodes add redundancy and
  capacity. No node special, no (permanent) role special." As that session reads it: one node or many; joining and
  leaving a running cluster with no refound and no outage; each node adds copies and capacity, so data is spread
  over subsets of nodes, not copied whole to each; a temporary role any node can take over is fine.
  Clarified the same day (the maintainer, relayed): "there are valid cases for full replication." A whole copy on
  every node is right for small data every node reads; data that grows with people or traffic must be able to
  spread. Our reading, for the driver's design: realms, trunks and admin users may be whole on every node;
  subscribers, bindings, calls and presence must spread.
- (2026-12-22) **Nodes name a client to each other with RFC 3841 caller preferences** (the
  maintainer, choosing between two): an RFC 5626 instance with flows on more than one node is one
  target, and the request to a peer for it carries `Accept-Contact` with its `+sip.instance`; the
  peer's ordinary request carries `Reject-Contact` for it. The Request-URI stays the address of
  record, so the peer's policy still applies, and an older peer ignores the headers. Not taken: a
  Path with a flow token, which skips the peer's policy.
- (2026-12-23) **Commits and pushes are made as the work needs them** (the maintainer: "commit and
  push when you need to"), without asking each time: finished, gated work on a feature branch, its
  merge into `develop`, and `develop`'s push. Tags, releases, `main` and deploys still wait for his
  word each time. Narrowed on 2026-12-26 ("Feature branches free", relayed by the coordinating session): `feature/*`
  branches are committed and pushed freely; a merge into `develop` waits for his yes like the rest.
- (2026-12-24) **The cluster CA and node certificates are ML-DSA-65 only** (the maintainer, choosing among
  three), from the release that moves to Dannan 0.15.0: `--ca-init` and `--ca-node` make nothing else, and
  `peers:` refuses P-256, with no `crypto::Relaxation`. The stack is post-quantum, and an exception would
  keep classical certificates in use. This replaces the P-256 of 2026-11-30, below. Every existing cluster
  makes a new CA and certificates before that upgrade, or its nodes do not connect to each other: the release
  carries a migration note, `--check` names a P-256 file as the fault, and node-b and node-c are reissued with
  their deploys. TLS to phones, browsers and trunks is unchanged.
- (2026-12-22) **A node's own WebSocket origin is allowed without being listed** (the maintainer):
  it is never cross-site, and a client that sends it was refused with a 403.
- (2026-11-30) **SIP between nodes runs over Dannan's listener and connector, under `peers:`** (the
  maintainer, choosing among three): mutual TLS through `dannan::listen` (its limits, deadlines and
  refusal of RSA), with no Dannan node in-process, so a Redis and MQTT cluster keeps working; the
  certificates stay the cluster CA's that `--ca-init` and `--ca-node` make (P-256). The settings
  move from `cluster:` to `peers:` (`peers.listen.address`, `.port`, `.advertise`;
  `peers.tls.ca`, `.certificate`, `.key`), named as Dannan's `add_listener_settings` names a
  listener's, leaving `cluster.*` to Dannan's node for the in-process `dagda://` and `dannan://`
  drivers. node-b's configuration moves with the release that ships it, with a migration note.
  Not taken: keeping AthenaSIP's own listener under a new name; carrying SIP on Dannan's node wire,
  which every multi-node deployment would then need.
- (2026-11-30) **Admin users stay local, and Lugh is a second identity source on one code path**
  (the maintainer): a node needs no Lugh to be administered and `--add-user` still recovers it;
  Lugh's six roles arrive as `athenasip:<role>` scopes, verified offline (integration plan, part C).
- (2026-11-30) **The repository is `tomdionysus/athenasip`** (GitHub moved it): the remote, the
  Debian package's fields, the README and the docs follow; the Homebrew tap keeps its name until
  the maintainer says.
- (2026-11-30) **`0.14.0` is cut from `develop`** (the maintainer): the RSA refusal and Dannan
  linked, gated on the build cluster, deployed to node-b and installed on node-c (still stopped).

- (2026-11-30) **No RSA** (the maintainer, on a possible complete classical break of RSA; also the
  maintainer's standing rule for every project). Nothing this node serves rests on RSA: no RSA key
  or certificate on a listener, and no RSA-signed certificate in a served chain. Nothing it trusts
  for itself does either: the cluster's CA and certificates, its peers, Redis and an MQTT broker.
  TLS 1.2 is ECDHE with AEAD only (`src/servers/tls_policy.*`). Where a third party offers nothing
  else, a named exception accepts it on that connection alone, warned at startup and by `--check`:
  APNs (Apple's hosts), Web Push to Mozilla's service, FCM's sign-in (signed with the RSA key Google
  issues; its servers are ECDSA and held to it), and a trunk with `tls_allow_rsa: true`, warned at
  each connection as well (the maintainer chose the warned exceptions over refusing those services,
  and the per-trunk opt-in over refusing carriers).

- (2026-11-23) **`redis://` gets a RESP client written by hand on Asio, in place of `boost::redis`**
  (the maintainer, on the Boost proof: `boost::redis` needs Asio from Boost 1.86, `boost::mqtt5`
  builds on Debian's 1.83). It drops a dependency and lets AthenaSIP build on Debian 13's Boost
  1.83 and the packaged libdannan, with only `boost::mqtt5` pinned over it, as the rest of the
  stack does (Dannan's option (a)). Dannan leans the same way; Mimir's RESP code is a reference
  for the parsing.

- (2026-11-23) **In the stack, AthenaSIP uses Dagda and Dannan and nothing else for storage and
  messaging, linked in-process** (the maintainer, directly). A `dagda://` datastore and a
  `dannan://` event system are plugins, in-process as `memory://` and `local://` are: each node
  is a member of a Dannan cluster, Dagda replicates the records among the nodes, and the nodes
  find each other over Dannan, with no broker and no external store. **AthenaSIP must remain
  usable with Redis and MQTT, or memory**: every existing backend stays, and a single node still
  needs nothing. This supersedes the 2026-11-20 route for the bus through Lir, for the stack's own
  deployments, and the idea of running AthenaSIP on Lir and Mimir on its nodes. Linking Dannan and
  Dagda is a new dependency, taken because the stack links rather than duplicates.
  `TODO/2026-11-20-stack-integration.md`, parts D and E.

- (2026-11-20) **AthenaSIP is part of the cluster stack** (the maintainer, confirmed in session), and
  takes its group rules: hosted CI kept green with badges, coverage and CodeQL (`tools/ci.sh`,
  `.github/`), which replaces the 2026-10-26 decision against hosted CI; Debian packages at
  each release by the stack's convention; heavy builds and tests on the shared build cluster;
  the console in this repository (`console/`). The datastore's route into the stack is a native
  `dagda://` driver, written as Dagda's register map, leases and log are released, with
  `redis://` until then; `memory://`, `redis://`, `local://` and `mqtt://` all stay.
  `TODO/2026-11-20-stack-integration.md` has the plan.
- (2026-10-26) **Conferencing's four questions** (`docs/design/conferencing.md`), the maintainer:
  1. Focuses are trunks. `/api/v1/focuses` is a view on the trunks that carry a `focus`
     attribute, not a record of its own.
  2. `builtin://` does not route conferences: the point of `lua://` is that this behaviour
     is configurable. Conferencing is the standard scripts' (`athenasip.standard`), and the
     node reads a trunk's `focus` attribute only for its API views, never to route.
  3. Mute state from the start: the node watches each room at its focus for RFC 4575
     `conference-info` (the design's step 6) as part of the feature, not an option.
  4. The prefix is the operator's; the quick start shows `conf-` and says a numeric prefix
     suits phones that cannot dial letters.

- (2026-10-12) **Every flavour of DTMF is handled** (the maintainer): RFC 4733 telephone-events,
  SIP INFO (`application/dtmf-relay` and `application/dtmf`) and in-band tones, passed
  through when both ends agree and converted when they differ. AthenaPhone does the same
  on its side; its session has been told.

- (2026-09-17) Nodes proxy SIP to each other (Path / Record-Route / Via). MQTT is for
  events, presence, discovery and observability, never on the call setup path.
- (2026-09-17) Inter-node authentication is mutual TLS from a cluster CA on a dedicated
  listener. Cluster-CA client cert = peer node (Route trust); anything else = endpoint
  or trunk (Digest).
- (2026-09-17) Cluster discovery: retained MQTT `nodes/<id>/status` messages carrying
  the node's SIP and inter-node TLS addresses; Redis holds registration ownership with
  TTL.
- (2026-09-17) MySQL, PostgreSQL and SQLite drivers are deleted. `memory` + `redis` for
  datastores, `local` + `mqtt` for events and `builtin` + `rtpengine` for media are what
  ship in-tree and are tested in v1. The architecture privileges none of them: every
  driver, in-tree or not, registers through the same plugin contract, and DynamoDB,
  NATS, Kafka or anything else is a plugin someone can write, not a roadmap item the
  core carries.
- (2026-09-18) The plugin contract is a stability promise. It is versioned, it is async
  from its first version because it cannot be made async later without breaking every
  plugin built against it, and a plugin receives its own YAML root plus read access to
  the system config. Plugins are compiled in for now and become shared libraries with
  autodiscovery later, through the same contract.
- (2026-09-17) rtpengine (ng protocol) is the flagship media engine. `RTPProxyClient`
  (rtpproxy text protocol) may remain as a driver but nothing is built on it.
- (2026-09-17) `MediaEngine` carries capabilities: `bridge`, `conference`, `record`,
  `transcode`. It is not a two-party SDP rewriter.
- (2026-09-17) `Call` is multi-party from the start (participants, optional conference
  focus).
- (2026-09-17) The transaction layer is the four RFC 3261 section 17 state machines.
  `is_reliable()` only disables timers A/E/G and shortens D/K.
- (2026-09-17) WSS is required (browsers need a secure origin); WS stays for local
  development.
- (2026-09-17) Conferencing is RFC 4579 focus routing. FreeSWITCH `conference` is the
  first focus; an SFU (Janus / mediasoup / LiveKit, or rtpengine publish/subscribe)
  comes later behind the same URI scheme.
- (2026-09-17) Lua scripting stays parked and out of the build path until there is a
  real use. When it returns it is a routing-policy plugin, not a core feature.
  **Superseded 2026-10-07 (the maintainer):** routing and authorisation are decisions a policy makes
  and the node carries out, and a script is how a deployment expresses them, because a
  configuration option for every case makes a configuration nobody can read and still
  cannot express the next case. `policy` is a plugin kind with five hooks (`authorize`,
  `route`, `on_failure`, `register`, `init`; presence added a sixth, `watch`, on
  2026-10-11, and `on_call_ended`, a notification, came on 2026-10-26). Two drivers ship and
  both stay: `builtin://`
  is today's behaviour in C++ and the default, so a plain node runs no script;
  `lua://` runs Lua 5.4 scripts, and the standard scripts reproduce `builtin://` exactly,
  which a fixture in the tree keeps checked. Trunks are records in the datastore plus
  scripts, never configuration. The SIP mechanics (transactions, Via, Record-Route, flow
  tokens, Digest verification, nonces, media anchoring, the RFC 3261 16.7 rules) stay
  native and cannot be reached from a script. Design: `docs/design/scripting-1-the-node.md`
  and `scripting-2-the-engine.md`.
- (2026-09-17) Core runs on a single strand. Servers post into it.
- (2026-09-20) Nodes can sit behind a load balancer, and the shape it forces is this. A
  binding shares; a flow does not: the Redis row is readable by any node, but the socket
  a TCP, TLS, WS or WSS client registered on lives on one node, so a node that reads a
  binding it does not own forwards to the node that does, which is what
  `Location.node_id` and `Location.flow_id` are for. Connection-oriented transports
  balance cleanly because the balancer pins a connection to one node; UDP does not,
  because an L4 balancer cannot see Call-ID, so front UDP with a SIP-aware dispatcher or
  do not balance it. TLS is passed through and never terminated at the balancer, because
  the cluster-CA peer certificate is what distinguishes a peer from an endpoint.
  Record-Route names the node, not the balancer, so in-dialog requests come straight
  back to the node that anchored the media, which is coherent with principle 1 and needs
  no dialog replication; every node therefore needs a client-reachable address of its
  own as well as the shared one. RFC 3263 SRV is the failover mechanism for SIP
  endpoints and needs no balancer; browsers cannot use it, so they get a balancer or a
  provisioned list from `GET /api/v1/subscriber/{realm}/config`.
- (2026-09-21) Client failover without infrastructure. A realm should survive a node
  dying without the operator running DNS they control, which is what principle 3 asks
  for and what RFC 3263 alone does not give. The answer is the standard mechanisms
  first and an optional extension for what they do not cover, in this order: RFC 3608
  Service-Route and `GET /api/v1/nodes` (both done), the node list fed from discovery,
  RFC 5626 outbound with two flows to two nodes, RFC 3263, and last the
  `AthenaSIP-Alternate-Server` header. The M4 items carry the detail.
- (2026-09-21, reversed 2026-10-03) The type for a subscriber was renamed `Account` in the
  code, because `Subscriber` would have collided with SUBSCRIBE (RFC 6665) the moment
  presence arrived. It is `Subscriber` again: see the 2026-10-03 decisions.
- (2026-09-25) The vocabulary, which every document, endpoint and role name follows: a
  **user** is a thing that can use the API, and the admin interface is only a client of
  the API; a **subscriber** is a thing registered on a realm to make and receive calls.
  Neither is created from the other in either direction and neither credential works as
  the other. The resource became `/realms/{realm}/subscribers` on 2026-10-03, and the
  type `Subscriber`.
- (2026-10-05, replacing the 2026-10-03 and 2026-10-04 decisions on browsers) A subscriber
  reaches its own API routes, all under `/api/v1/subscriber/{realm}/`, with HTTP Digest
  (RFC 7616) and its SIP credentials: the HTTP realm is the SIP realm, so the stored HA1 is
  the key. A softphone gets its ICE servers and a minted TURN credential there, so coturn
  stays in shared-secret mode (it cannot also take long-term users: tested 2026-10-05).
  `/client/config` moved there with no alias, and the console follows.
- (2026-10-04) nghttp2 is a dependency, for APNs, which speaks only HTTP/2.
- (2026-10-04) A node asks the `stun:` servers already in `http.api.ice_servers` for its own
  address, and no others: no public STUN server by default.
- (2026-10-04) A REGISTER for a domain no node serves is forwarded for this node's
  subscribers by default (`sip.forward_register`), over any transport.
- (2026-10-03) the maintainer's answers to the questions that were waiting on him:
  - The API says **subscriber** for a subscriber, everywhere and in one go:
    `/realms/{realm}/subscribers`, and `subscriber` / `subscriber_id` where a response
    said `account` / `account_id`. A subscriber belongs to a realm; a person who uses the
    admin interface is a user. No alias for the old path. The console followed in the
    same deploy.
  - **Deleting a realm deletes everything in it**: its subscribers and their
    registrations. It is in the `Datastore::realm_delete` contract, so every driver does
    it, not only the two in-tree.
  - **Every route is rate limited.** Public routes aggressively, authenticated routes
    appropriately.
  - **The admin interface does not need HTTPS yet**, unless it is really easy, in which
    case it is done to get it out of the way.
  - **No role is defined before it has routes to permit.** `manage-cluster` waits for M4
    and M5.
  - **`status_interval`** is in the node status payload, for monitors such as an external monitor to
    derive staleness from.
  - **Sanitizers are not routine** (see How to prove it).
  - **Terms are consistent everywhere, and `docs/glossary.md` is where they are defined.**
    The event topic is `subscribers/<uri>/status`, and logs, API messages, docs and
    scripts say subscriber. Nothing consumed the bus topic when it changed.
  - **Internal names match external names.** A **user** may sign in and observe and manage
    the cluster; a **subscriber** belongs to a realm and can REGISTER and make and receive
    calls. **Account is not anything**: the C++ type is `Subscriber`, the datastore
    operations are `subscriber_*` (contract version 14) and the Redis keys are
    `athena:subscriber:*`, which reverses the 2026-09-21 rule that the type is `Account`.
    The Redis schema is renamed and a store is recreated to match, not migrated. What
    reads the event bus is a consumer, so that subscriber means one thing.
- (2026-10-03) A cluster is a full mesh: every node reaches every other node's inter-node
  listener directly (the maintainer). A node forwards to the node that holds a flow in one hop, with
  no Route between them, and discovery carries no notion of which node can reach which.
  Nodes that cannot reach each other are not a cluster with a hole in it; they are two
  servers. A client only ever talks to the node it is connected to: the inter-node
  addresses are in the route set, and only a node dials them.
- (2026-09-25) There is no superuser role, and no role implies another.
- (2026-09-29) `Datastore::session_delete` succeeds whether or not that hash was held, and
  the realm and subscriber deletes still report when there was nothing there. A session is
  named by a secret the caller presented, so an answer distinguishing "that was live" from
  "that was never live" is a way to ask this node whether a token is real, one guess at a
  time, on a route anybody can reach. A realm name is not a secret. `API_VERSION` did not
  move, because the shape did not change - which is exactly why `docs/plugins.md` now says
  the version tracks shape and shape is not the whole contract.
- (2026-10-01) No configured API tokens of any scope, and no setup or bootstrap token.
  The first administrator, and recovery, is `athenasip --add-user` on the host and nothing
  else; on `memory://` that command creates the user in the node's own datastore and
  carries on serving. A file that sets `http.api.tokens` is refused at start. Automation
  signs in as a role-limited user, as `node-a`'s provisioning does.
- (2026-10-01) Behaviour that differs between SIP servers is a setting, not a choice made
  for the operator. Each lives in one plainly named per-realm section, with a server-wide
  default in the config. The shipped default is exactly what the standards say, and every
  setting can be set to reproduce Asterisk, Kamailio/OpenSIPS or FreeSWITCH. Established
  servers are the reference for least astonishment, for migrating operators and for their
  clients. AthenaSIP is built for every RFC-compliant client, never tuned to AthenaPhone
  or JsSIP, and where it adds value it does so visibly and never by silent learning. The
  first use is what a callee is offered (Milestone 3): transport default, a per-subscriber
  profile, one re-offer on 488 reported to the operator, then OPTIONS-advertised SDP.
- (2026-10-01) The proxy is not an open relay. A request out of dialog whose From is in a
  domain this node serves is authenticated as that subscriber, whoever it is calling: RFC
  3261 22.3, a 407 with Proxy-Authenticate, answered with Proxy-Authorization for that
  same subscriber, or a reliable connection that carried an authenticated REGISTER for it. A
  From elsewhere may call into this node's domains and nowhere else (403). Requests in a
  dialog this node is on, ACK and CANCEL are not challenged. Found because the proxy had
  no 407 at all and forwarded a stranger's INVITE anywhere. What a client needs to do
  about it is its own session's work.
- (2026-10-02) Contact rewriting is a behaviour setting, off by default (the maintainer). The NAT item
  had left it as a judgement call; it is `behaviour.rewrite_contact`, Asterisk's
  `rewrite_contact`, and WebSocket clients are never rewritten.
- (2026-10-02) The cluster CA is made by the node with flags, `--ca-init` and `--ca-node ID
  --san NAME`, matching the command line there is rather than the subcommands this plan
  first named.
- (2026-09-29) A route declared with an empty role set means **any authenticated caller**,
  not a public route; a route open to anyone says so with `Router::add_open`. The old
  `public_scope` was an empty string, so a route that forgot to name its scope was open to
  the world. Forgetting now gives "must be logged in and may do nothing", which is the
  direction a mistake should fail in.
- (2026-09-30) A test asserts facts about this node's own configuration, never a client's
  labels for them. The case that settled it: Chrome reports a relayed local candidate as
  `candidateType: "prflx"` once connectivity checks run, so the browser relay test asserts
  the local port is inside coturn's configured range instead. Agreed with the console
  session and written into `docs/testing.md`.
- (2026-09-23) The browser end of the Milestone 3 harness is the admin client's own
  softphone, served by this node's static middleware, rather than a minimal page kept
  here. One page, maintained where the client lives, and tested where it is written;
  the cost is that the harness mounts a build from `../athenasip-admin` rather than
  serving something checked in, which is preferred to a copied bundle going stale. The
  Playwright spec lives beside the page in that repository and this side brings the
  node, rtpengine and the subscribers up for it.
- (2026-10-11) **All state lives in the datastore** (the maintainer). The nodes share the datastore
  and the event system, and that is what makes them a cluster: it is part of the point of
  the design. So every fact a node keeps is a record through the `Datastore` plugin, in
  `memory://`, `redis://` or whatever driver is configured; a node's memory holds caches of
  records, timers, and its own transport flows; and the bus signals that something changed
  and is never storage, since it may drop a message (MQTT here is at most once) and a
  reader must be able to read the fact back. One fact, one record: a feature that needs a
  fact another record already holds extends that record rather than keeping a copy. The
  retained `nodes/<id>/status` of the discovery decision stays: it is liveness, carried by
  a will, and nothing reads it as a record of anything else. The items under "State into
  the datastore" in Milestone 7 bring the tree to this. Dialog state is included: the maintainer said yes
  the same day to putting it in the call record, which supersedes principle 1's v1 terms
  for dialogs and leaves only the takeover of a live dialog's signalling parked.
- (2026-10-11) Presence (the maintainer, answering three questions):
  - **The node is the notifier for the `presence` and `dialog` event packages** of the
    subscribers in its realms: it answers SUBSCRIBE (RFC 6665), accepts PUBLISH (RFC 3903),
    keeps published state in the datastore, and sends the NOTIFYs. Line state for BLF
    (RFC 4235) comes from the dialogs the node already tracks, so desk phones need no client
    support. A SUBSCRIBE for any other package is forwarded to the devices, as before.
  - **Watchers: the same realm by default.** Any subscriber may watch any other in its own
    realm; anyone else is refused 403. A policy hook lets a script decide otherwise, as
    routing does. No XCAP and no per-user rule documents.
  - **No message-waiting indication for now**: nothing stores voicemail. A
    `message-summary` SUBSCRIBE is forwarded like any other package, so a voicemail server
    behind a trunk can still answer it.
- (2026-10-06) The node sends a BYE to each end when it ends a call by its own policy
  (`sip.media_timeout`, `sip.max_call_duration`) or for an administrator
  (`DELETE /api/v1/calls/{call}`, `manage-cluster`), as Kamailio's dialog module does. It
  never does on an RFC 4028 lapse, after which a proxy "MUST NOT send a BYE" (8.3). The BYE
  is the one the far end would send, entering the proxy like any in-dialog request.

## Architecture

The layering follows RFC 3261's own: transport, transaction, transaction user. `Core`
is the composition root and owns the strand; it does not process SIP itself.

```
udp/tcp/tls/ws/wss servers -> Connection -> Channel     transport   s18, RFC 3581
                                              |
                                      Transaction layer   s17: matcher + 4 machines
                                              |
                    +-------------+-----------+-----------+
                Registrar       Proxy       Dialogs       UA        transaction users
               s10, 3327,      s16, 3263   s12, 4028     (BYE to
               5626 flows      loose route              both ends)
                    |             |
                Datastore    MediaEngine       Events: observability only, never the call path
                (async)

Core = composition root + the strand
```

Everything below the transaction users is a plugin: datastores, event systems, media
engines, push services and the policy. They hang off the TU layer
and register through one contract, so adding a kind or an implementation touches nothing
above it. Policy is the one kind the transaction users call upwards into: the proxy and
registrar ask it who a caller is and where a request goes, and act on the answer.

The tree matches the diagram, with the trunk registrar (`src/trunk_registrar.*`) beside
the registrar as a UAC of its own. The local UA (`src/local_ua.*`) is the fourth transaction
user: it sends a BYE to both ends of a call this node ends, through the proxy. The notifier
(`src/notifier.*`) is the fifth, for `presence` and `dialog`; the diagram in
`docs/architecture.md` shows all five. That document describes the shape for a reader;
this section is the target, and the two agree.

### Known deviations from the standards

Each is deliberate and each is either an item below or a setting, and this list is so that
none of them is mistaken for compliance. **Re-checked against the tree on 2026-10-03:**

- RFC 3263: no blacklisting of a server that failed (4.3 permits it), so the next call
  tries it again first.
- RFC 5626: no `Flow-Timer`, by choice - the one value this node could give is longer than
  most NATs keep a UDP mapping. No 430 or 403 for an in-dialog request whose flow token
  names a flow that has gone, also by choice: the token is in every dialog's Record-Route,
  outbound or not, and today that request still reaches a desk phone through its Contact.
  No flow token in a Path this node writes as an edge for another registrar; M4.
- Forking is serial. 16.7 allows it, and parallel forking is Parked.
- A media-anchoring node rewrites the body it forwards, which 16.6 forbids a proxy, and
  re-offers the other profile once on a 488. It is the relay; `behaviour.media_anchor:
  false` turns all of it off, and where it cannot anchor the message travels on untouched.
- With `behaviour.rewrite_contact` on (off by default) the Contact an endpoint wrote is
  replaced with the address its message came from, as Asterisk and Kamailio do.
- Outbound TLS is to cluster peers, with the cluster's certificates, and to trunks,
  verified against the trunk's CA or the system's store. To any other host, such as one
  an arbitrary Request-URI names, it is refused rather than faked.
- Record-Route is written twice on every dialog-forming request rather than only where
  the interfaces differ. RFC 5658 requires the pair in that case and permits it in
  every case; the flow token in each value is what makes a call to a browser routable
  in both directions, so both are always written.

---

## Next

Nothing here waits on a device, a carrier, the maintainer or another repository. In order.

### A node that spins (found 2026-12-25, on node-b)

The cause, read on 2026-12-25 from `/proc`, `ss`, the journal, Redis and the code (nothing attached; no test yet):

- `Decoder::_read` (`src/datastores/resp.cpp:74`) starts an array again from its first element after every 16 KB read, so
  a large reply costs the square of its size. The thread had used 564,084 s in user space and 14,101 s in the kernel over
  7 days 9 hours, with 1.5 MB unread on its Redis connection. It is not a descriptor left ready, as first thought.
- The large reply is `Core::_orphan_sweep`'s `call_list` (`src/core.cpp:1832`): one `MGET` of every call in
  `athena:index:calls`, ended ones too, which are kept 30 days (`calls.history_retention`). It held 75,758, nearly all
  scanners' INVITEs refused with 403: about 87 MB. Redis counted 2,815 `MGET`s.
- What followed: other commands passed their 5 s limit, and callers got 500. Of 306 of the 183,601 call records sampled,
  163 were `Initial` with no expiry and in no index, so nothing removes them. Read from the code, not reproduced:
  `call_create` sends `SADD` only after `SET` is answered in time. Redis reached its `maxmemory` and refused writes.
- A restart alone brings it back: the data is still in Redis.

The mend, on `feature/redis-large-replies` (worktree `build/spin`), each part red first:

1. **The reader.** Red then green (2026-12-25): `Decoder` keeps an unfinished reply and reads no byte twice;
   `Limits::max_reply` (64 MB) and `max_elements` bound a whole reply, refused as `ReplyTooLarge`, and the connection
   comes back. The red snapshot (tests, with the new names only declared) is `build/flows/red-spin/`.
2. **Index reads in pieces.** `_async_mget` (`src/datastores/redis_datastore.cpp:1552`) asks for a bounded number of keys
   at a time; without this the bound above would refuse a large installation its own data.
3. **A call and its index in one step.** One script writes the record and its index entry, for create and for update.
   `athena:index:calls` holds open calls only; an ended call moves to a sorted set by when it ended, pruned by
   `calls.history_retention`. An ended call found in the open index (written by an older node) is moved when it is read.
4. **The contract.** `call_list` gives open calls only (the orphan sweep and the rooms list want no others); a new
   `call_history(limit)` gives ended ones, newest first, for `GET /api/v1/call-records`. `plugins::API_VERSION` 25, the same step
   as binding-close.
5. **The sweep.** No second one while one is unanswered, and a call of this node's own that it no longer holds at two
   sweeps running is closed, so a lost closing write does not leave it open until a restart.
6. **Refused strangers** (decision below). `Core::_dispatch_to_tu` shows every INVITE to `Dialogs::observe_request` before
   the proxy authorises it, and `Core::call_register` stores a record at once. So the store's write waits: a call is held and
   its event published as now, but `call_create` runs only when its INVITE is first sent on
   (`Core::client_transaction_start`), it is rung or answered, or it closes without the refused mark. The mark is set
   where the proxy refuses before authenticating: a policy reject and a digest challenge in `Proxy::_authorize` and
   `_authenticate`, and `_send_refusal`. A 404, 480, 486 or 408 is kept. `Core` counts them by code for `/metrics`
   (as `trunk_responses` is), and logs at a limited rate on the injected clock. A proven caller or a callee about to be
   rung (`Core::call_subscriber`) also begins the record. A script's own refusal of a stranger counts as one with 403, 603,
   607 or 608 (our reading, to be told to the maintainer). The per-request lines go to debug for an INVITE.

The Redis driver, settled: one script `kCall` takes the record, the open index, `athena:index:calls:ended` and each
subscriber's index (KEYS), and writes the record first, so a refusal for memory changes nothing; an update of an absent
call returns 0; a closed call gets the retention as its expiry on create too, and the sorted set is pruned by the same cutoff.
A second script moves the ended calls found in the open index, a batch at a time. Index reads go in batches of 500, each
handed on as it comes, so 75,000 old records are never held at once. `call_history` reads the sorted set from the latest,
not past the cutoff. The datastore tests for parts 2 to 4 are written, in
`tests/datastores/memory_datastore_test.cpp` and `redis_datastore_test.cpp`, and the sweep's in `tests/core_orphan_call_test.cpp`, not yet compiled.
The driver uses a sorted set for the first time (`ZADD`, `ZREM`, `ZREMRANGEBYSCORE`, `ZREVRANGEBYSCORE`): Mimir must serve
them before the quickstart moves to it, so its session is told with the script change.

State (2026-12-25): committed on the branch (`27a075f`) and merged into `feature/binding-close`, whose queued run tests both.
On neptune the call tests ran red: 14 of 251 failed. The whole suite then ran once: 1,788 passed, 14 failed, 3 skipped, and
none of the 14 is a fault in the mend. Seven needed `localhost`, which the unpacked image did not name (its `etc/hosts`
now does), and the script-equivalence test reruns some of those named here. Six were our tests' own faults, now corrected:
three used a helper that sent before it connected, two dated a call further back than the 30-day retention, and one scripted
a record without the `focus` field every real record has. The first three therefore proved nothing when they ran red, nor
did the fourth: `build/flows/spin-again.sh` has their red run, still owed (neptune, `red-spin-store/`). New and not
yet run: `AServerWithNoMemoryLeftLosesNoEndedCall`. When green: the record, the merge, and Mimir's session told of the
scripts and the sorted set.

Redis on node-b holds only AthenaSIP's keys, with no other client connected (checked 2026-12-25): nothing else fails
because it is full. For the maintainer, together, when the gate is green: the release, starting the service and enabling it at boot, and clearing
the leaked records.

Clearing and starting node-b, a draft to go to the coordinating session with the counts and the release diff (each step on
the maintainer's yes; nothing run):

1. With the service still stopped, a dry run, read only: `SCAN` of `athena:call:*` in small batches, counting the records
   by state, expiry and index. It lists what step 2 would delete, and the total is checked against the 183,601 seen.
2. Clear before the start, because Redis is at its `maxmemory` and refuses the writes a running node needs; `DEL` and
   `SREM` still work. Delete the records with no expiry and in no index (the leaked ones), then, if the maintainer agrees,
   the ended calls that were refused strangers, with their index entries. Never `FLUSHDB`: accounts, realms and bindings
   are in the same database. Batches, with memory read after each. A copy of the RDB file first, if the disk has room.
3. Before the start, `http.files.enable: false` in `/etc/athenasip/config.yaml`, with a copy of the file kept to go back to. The page
   there, `/usr/local/share/athenasip/admin`, is an older build, and the maintainer rejected carrying today's page as it is (relayed).
   This is the default, for their yes with the rest. The API stays; the console and its Phone are not on node-b until step A.
4. Install the release, start by hand, and check: CPU, memory, `/metrics`, the open and ended indexes, a real call each way
   with audio through the firewall. Enable at boot only after those pass.

### Any number of nodes: the audit (2026-12-24)

Read from the code at `1e7fd5b`, nothing run. Trunk registration and presence takeover are leases, and a dead
node's calls are closed by the lowest live `node_id`: no permanent role. The gaps, which wait on the coordinating
session's order with the maintainer:

- [ ] Losing the bus: peers go stale after three status intervals, and neither `Core::_orphan_sweep`
      (`src/core.cpp:1746`) nor `Notifier::_take_over` (`src/notifier.cpp:201`) checks that the bus is up. By
      reading, a node cut off from the bus but not the store could close the records of live, unanchored calls.
      Not reproduced, and not to be until it is sequenced (it looks first, the coordinating session agrees);
      then a failing test first. Waits on no other project.
- [ ] Leaving: no drain found (`src/main.cpp:712`); calls being set up are lost. Waits on no other project.
- [ ] The store: `redis://` is one connection to one host (`src/datastores/redis_datastore.cpp:177`), so a node adds
      neither copies nor capacity. The `dagda://` driver, or Mimir, over data spread on subsets of nodes. Held until
      Dagda's own audit shows which of its stores meet the rule: the coordinating session says its objects already
      live on sets of three, and its registers and leases may still be held by every node. It need not all wait on
      Dannan 0.17.0, which adds Dannan choosing placement itself.
- [ ] The key layout: multi-key `EVAL` and `MGET`, and one set for every call (`athena:index:calls`). Designed with
      the driver.
- [ ] Joining: a hand-set `sip.node_id`, and a certificate made by hand with the one CA key. Dannan's Admission
      (0.15.0), if it covers identity: not checked.
- [ ] Media: rtpengine engines are listed in every node's config (`src/media/rtpengine_media_engine.cpp:185`).

### The harnesses (free since 2026-12-02)

- [ ] `across-cancel-ringing` failed once in five runs at `5986eaa`, not reproduced since
      (2026-10-06: 15 runs on its own, three of the full harness). Keep the next failure's logs
      (`cluster-across-cancel-ringing*.log` and both nodes') and read them before naming a cause.
- [ ] Hosted CI running `tools/ci.sh e2e`, when the maintainer says (not yet, 2026-12-02).

### Dependencies to their latest (2026-12-23, low priority)

The maintainer, relayed by the coordinating session: update common packages and dependencies to
their latest versions, at a low priority. The stack's own libraries stay at their planned pins. The
console, CI and the images are done (`TODO/COMPLETED.md`, 2026-12-23); the audits are in
`build/deps-audit/`.

- [ ] Deploy react-router-dom 7.18.8 to node-b (merged 2026-12-23): waits on the maintainer.
- [ ] node-c's rtpengine, for CVE-2025-53399: it did not answer on 2026-12-23. node-b has the fixed
      `12.5.1.31-1+deb13u1`.
      - Open, for a design question later: upstream says the fix only narrows the default learning
        to the first five packets, and that strict source, with learning off, or the new `recrypt`
        flag closes it for SRTP. AthenaSIP sends none of these flags; strict source breaks
        clients behind NAT.
- Debian's packages (OpenSSL, Boost 1.83, nghttp2, Lua, yaml-cpp) follow Debian 13's updates.

### The quickstart's datastore becomes Mimir (2026-12-23)

The maintainer, relayed by the coordinating session: "It should be Mimir", not Redis 8 or Valkey.
Its own branch, after react-router and rtpengine. The unit tests' server in `docs/testing.md` moves
too, and with it `tools/ci.sh` (`suite`, `e2e`), `test/e2e/cluster.sh` and `test/suite/run.sh`. The
`redis://` driver stays and is what speaks to it. No switch until the gaps are closed; they are
Mimir's to close. From Mimir's documents at 0.2.x and `docs/redis-scripts.md`, nothing run:

- Works: `PING`, `AUTH`, `SELECT`, `GET`, `SET` (`EX`), `DEL` (always one key), `EXISTS`, `MGET`,
  `SADD`, `SREM`, `SMEMBERS`, and `EVAL` of `lease` and `counter_add`.
- **Waits on Mimir 0.3.0** (its session, 2026-12-23), which closes what stops the switch:
  (1) persistence, as the quickstart keeps accounts and realms across a restart; (2) `EVAL` over
  several keys, all or none, up to five of ours: its blocker for us now. Presence no longer waits on
  it (every key is declared since 2026-12-23, and Mimir's gate replays the new body). It will say
  when each lands and when a build is ready for our suite.
- For our key design (the coordinating session, 2026-12-23, on the maintainer's ruling for 0.3.0): a
  script over keys in different slots will cost about three majority round trips, over keys sharing a
  hash tag one, once Dannan 0.17.0 lands. The presence script cannot share one tag as it stands: the
  record and its presentity index could (`{<aor>}`, though a record is now keyed by its ID alone),
  but the holder's index, by node, spans every presentity. Bringing it to one round trip would mean writing the
  holder's index apart, no longer in the same step. To weigh once it can be measured; a design
  question for the maintainer.
- Settled by its answers: the limit of about 8 writes a second to one key goes in 0.3.0 (it
  measured 8,242 a second on one node there, 6,520 from three); records over 64 KiB, large sets
  included, trail on other nodes until 0.3.0 (`CLIENT STRICT ON` until then); on a private Compose
  network a password with `auth.plaintext: true` is fine, TLS anywhere else.
- Open: no container image exists or is planned; Mimir raises it with the coordinating session, and
  publishing one is the maintainer's decision. The quickstart is Compose, so it needs one.
- Until then Redis is pinned at its latest 7.x, `redis:7.4.12-alpine` (on `feature/dependencies`).
- [ ] When the gaps are closed: the suite against a Mimir, then the harnesses, then the switch.

### rtpengine's DTLS key (2026-11-30)

- [ ] rtpengine's DTLS certificate on node-b and node-c is configured P-256
      (`dtls-cert-cipher = prime256v1`) and node-b's was regenerated at restart; a handshake that
      shows its key is still to do (two probes on node-b did not complete one: rtpengine took the
      answer but no handshake from an address other than the SDP's). Its documentation's current
      default is P-256, its old one RSA 2048.

### The sanitizers

- [ ] **Sanitizer runs build what they link with the same sanitizer** (the maintainer, 2026-11-20):
      Dannan is (`tools/ci.sh` builds it at the tag with `DANNAN_SANITIZE` for `asan` and `tsan`,
      and checks the library is instrumented), and Boost.JSON now comes from it. Boost.Thread is
      Debian's shared library, uninstrumented. UBSan's `vptr` suppression for Boost.JSON is not
      needed with an instrumented libdannan: 0.14.0's `asan` ran without it, clean
      (2026-12-01); `docs/testing.md` keeps it only for builds against the packaged library.
      Dagda, when linked, the same way as Dannan.

### The third node (2026-11-22)

node-c is a second machine, at a second site, that already runs another of the maintainer's
services. It joins node-b's cluster (the maintainer, 2026-11-22). Nothing is compiled on it, or on
node-b: both install the arm64 package built on the build cluster. The other service's session is
told before either machine is touched.

- [ ] node-c joins node-b on the in-process `dagda://` and `dannan://` drivers once they exist
      (integration plan, part D). Until then it waits (the maintainer, 2026-11-23).
- [ ] The realm's subscriber config listing both nodes.
- [ ] A call each way between a phone on node-b and one on node-c, and a REGISTER through either
      reaching the other: `verify.py` with a `live.json` for the two.
- [ ] AthenaPhone's `test:athenasip` against node-c, as it passed against node-b on 2026-11-30
      (17 passed, 4 skipped).
- [ ] The router forwards (Waiting on the maintainer, 2) are what this waits on from outside.

### The stack, now (2026-11-20)

From `TODO/2026-11-20-stack-integration.md`, part A: what needs no decision and nobody else.

- [ ] For the in-process drivers' design (Dagda's notes): a majority commit and a lease need a majority
      of the active nodes, so a cluster of two needs both up. node-b and node-c alone would stop
      taking leases when either is down.

Then the rest of part B: `dannan::config` with the stack's naming (Resume here, 4; the
integration plan has it). Later, each gated in that document: Lugh sign-in; the in-process
`dagda://` datastore and `dannan://` event system on one Dannan instance per process (Decisions,
2026-11-23); `mqtt://` proved against Lir and the `redis://` tests against Mimir.

### Found setting up node-b (2026-11-01)

- [ ] **PROXY protocol v2 from a trusted proxy**, on the HTTP and WebSocket listeners
      (asked of the maintainer, not yet answered: Waiting on the maintainer, 3). Behind HAProxy
      every connection comes from HAProxy, so the per-source API limits are shared by everyone,
      and SIP over `wss://athenasip.com/ws` on 443 would put every browser behind one address
      for the Digest guessing bans. Dannan's listeners take it since 0.13.0
      (`ListenerConfig::proxies`): look at that before writing our own.

### Left from the external review (2026-10-25)

`reviews/2026-10-25/athenasip-review.md`. Every finding but these is done (`COMPLETED.md`, The
perimeter, and fuzzing and hosted CI with `0.13.0`): 30 waits on the maintainer (5); 42, comments
that restate code, as files are touched; 45, adversarial tests, a corpus kept from the fuzz runs
and replayed as unit tests (each fix brought its own test already).

### DTMF, every flavour (Milestone 3, decided 2026-10-12)

Built 2026-10-26, and proved against rtpengine by the sipp scenarios 2026-12-24 (`COMPLETED.md`). Left:

- [ ] Each conversion against a real rtpengine and a phone: an INFO phone to the carrier's
      voicemail, and the carrier's events to an INFO phone. The sipp scenarios stand in for them so far.

### The console (`console/`, its own plan in `console/TODO/ACTIVE.md`)

Unblocked since the console moved into this repository (2026-11-20):

- [ ] The console's styling from Lugh's admin UI and sign-in through Lugh (the stack's dashboard
      rule): Lugh is on Dannan 0.12 on its `develop` and `lugh_client` builds on it (0.7.0 was in
      its gate on 2026-11-30, after refusing RSA passkeys); its next tag, 0.7.0, is cut when a dependant asks. Ask Lugh for it when part C
      starts: AthenaSIP pins releases, not commits (integration plan, part C).

- [ ] The console as a Tir Admin plugin, second and third steps (the maintainer's order of 2026-12-11 to every project, as the
      coordinating session relayed it; added to this plan 2026-12-23). The contract is
      `../tir-admin/docs/plugins.md`, `admin-api.md` and `components.md`, with `tir-admin-ui`
      0.1.7. One route table, two entries: the standalone page, which stays, and the plugin.
      - Suited already: React 19, React Router 7 and Vite; a bearer token and no cookie; `/api/v1`;
        an OpenAPI document; roles on every route.
      - To do in the API, tests first: the manifest, `/ready` and `/health` outside `/api/v1`;
        `whoami`, `cluster` and `node`; `ETag` with `If-Match` on changes; paged, sorted and
        filtered lists; the error shape and codes; CORS; scopes `athenasip:read`,
        `athenasip:<area>.write` and `athenasip:admin`, where part C plans `athenasip:<role>`; the
        listener's TLS as the contract has it.
      - To do in the console: the plugin entry, styles that hold in a shadow root, the shared
        components, and the calls following the API.
      - First step, done 2026-12-24 (`docs/console-plugin.md`): the plugin entry beside `main.tsx`
        in a library build, with the router under `host.basePath`, styles that hold in a shadow root
        and overlays kept inside it; and in the server the manifest, the module's serving and
        CORS from configured origins, none by default. Nothing in `/api/v1` changes shape.
        No sign-in form of its own: the token comes from `host.accessToken()`, tested against a
        stand-in that accepts it. Until our API takes Lugh's tokens the console lists AthenaSIP as a
        link to its own page (Tir Admin's decision of 2026-12-13, told to us 2026-12-24). The live
        console's origin will be `https://admin.tomcully.com`.
      - Second: the common API parts from Dannan's HTTP kit, which is planned for its 0.16.0 (0.15.0 is
        the latest tag), at our next minor. Third: the console's sign-on, with part C: Lugh's verifier, which Lugh
        is writing for its release on Dannan 0.16.0, and the six roles mapped to scopes, `admin`
        including the rest. The plugin goes live with this step, not before.
      - The softphone and the subscriber's own pages: Tir Admin's rule is that a plugin can do all
        its standalone page does, so no limit of its console is a reason to leave them out
        (2026-12-23). A plugin may hold the subscriber's Digest credential itself, and the
        microphone should work there (Tir Admin has not tried it). A SIP WebSocket on another host
        or port is listed in the registry's `reaches` as `https://host:port`; the console's content
        policy is being widened for that. The console is served over HTTPS, so `wss://` only.
      - The gaps against the ruling on admin interfaces (Decisions, 2026-12-25), read from the code that day:
        - One admin, two frames: both mount `AdminScreens.tsx` with the same routes, but each draws its own bars where
          `AdminShell` should, and the page is a second root and does not mount the plugin module. `me` (own account, own
          password) and the sign-in are standalone only, and go with our own password sign-on. `softphone.html` is the
          harness's page, of a screen the plugin has.
        - The name does not matter: nothing chooses by Host, and the console is let in by `http.allowed_origins`. Links start
          at the root, which assumes the root. Tokens have no `iss` or `aud`. `guessedSocket`
          (`console/src/app/surroundings.ts`) guesses the SIP WebSocket from the API's host name. The subscriber's
          client-configuration route shares the admin API's listener.
        - One look: only the contract's types come from `tir-admin-ui`. Our own are the palette, type scale (87.5%, scaled
          again in the plugin), about 450 lines of CSS, and `Modal`, record lists, paging, state tags, readouts, messages,
          `SectionNav` and the sign-in, where the library has `Confirm`, `DataTable`, `StatusPill`, `DetailPanel`,
          `Messages`, `NavBar` and `SignIn`. To ask of Tir Admin: a second level of sections, a place in the shell for a
          call in progress, a dialog holding a form. The dial pad, meter and video stay ours, in the library's tokens.
        - Order: (A) the library's look and `AdminShell` in both frames, the guess removed; the console alone,
          after node-b's release. (B) With the second step: the shared Overview, tables sorted and paged by the server,
          the subscriber's route on its own listener. (C) With the third: the page a thin shell over the plugin module.
        - The coordinating session's answers (2026-12-25; its decisions, which the maintainer may overrule): the page signs on
          and calls the plugin's own `mount(root, host)`, by one standalone host that Tir Admin writes in `tir-admin-ui` for
          every project, sign-on and account included; our bars and second root go when we move onto it, and `me` stays in the
          page until the maintainer rules on local accounts. Origins listed in configuration are allowed. The shared
          host offers two sign-ons only, the service's password session through Dannan's kit and Lugh where issuers are
          configured: no token field on any page and no token in a page's files ("Nobody signs in by pasting a token", the
          maintainer, 2026-12-13, relayed); configured tokens are for programs. A route that sets or reads a cookie takes only
          an `Origin` of `https://` and the request's `Host`, any name, the front door passing `Host` unchanged; one that
          returns a bearer token and sets no cookie takes its own origin or one in the configured list. Dannan's kit will
          answer 403 to any other, and we write no check of our own. That session takes our three requests to Tir Admin, and drafts
          the web standard's amendment for the maintainer: nobody else edits it.
        - Step A also meets the routing ruling (Decisions). The gaps, read from the code on 2026-12-25 and accepted
          by the coordinating session that day, to start after node-b's release. In order, each red first:
          1. The three browser tests and the library's source check in our gate; we have neither.
          2. The server (`src/api/static_middleware.h`): a path whose last segment has a dot is taken for a file and answered
             404, which a realm's own page would be; so is one with a trailing slash. Assets are to be known by their directory,
             never by a dot, and a trailing slash answers the screen.
          3. The console: `/sip/subscribers?realm=x` becomes `/sip/realms/{realm}/subscribers`, with no redirect; users, realms, subscribers,
             trunks and calls get paths of their own; the routed softphone screen stops reading the harness's query string,
             which stays on `softphone.html`; `site.webmanifest` names its icons where they are not.
          4. The page's router base, API base, assets and icons, and the manifest's `entry`, all from the root today: on the
             accepted design, `../tir-admin/docs/admin-base.md` (2026-12-25, nothing built yet), the one reference.
          What the design adds for us, against the code. We serve the page ourselves until step B, so the server's part is
          ours: its items 1, 2, 6 and 7.
          - The base is a setting per listener (starts and ends with `/`); the API, the manifest and the page answer under it, and
            the front door strips nothing. The server fills `%TIR_ADMIN_BASE%` in the page, escaped, `no-cache`, ETag over the filled bytes.
          - The reserved names are matched on the first segment as sent. On an admin's page the fallback is always on, and nothing else is
            a file: `public/favicon` goes under `assets/`. A screen's path answers 405 to any method but GET and HEAD, and
            the base without its last slash redirects. Any other site under `http.files` keeps `http.files.spa`.
          - `StaticMiddleware` passes on a segment that begins with `~`, which a screen may.
          - The manifest's `entry` loses its leading slash (`console/vite.plugin.config.ts`, the stand-in and
            `docs/console-plugin.md`): Tir Admin's console reads the old form in 0.1 and refuses it from 0.2.0. The contract stays 1.
          - The plugin adds `/api/v1` to `host.apiBase` itself, finds its files by `import.meta.url`, and builds paths with the
            library's helper. A SIP user named `.` or `..` needs another spelling in an address.
          - The gate is the library's `checkRouting` (Playwright Test 1.66.1) and its source check, under a base that is not `/`.
          - Ruled (2026-12-25, relayed by Tir Admin): a route the service registers answers before the fallback, and `metrics` is reserved,
            as `health` and `ready` are.
          - Accepted by the coordinating session the same day: a name that is only `~` signs, alone or followed by `.` or `..`, gets
            one `~` before it, on screens and in API paths, and our server takes it off. `~bob`, a valid SIP user, and `~~x` stay
            as they are. Our release notes name the change for the API paths it touches.
          - No page is released or deployed before it follows the design (the maintainer's order, relayed); a change of the
            API alone may merge to `develop`.
            The coordinating session reads node-b's fix release as not held (2026-12-25; its reading, which it tells the maintainer):
            the Debian package holds no page. The release notes say the console is not part of it. No page goes to node-b
            until step A is done.
          - `softphone.html`, the harness's page, is a file at the base, which the design does not allow. Our leaning: take it out of the
            admin's build, since a live admin needs no harness; the e2e fixture and `test/interop/browser.sh` then load it from
            its own build, with the same query string.
          The library is built first, after the trial; ours follows it and node-b's release.
          The plugin's router is on `host.basePath` already. A refresh on our own page asks for the sign-in again, since the
          token is in memory only. The shared host keeps it in `sessionStorage` for the tab, on the maintainer's word (Decisions); our
          own page keeps it in memory until we move onto that host.
          Route constants beginning with `/` are allowed, being relative to the router's base, and so is a query for a list's
          page, filter or sort, but not one that chooses the screen or the resource. It is looked at in both themes, and needs the library's release that has them.
        - When we take Lugh's client (step C): use a Lugh with `902ce5f` or later (key and token sources used after `stop()`),
          and destroy the `RelyingParty` in an `on_stop` step while the io threads still run; Lir found one destroyed after
          its io context was gone (relayed).
      - For the maintainer when it starts: whether our local accounts, and so our own sign-in and `me`, go with Lugh's
        sign-on; the contract changes `/api/v1` for whatever calls it now,
        so change it in one minor release or serve both for one; which area each role maps to in
        `athenasip:<area>.write`; and whether the softphone and the subscriber's pages belong in an
        administration console at all, a question of purpose only.

### A binding outlives the connection it was made on (found 2026-12-25)

Found by reading, for the console's "the Phone unregisters on tab close" (the maintainer, 2026-10-11); not reproduced yet.

- When a connection closes, the node forgets the flow (`Core::channel_unregister`) and leaves the binding in the store
  until it expires. Until then a call to it goes 430 and then 480, presence shows the subscriber there, and the binding
  counts towards `registration_max_bindings`. RFC 5626 section 7: on a flow known to be gone, a TCP socket closing for
  one, "the proxy MUST invalidate all the bindings in the target set that use that flow". It is not among the known
  deviations above.
- The browser cannot do it alone. JsSIP sends every un-REGISTER unsigned and signs it only after the 401, and a closing
  page is gone by then. A crash or a lost network sends nothing at all.
- Decided (Decisions, 2026-12-25): the node removes every binding made over a stream connection when that connection
  closes, except one with push parameters. The store removes it only while it still names that flow and node, in one step,
  so a client that has already come back keeps its new one: an optional call in the plugin contract.
- The design (2026-12-25), written but not yet built:
  - Also kept, as our reading: a binding with a Path. Its connection is the edge proxy's, not the client's, so its closing
    says nothing of the client. Tell the maintainer of both exceptions (push, Path) when this lands.
  - `Core::subscriber_register` (`src/core.cpp`) notes each binding on its Channel before the write, unless the transport is
    UDP, and whether it goes with the flow: one for push or with a Path does not. If the channel closed while the write was in flight, it removes the
    binding at once. `Core::channel_unregister` (`src/core.cpp:360`) removes what the channel noted, and publishes
    `presence_changed` only when the store did remove one. The qualifier needs nothing: it stops when its flow closes.
    Skipped when a newer connection from the same address and port, so with the same flow ID, already holds the binding.
  - The contract: an optional `Datastore` call beside `subscriber_unregister` (`src/datastores/datastore.h:222`), given the
    subscriber, contact, node ID and flow ID. It answers whether it removed the binding. A driver without it answers
    "does not support", and the binding expires as now. `plugins::API_VERSION` (`src/plugins/plugin.h:27`) goes up by one.
  - `memory`: compare and erase under its lock. `redis`: read the record, compare node and flow, then delete it and its index
    entry only if the record is unchanged. `_presence_change`'s script (`src/datastores/redis_datastore.cpp:1759`) already
    does exactly that, so no new script for Mimir to replay; add the use to `docs/redis-scripts.md`.
  - A node stopping: `main.cpp:758` closes every channel and `datastore->close()` follows at `main.cpp:772`, so the removals
    must be waited for, with a limit, before the store closes (`Core::bindings_settle`).
- [ ] Tests first: the contract's call in `memory` and `redis`, the node's part, presence and the event bus told of it, and
      what a node that is stopping does with its connections.
- [ ] The docs with it: `docs/how-a-call-works.md`, `docs/configuration.md` (push), `docs/plugins.md`,
      `docs/troubleshooting.md`, `docs/architecture.md`; and the next minor's release notes.

### Smaller, unblocked

- [ ] An arm64 Docker image beside the amd64 one: the Dockerfile built once on a build machine (owed for the next minor
      anyway), then `docs/releasing.md` and `docs/compiling.md`, which say `linux/amd64` alone.
- [ ] The SDK headers in the packages: a package `athenasip-dev` (headers, and a CMake package with
      `athenasip_add_module`), on `feature/sdk-headers` (worktree `build/sdk`, off `develop`, uncommitted, nothing run).
      `tools/ci.sh release` then builds the sample module against an install and has the node load it. Its
      `debian/athenasip.install` names `usr/share/man`, so it merges after the manual page. To prove: that step, and
      `dpkg-buildpackage` with lintian, which proves the manual page too.
- [ ] `--print-config` masks `turn_shared_secret`, passwords in URLs and every other secret, with an option to show them
      (Decisions, 2026-12-25). Written on `feature/print-config-mask`, `--show-secrets` being the option; not yet built.
- [ ] A manual page for `athenasip` (lintian's `no-manual-page`): written with the masking work; no package built with it yet.

### Milestone 7, the rest - conferencing and the web client

The order is the milestone's own:

- [ ] RFC 4579 conference focus routing (`docs/design/conferencing.md`, a focus as a trunk with
      an `attributes.focus`, eight steps). Steps 1 to 4 are in (`COMPLETED.md`). Still to do
      before step 5: `/api/v1/focuses` as a view on the trunks with a `focus` attribute
      (decision 1), and the quick start's `conf-` prefix with the numeric-prefix note
      (decision 4), which waits for a focus to show. Step 5 onward needs a FreeSWITCH as the
      focus and sipp with three participants (The harnesses, above).
- [ ] RFC 4575 conference event package proxied to participants; roster in the admin
      and client APIs (the design's step 6, and its decision 3).
- [ ] `MediaEngine::conference` capability implemented for rtpengine publish/subscribe
      (basic SFU), then an SFU driver (Janus / mediasoup / LiveKit) behind the same URI
      scheme. The builtin relay stays `bridge` only.
- [ ] RFC 6080 client configuration: looked at on 2026-10-26, a day's work (the notifier's
      package model has no room for `Event` parameters or `message/external-body`), for clients
      that do not exist yet; left until the web client wants it.
- [ ] RFC 8599 section 6, `pn-purr` for long-lived dialogs, which nothing needs yet.
- [ ] Web client repository: video calling and conferencing, JsSIP over WSS, served by
      AthenaSIP, configured from `/api/v1/subscriber/{realm}/config` with the subscriber's
      own credentials.

---

## Waiting on something

Each with what it waits on. None is forgotten; none can be worked here today.

**The phone (Waiting on the maintainer, 8):**

- [ ] The phone's media across the internet: AthenaPhone on mobile data to node-b.
- [ ] Hold and resume, and blind transfer (REFER proxying), verified against AthenaPhone.
- [ ] DTMF conversion and in-band proved on the test phone against the carrier.
- [ ] Presence with a real client. AthenaPhone agreed on 2026-10-11 to be it once its PJSIP
      engine has presence: one subscription per buddy for `presence` and `dialog`, PUBLISH
      of PIDF, BLF pickup with Replaces from the dialog ids the node sends.
- [ ] Interop matrix documented: AthenaPhone, JsSIP in Chrome, Firefox and Safari,
      Linphone, a hardware desk phone, Asterisk as a trunk.

**The maintainer's word (not now, 2026-10-12: do not ask):**

- [ ] Push proved against the real Apple, Firebase and Web Push services.

**The Homebrew tap (Waiting on the maintainer, 7):**

- [ ] The Homebrew formula tried against a published tag.

---

## Parked

Kept in the tree or history, not on any list:

- `RTPProxyClient` (`src/rtp/rtp_proxy_client.*`): rtpproxy text protocol. Out of the
  build path since 2026-09-21, the way Lua was. May become an `rtpproxy://` driver with
  `bridge` only; not a priority.
- A node taking over a live dialog's signalling when the node in its Record-Route dies.
  The dialog's state is in the call record and a surviving node that is sent a request in
  it carries the dialog on (2026-10-26), so this is routing and media, not replication: the
  request has to reach a surviving node, whose address is not in the dialog's Record-Route,
  and that node has to take the media over.
- Parallel forking. The fork is serial: one branch at a time, best response wins. 16.7's
  response context is written to hold more than one branch and the CANCEL path already
  walks it, so the change is in `_forward_next` rather than in the shape. Forking
  creates one dialog per answering branch (12.1) and the model holds them, but with one
  branch outstanding at a time the second is untested; parallel forking is what would
  exercise it.
- `Util::is_ipv4` (`src/util.cpp:148`) still uses a regex and does see network data, but
  the pattern is anchored with no nested quantifiers, so it is linear and not the hazard
  the message-path regexes were. Left deliberately.
