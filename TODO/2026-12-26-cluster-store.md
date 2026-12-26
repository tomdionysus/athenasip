# AthenaSIP on the cluster design (draft 4f)

2026-12-26. How our records, leases and events go onto Dannan and Dagda as the cluster design has them
(`../dannan/build/cluster-design-draft4f-2026-12-26.md`; section numbers below are its own). Nothing here is built.
Shapes and rates are in `2026-11-23-dagda-requirements.md`. Where that file differs (a log for calls, a lease both
sides of a split can take), this one stands.

## Domain and spaces

One domain, `athenasip`, made when the cluster is founded. We store no objects and plan no change over several keys
or several sets, so nothing here waits on 4.7's several-keys rule.

| Space | Kind | Keys | Notes |
|---|---|---|---|
| `realms` | merged, later write wins | `<realm>/<item>` | One realm made on both sides of a split merges as one, item by item (3.3 to 3.7) |
| `subscribers` | merged | `s/<id>`, and `n/<address of record>/<id>` for the name | Random identity. Two subscribers made apart under one name keep both name keys, so neither is lost; the API reports the clash |
| `administrators` | merged | as subscribers | Must be creatable on a cut-off node |
| `sessions` | merged, expiring | `t/<token hash>`, `u/<administrator id>/<token hash>` | |
| `trunks` | merged | as subscribers | |
| `trunk_status` | merged | `<trunk id>` | Written by the lease's holder |
| `bindings` | merged, expiring | `<subscriber id>/<binding>` | Call-ID and CSeq are the node's own guard on REGISTER; so is node and flow when a connection closes |
| `calls` | merged | `o/<id>` open, `h/<ended>/<id>` ended, `s/<address of record>/<id>` | Record and index keys in one commit |
| `subscriptions` | merged, expiring | `<presentity>/<id>`, `n/<node>/<id>` | |
| `publications` | merged, with decided calls | `<presentity>/<entity>` | A first PUBLISH is merged; one with SIP-If-Match is decided, and is answered 412 with the reason in a header when no majority is there |
| `counters` | merged | `<name>/<node>` | Each node writes its own cell, a read sums them. How a window starts across nodes is open |
| `reoffers` | merged, expiring | `<subscriber id>/<profile>/<node>` | Own cell for each node |
| `leases` | decided | `trunk/<trunk id>` 90 s, `takeover/<node>` 60 s | Longest term 90 s |

## What our own contract must gain

`src/datastores/datastore.h`, every driver and the plugin contract's version:

- A failure carries a named reason, not only text: at least `not_founded`, `no_majority`, `arriving`, `lease_wait`
  (with the time left), `directory_recovering`, and "outcome not known", which is neither yes nor no.
- `lease` answers more than a bool: held (with its number and when it ends, counted from when the request was
  sent), held elsewhere, refused by name, or not known. Only "held" lets a node register a trunk.
- A conditional publication: replace this one only if its entity tag is still this one.
- Records found by a random identity, the name an attribute. Moving existing subscriber ids waits on the maintainer.
- The store's state, readable and told: a node not founded answers phones 503 and refuses `--add-user`, naming the
  command that founds.

`redis://` and `memory://` stay, and stay whole: they give the same answers where the case can arise in them.

Found by reading, not yet proved by a test: `src/trunk_registrar.cpp:185` registers the trunk when the lease request
fails, so a store that fails makes every node register at once. `src/notifier.cpp:540-629` answers a PUBLISH refresh with a
get, a put under the new tag and a delete of the old, so two refreshes of one tag can both succeed (RFC 3903 6 lets one).

The shape for step 1:

- `Reason` on `Status` and `Result` in `src/plugins/plugin.h`, `failed` when none is given, `unsupported` in place of
  searching the text for "does not support" (`src/trunk_registrar.cpp:165`).
- The trunk registrar registers when the lease is held, or when the store names itself as having no leases. When the
  answer is refused or not known, a node that held the lease carries on until that lease ends, counted from when its
  request was sent, then drops the trunk without unregistering.
- `presence_replace(old id, record, seconds)`, one step in each driver: false when the old publication is gone or
  has lapsed, which is a 412.

## The seam

`dagda://` is written over one port of ours, `ClusterStore`: merged commit, read and walk; decided change and strict
read; lease; states and events. One adapter speaks to Dagda and Dannan, one fake holds several nodes that a test can
cut apart and rejoin. The composition root makes the adapter. `dannan://`, the event system, has a port of its own over
Dannan's channels.

## Order

1. The contract's changes above, tests first, on `memory://` and `redis://`.
2. The port and its fake; the driver over the fake; the shared datastore tests run against it, then the split tests.
3. The adapter, once Dagda's version with the second contract is released.
4. Founding: `athenasip --found`, the Docker quickstart running it before the first administrator, the package only
   printing it.
5. node-b and node-c, each on the maintainer's yes. A new store beside Redis; Redis is not touched, so going back is
   the old configuration. No tool copies records from Redis yet.
