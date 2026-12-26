# AthenaSIP on the cluster design (draft 4f)

2026-12-26. How our records, leases and events go onto Dannan and Dagda as the cluster design has them
(`../dannan/build/cluster-design-draft4f-2026-12-26.md`; section numbers below are its own). What is written so far
is in `ACTIVE.md`, "Resume here"; nothing has run on a real cluster.
Shapes and rates are in `2026-11-23-dagda-requirements.md`. Where that file differs (a log for calls, a lease both
sides of a split can take), this one stands.

## Domain and spaces

One domain, `athenasip`, made when the cluster is founded. We store no objects and plan no change over several keys
or several sets, so nothing here waits on 4.7's several-keys rule.

| Space | Kind | Keys | Notes |
|---|---|---|---|
| `realms` | merged, later write wins | `<realm>/<item>` | One realm made on both sides of a split merges as one, item by item (3.3 to 3.7) |
| `subscribers` | merged | `<lower-case host>/<user>/<id, 20 digits>` | One key each: nothing in the contract reads a subscriber by ID. Two made apart under one name are both kept; the API reports the clash |
| `administrators` | merged | `<name>/<random identity>` | Must be creatable on a cut-off node. Declared so that a removal wins and is remembered for good (3.8); nothing else is kept here |
| `sessions` | merged, expiring | `t/<token hash>`, `u/<administrator name>/<token hash>` | |
| `trunks` | merged | `<name>/<random identity>` | |
| `trunk_status` | merged | `<trunk name>` | Written by the lease's holder |
| `bindings` | merged, expiring | `<subscriber id>/<binding>` | Call-ID and CSeq are the node's own guard on REGISTER; so is node and flow when a connection closes |
| `calls` | merged | `o/<id>` open, `h/<ended>/<id>` ended, `e/<id>` naming the `h` key, `s/<address of record>/<id>` | Record and index keys in one commit |
| `subscriptions` | merged, expiring | `r/<id>`, `a/<presentity>/<id>`, `n/<node>/<id>` | |
| `publications` | merged, with decided calls | as subscriptions | A first PUBLISH is merged; one with SIP-If-Match is decided, and is answered 412 with `Warning: 399 <node> "no_majority"` when no majority is there (RFC 3326 lets `Reason` into a response only where its code says so, and 412 does not; `Warning` is RFC 3261 20.43) |
| `counters` | merged | `<name>/<node>` | Each node writes its own cell, a read sums them. How a window starts across nodes is open |
| `reoffers` | merged, expiring | `<subscriber id>/<profile>/<node>` | Own cell for each node |
| `leases` | decided | `trunk/<trunk name>` 90 s, `takeover/<node>` 60 s | Longest term 90 s; the driver refuses a longer one |

## What our own contract must gain

`src/datastores/datastore.h`, every driver and the plugin contract's version:

- A failure carries a named reason, not only text: at least `not_founded`, `no_majority`, `arriving`, `lease_wait`
  (with the time left), `directory_recovering`, and "outcome not known", which is neither yes nor no.
- `lease` answers held, held elsewhere, or a failure with its reason. Only "held" lets a node register a trunk. It gives
  no number, because nothing of ours uses one yet; the caller counts the lease's end from when it sent the request.
- A conditional publication: replace this one only if its entity tag is still this one.
- Records found by a random identity, the name an attribute. Moving existing subscriber ids waits on the maintainer.
- The store's state, readable and told: a node not founded answers phones 503 and refuses `--add-user`, naming the
  command that founds. Written, not yet compiled: `Datastore::state()`, the gate in `Core::process_message`, and the
  refusal (`cli::needs_founded`), which names `athenasip --found`, a command that comes with founding: no release
  before it.

`redis://` and `memory://` stay, and stay whole: they give the same answers where the case can arise in them.

Found by reading, not yet proved by a test: `src/trunk_registrar.cpp:185` registers the trunk when the lease request
fails, so a store that fails makes every node register at once. `src/notifier.cpp:540-629` answers a PUBLISH refresh with a
get, a put under the new tag and a delete of the old, so two refreshes of one tag can both succeed (RFC 3903 6 lets one).

The shape for step 1:

- `Reason` on `Status` and `Result` in `src/plugins/plugin.h`, `failed` when none is given, `unsupported` in place of
  searching the text for "does not support" (`src/trunk_registrar.cpp:165`).
- `API_VERSION` goes from 25 to 26, so plugin modules are rebuilt.
- The trunk registrar registers when the lease is held, or when the store answers `unsupported`. It starts a timer of
  `kLeaseSeconds` before each request; on "held" that timer replaces the registration's last one. When the answer is
  refused or not known, or the trunks cannot be listed, a registration in place carries on until its timer ends, then is
  dropped without unregistering, and none is started.
- `presence_replace(old id, record, seconds)`, one step in each driver: false when the old publication is gone or
  has lapsed, which is a 412. A removal with If-Match is conditional too, so of two requests naming one tag only one
  succeeds. In Redis it is one script that declares the old key, the new key and their indexes.
- Tests: the registrar (`tests/trunk_registrar_test.cpp`), both drivers, `tests/datastores/redis_presence_scripts_test.cpp`
  for the declared keys, and PUBLISH (`tests/notifier_publish_test.cpp`). `docs/redis-scripts.md`, `docs/plugins.md` and
  `docs/design/presence.md` change with the code.

## The seam

`dagda://` is written over one port of ours, `ClusterStore`: merged commit, read and walk; decided change and strict
read; lease; states and events. One adapter speaks to Dagda and Dannan, one fake holds several nodes that a test can
cut apart and rejoin. The composition root makes the adapter. `dannan://`, the event system, has a port of its own over
Dannan's channels.

The driver, `src/datastores/dagda_datastore.{h,cpp}`, written on 2026-12-26 and not yet compiled:

- It is constructed with the logger, the `ClusterStore`, and the wall clock as a function. It is not in the scheme
  registry until the adapter exists. `connect` answers the store's state, so a cluster not founded says so by its reason.
- Parts of a key are escaped (`%` and `/`), since a SIP user part may hold a `/`.
- An operation that reads and then writes waits its turn behind others on the same record in this node; nothing but a
  decided call guards it against another node.
- A record and its index keys are always written together, unchanged ones too. An index key only one side of a split
  knew can still outlive the merge, so a reader skips one whose record is gone or no longer says what the key says. Such
  a key of an open call (`s/`) has no lifetime and stays as litter.
- Realms: an update writes only the items that changed. A realm is there while its `name` item is; creating one clears
  items an earlier one left.
- Two subscribers under one name: the lowest ID answers, the same on every node, until the operator deletes
  the name and makes it again.
- Users and trunks have no identity in our types, so the driver makes a random one at creation: `<name>/<identity>`, one
  key each. Two made apart under one name both stay and both are listed; the lowest
  identity answers by name. Deleting a name deletes all that is under it, for subscribers too, so that no second
  administrator of that name is left able to sign in. A trunk's status is keyed by the trunk's name.
- What Dagda answered (2026-12-26, `docs/guide/registers.md` there): the merge is for each key alone, the later HLC stamp
  kept, then the node id; a commit of several keys can be split by it, since a key only the earlier side wrote stays. A
  delete is a write, remembered 30 days. So every index is checked against its record on read, and a call's `o` and `e`
  are written by every write of it. A lifetime is an absolute time on the writer's clock, ended by each reader's own
  clock; a rewrite replaces it. Known there and to be mended: a lapsed value with the later stamp can beat an older live
  one at a merge. A node away longer than 30 days has its unseen writes handed to the host (`LateDataPort`, not built).
- A record handed over is serialised at the call, before anything is awaited: the caller goes on changing its own.
- Every operation is one coroutine on the caller's executor (`boost::asio::awaitable`, nothing new to depend on): a
  walk, a read and a commit in sequence read as they run. A record that cannot be parsed is a failure, not a crash.
- Calls: `h/<largest time less ended>/<id>`, so a walk gives the latest first, and `e/<id>` naming that key, because a
  call is asked for by ID alone. Both are written with the retention as their lifetime. Every write of a call puts or
  drops all of its keys, and the history believes an `h` key only while `e/<id>` names it, so after a split a call is
  in one list only.
- Presence, both kinds: the contract finds and removes a record by ID alone, so `r/<id>` is the record, with
  `a/<presentity>/<id>` and `n/<node>/<id>` as indexes, one space for each kind. A reader checks the record's own
  presentity or node, so an index key left behind does no harm.
- `presence_replace` decides the removal of `r/<old id>` against the value read, then commits the new record. A node
  that dies between the two loses the publication; its client is answered 412 at its next refresh and publishes anew.
- Counters: a node making its cell takes the end of a cell already there, so the cells of one window lapse together.
  Two sides of a split that both start a window have one each until both lapse.

The adapter's side, as the two projects' headers declare it on 2026-12-26 (nothing behind them runs yet, and names may
still change; corrections go through the coordinating session):

- Dannan's `cluster/registers.h`: `Registers::change` with `Expect::value_is` or `absent` is our `decide`; `declined`
  is our false, `not_known` our `outcome_unknown`. `lease` counts its term from the sending, as ours does; its
  `refused` carries the reason, with the time left for `lease_wait`. A `renew` takes the lease granted before, so the
  adapter keeps each one it holds. `cluster/cluster.h` has the founding act and the states.
- Dagda's `context_v10.h` has no merged space of small values yet: opened by name with its merge rule (Dagda's step 6),
  a decided change in one and a lease in a decided space (its step 10). `commit`, `read` and `walk` wait on step 6.

- A space's options are fixed when Dagda founds it, and opening it later with another tombstone policy is refused, empty
  or not (Dagda, 2026-12-26, relayed; read in its code at `da2dbe748`, not run). So the adapter names them all at the
  founding: `ConcurrentRule::later_write_wins` for every merged space, since the default is `keep_both` and the port promises
  the later write (an old space opened on defaults is `later_write_wins`, so code that names no rule gives an upgraded
  cluster one and a new cluster the other); and for `administrators` also `tombstone_wins` and `TombstonePolicy::never`. A space founded wrongly
  can only be replaced by a new one. We have none yet: `dagda://` has never run.
- A put on a key removed for good must come back as a failure, not a success: an edit of an administrator can race the
  removal. Dagda refuses it when this node holds the removal, the whole commit with it (its answer of 2026-12-26, from its
  code): `settled` is `refused`, `conflict` names the key and `found->tombstone` is true; any other conflict is a stale
  condition. The fake does the same, and the adapter's test asks for it.
- A removal made on another node and not yet received cannot be refused: the edit is saved on this node and lost when the
  removal arrives. So an edit's success means saved here, never saved everywhere. Dagda advises the adapter to watch the
  space (`Heads::watch`), read the edited key again when its head moves, and report an edit found removed as lost. Not
  built: it goes with the adapter, as a line in the log naming the administrator.
- Administrators carried over from another store, if a tool for that is ever written: the identity comes from the old
  record, not at random, and is put expecting the key absent, so that two nodes doing it make one. The design's entry 132
  has it done once, by the node that ran the founding act: a second node doing it later could put an old password back
  under a new stamp.
- A decided value handed over (entry 134) is logged and answered "leave it", whatever its place in the order: a trunk's
  lease from another founding means nothing here, and a publication's phone publishes anew. The answer must be given, since
  the hand-over is kept until it is.

Tests: `tests/datastores/datastore_contract_test.cpp`, the same cases on `memory://` and on this driver over the fake;
`tests/datastores/dagda_datastore_test.cpp`, what a split does. The tests of the other drivers stay as they are.

## The event system

`dannan://` over a port of ours, `ClusterBus`, designed 2026-12-26 from Dannan's `docs/guide/delivery.md` and
`membership.md`, and written the same day: `src/events/cluster_bus.h`, `src/events/dannan_event_system.{h,cpp}`, the fake
`tests/helpers/fake_bus_helper.h` and `tests/events/dannan_event_system_test.cpp`, none compiled yet. The contract's
drafts say nothing of messaging, so it stands on the channels Dannan has today. The port: publish a topic to whoever subscribes, this node included, with who missed it; subscribe to a
prefix; be told when a member becomes silent, departed or present; the store's kind of state. One adapter over
`dannan::Channels` and `Nodes`; one fake of several nodes, cut apart and rejoined as `fake_cluster_helper.h` does.

- A filter subscribes to its part before the first `+` or `#`, and `TopicFilter::matches` decides at the receiver.
- Events go by `ordered`: one lost is lost, as our contract allows (the bus is never storage).
- Retained state (`publish_state`: node status, trunk status) goes by `stream`. Each node keeps in memory the last
  message of each such topic it heard and gives it to a later subscriber. A node asks each member that comes
  into reach for the states it sent and its will, once it is listening itself, so a node that joins or returns has them.
  Nothing is stored. A state whose sender is away is not told to a node that joins meanwhile, which a broker would do.
- The will: a node's peers hold it, sent with its states. When a member becomes silent or departed, each node gives its
  will to its own subscribers and keeps it as that topic's state. A clean `close` withdraws it first.
- `connect` answers the port's state, except that a node not founded connects, with itself only: its events reach its
  own subscribers, and `is_connected` stays false until the founding. Not in the scheme registry until the adapter exists.

The adapter, from `cluster.h` (read whole 2026-12-26): `state` from `Cluster::states()`; `watch` from the events
`peer_in_reach` and `peer_out_of_reach`, subscribed first and then the members `reach()` gives, and after
`some_may_be_missed` from `reach()` again; publish and subscribe from `dannan::Channels`.

Tests first, over the fake: the shared cases of `local://`; a filter across nodes; a late subscriber's state; a joiner's
states; the will on a cut, none on a clean close; one delivery to each subscriber; a rejoin replaces the `down`.

## What draft 4g adds for the adapter

Read 2026-12-26 (its changes from 4f, sha256 `6cbc000e`). Nothing written here changes.

- `timed_out` is the one fault after which a write may yet land: it becomes `outcome_unknown`. `refused` carries the
  reason; any other fault means the call was not made, a plain failure.
- `no_entry` naming our domain: this node was cut off when it first declared the domain and has not heard its identity.
  The store is not ready until it has; phones get 503, as when not founded, and the log says which it is. The adapter
  answers `arriving` from `state()` and from every operation, never "nothing there". Checked 2026-12-26: only
  `not_founded` was covered, so such a node would have refused to start, or answered from an empty store; mended with
  `plugins::is_waiting`, not yet compiled.

Entries 89 to 114 (sha256 `bfea9e73`) change nothing else here: `absent` covers a key removed as well as one never
written, which is all `decide` asks; `cancelled` means nothing was sent, a plain failure. Administrators are merged, later
write wins, as ours are. We do not need Dagda's adapter for the kit's `UserStore`: our administrators are in our own
datastore contract, which must hold on `redis://` too, so ours would be written over that.

Entries 115 to 119 (sha256 `cbe832b1`) change nothing here either: we claim no name by a decided call, and what an adopter
held decided for us is a lease of 90 s at most or a conditional PUBLISH, which the phone sends again.

Entries 120 to 125 (sha256 `19a0ca64`): removing an administrator is final (the maintainer, 2026-12-26). The driver's keys
fit already, the port says it (`ClusterStore::removal_is_final`), and the adapter declares the space so. We seed no
administrator from a node's settings: the first is made by `--add-user` after the founding, once. The hold on changes over
several keys or sets (4.7) does not touch us: our commits are merged, key by key, and are read as if they can split. One
edge: a session made on the cut-off side for a removed administrator outlives the join until it expires, and is of no use
unless that name is made again meanwhile.

## Order

1. The contract's changes above, tests first, on `memory://` and `redis://`.
2. The port and its fake; the driver over the fake; the shared datastore tests run against it, then the split tests.
   The same for the event system.
3. The adapter, once Dagda's version with the second contract is released.
4. Founding: `athenasip --found`, the Docker quickstart running it before the first administrator, the package only
   printing it.
   Written, not compiled: `cli::found` over the port `cli::Founder` (`src/cli_found.h`): exit 0 founded, 3 founded
   already, 1 otherwise. The adapter is `Operator::found_here`. The flag is added with it, not before. The
   command reaches a node that is running and waiting over that node's own loopback listener, proving itself by the
   node's key (draft 4g, section 5), so it must run as a user who can read that key. Put to Dannan: that the library
   carries the asking half, for our own command to use, and that the route is always on loopback, its port read from the
   state directory. Hosts may register acts of their own on it (the maintainer, 2026-12-26, relayed). `--add-user` and
   `--reset-password` will need that: a second process cannot open the store of a node that is running.
5. node-b and node-c, each on the maintainer's yes. A new store beside Redis; Redis is not touched, so going back is
   the old configuration. No tool copies records from Redis yet.
