//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "../call.h"
#include "../loggers/logger.h"
#include "../media/reoffers.h"
#include "../plugins/plugin.h"
#include "../plugins/plugin_registry.h"
#include "../types/location.h"
#include "../types/presence_record.h"
#include "../types/realm.h"
#include "../types/room.h"
#include "../types/session.h"
#include "../types/sip_identity.h"
#include "../types/sip_uri.h"
#include "../types/subscriber.h"
#include "../types/trunk.h"
#include "../types/url.h"
#include "../types/user.h"

namespace athenasip::datastores {

// Every operation completes through a handler that runs on the executor the caller passed
// in. Core runs on one strand and a datastore is a network round trip, so nothing here
// may block.
//
// A read that finds nothing succeeds with an empty value: "no such subscriber" (404) and
// "the datastore is unreachable" (500) are different answers.
class Datastore : public plugins::Plugin {
 public:
  ~Datastore() override = default;

  std::string kind() const final { return plugins::kinds::datastore; }

  // connect() is a round trip and async; close() is synchronous and safe to call twice.
  virtual void connect(plugins::Executor on, plugins::StatusHandler handler) = 0;
  virtual void close() = 0;
  virtual bool is_connected() const = 0;

 protected:
  // The answer for an operation a driver does not implement: a failure naming it.
  void _unsupported(plugins::Executor on, plugins::StatusHandler handler, const std::string& operation) {
    _complete(std::move(on), std::move(handler), plugins::Status::failure(name() + " does not support " + operation));
  }

  template <typename T>
  void _unsupported(plugins::Executor on, plugins::Handler<T> handler, const std::string& operation) {
    _complete(std::move(on), std::move(handler), plugins::Result<T>::failure(name() + " does not support " + operation));
  }

 public:
  // Realms. create and update are separate so the API can answer 409 rather than overwrite.
  virtual void realm_get_by_name(plugins::Executor on, std::string realm_name, plugins::Handler<std::shared_ptr<types::Realm>> handler) = 0;
  virtual void realm_create(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) = 0;
  virtual void realm_update(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) = 0;

  // Deletes the realm with every subscriber in it and their bindings. Fails, and keeps the
  // realm, if any of that could not be done.
  virtual void realm_delete(plugins::Executor on, std::string realm_name, plugins::StatusHandler handler) = 0;
  virtual void realm_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Realm>>> handler) = 0;

  // Users and their sessions: who may use the API, as distinct from the subscribers
  // registered on a realm (docs/authentication.md). Optional: the defaults answer
  // "unsupported", and a deployment that wants admin logins needs a driver that implements
  // them.
  virtual void user_get(plugins::Executor on, std::string /*username*/, plugins::Handler<std::shared_ptr<types::User>> handler) {
    _unsupported<std::shared_ptr<types::User>>(std::move(on), std::move(handler), "user_get");
  }

  virtual void user_create(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) {
    (void)user;
    _unsupported(std::move(on), std::move(handler), "user_create");
  }

  virtual void user_update(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) {
    (void)user;
    _unsupported(std::move(on), std::move(handler), "user_update");
  }

  virtual void user_delete(plugins::Executor on, std::string username, plugins::StatusHandler handler) {
    (void)username;
    _unsupported(std::move(on), std::move(handler), "user_delete");
  }

  virtual void user_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::User>>> handler) {
    _unsupported<std::vector<std::shared_ptr<types::User>>>(std::move(on), std::move(handler), "user_list");
  }

  // A session is stored under the hash of its token, never the token; the caller hashes.
  virtual void session_create(plugins::Executor on, types::Session session, plugins::StatusHandler handler) {
    (void)session;
    _unsupported(std::move(on), std::move(handler), "session_create");
  }

  virtual void session_get(plugins::Executor on, std::string token_hash, plugins::Handler<std::shared_ptr<types::Session>> handler) {
    (void)token_hash;
    _unsupported<std::shared_ptr<types::Session>>(std::move(on), std::move(handler), "session_get");
  }

  // Succeeds whether or not the hash was held, unlike the realm and subscriber deletes, so
  // that a logout cannot be used to probe whether a token is real. Failure means the store
  // could not do it and the session may still be live.
  virtual void session_delete(plugins::Executor on, std::string token_hash, plugins::StatusHandler handler) {
    (void)token_hash;
    _unsupported(std::move(on), std::move(handler), "session_delete");
  }

  // Deletes every session a user holds, so disabling or deleting a user takes effect at once.
  virtual void session_delete_for_user(plugins::Executor on, std::string username, plugins::StatusHandler handler) {
    (void)username;
    _unsupported(std::move(on), std::move(handler), "session_delete_for_user");
  }

  // Trunks (types/trunk.h), by name without regard to case. Optional, as users are. create fails if the trunk
  // exists and update if it does not, so the API can answer 409 or 404.
  virtual void trunk_get(plugins::Executor on, std::string name, plugins::Handler<std::shared_ptr<types::Trunk>> handler) {
    (void)name;
    _unsupported<std::shared_ptr<types::Trunk>>(std::move(on), std::move(handler), "trunk_get");
  }

  virtual void trunk_create(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) {
    (void)trunk;
    _unsupported(std::move(on), std::move(handler), "trunk_create");
  }

  virtual void trunk_update(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) {
    (void)trunk;
    _unsupported(std::move(on), std::move(handler), "trunk_update");
  }

  virtual void trunk_delete(plugins::Executor on, std::string name, plugins::StatusHandler handler) {
    (void)name;
    _unsupported(std::move(on), std::move(handler), "trunk_delete");
  }

  virtual void trunk_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Trunk>>> handler) {
    _unsupported<std::vector<std::shared_ptr<types::Trunk>>>(std::move(on), std::move(handler), "trunk_list");
  }

  // The callees that refused the media profile they were first offered and took the other (media::Reoffer): one
  // record per subscriber and refused profile, its count raised and its time moved on each report, kept for a
  // while (thirty days is the measure) so an operator on any node sees which subscribers want a media_profile set.
  // Optional; a node without it keeps none.
  virtual void reoffer_record(plugins::Executor on, std::string subscriber, media::Profile rejected, std::optional<media::Profile> took,
                              plugins::StatusHandler handler) {
    (void)subscriber;
    (void)rejected;
    (void)took;
    _unsupported(std::move(on), std::move(handler), "reoffer_record");
  }

  // Most recent first.
  virtual void reoffer_list(plugins::Executor on, plugins::Handler<std::vector<media::Reoffer>> handler) {
    _unsupported<std::vector<media::Reoffer>>(std::move(on), std::move(handler), "reoffer_list");
  }

  // What the node registering a trunk last reported of it: {node, state, detail, expires_at, at}, written by the
  // holder of the trunk's lease and read by the API on any node. One record per trunk, replaced whole; gone with
  // the trunk. Optional, as trunks are.
  virtual void trunk_status_set(plugins::Executor on, std::string name, boost::json::object status, plugins::StatusHandler handler) {
    (void)name;
    (void)status;
    _unsupported(std::move(on), std::move(handler), "trunk_status_set");
  }

  virtual void trunk_status_get(plugins::Executor on, std::string name, plugins::Handler<std::optional<boost::json::object>> handler) {
    (void)name;
    _unsupported<std::optional<boost::json::object>>(std::move(on), std::move(handler), "trunk_status_get");
  }

  // A named lease, held by one holder at a time until it lapses: how one node of a cluster takes a job, such as
  // registering to a trunk. Answers whether `holder` holds it now; a holder that already did has it renewed for
  // `seconds`. Optional; a node without it does the job itself.
  virtual void lease(plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds, plugins::Handler<bool> handler) {
    (void)name;
    (void)holder;
    (void)seconds;
    _unsupported<bool>(std::move(on), std::move(handler), "lease");
  }

  // `lease` with its epoch (docs/design/conferencing.md, "The node is the focus"): the epoch `holder` holds the lease
  // under, or none when another holds it. The epoch starts at 1 and is raised whenever the lease passes to a holder
  // that did not hold it live, the same one again after a lapse included, and never goes back, a lapse included; a
  // renewal keeps it. Optional.
  virtual void lease_epoch(plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds,
                           plugins::Handler<std::optional<std::uint64_t>> handler) {
    (void)name;
    (void)holder;
    (void)seconds;
    _unsupported<std::optional<std::uint64_t>>(std::move(on), std::move(handler), "lease_epoch");
  }

  // Conference rooms and their members (docs/design/conferencing.md). Optional; a store without them serves no rooms.
  //
  // A room, or null when there is none.
  virtual void room_get(plugins::Executor on, std::string realm, std::string name, plugins::Handler<std::shared_ptr<types::Room>> handler) {
    (void)realm;
    (void)name;
    _unsupported<std::shared_ptr<types::Room>>(std::move(on), std::move(handler), "room_get");
  }

  // Writes a room if the stored one is still at `room.version` (0: none stored), and answers the version written, one
  // more; none when another write came between, and the caller reads the room again.
  virtual void room_put(plugins::Executor on, types::Room room, plugins::Handler<std::optional<std::uint64_t>> handler) {
    (void)room;
    _unsupported<std::optional<std::uint64_t>>(std::move(on), std::move(handler), "room_put");
  }

  // Removes a room and every member of it.
  virtual void room_delete(plugins::Executor on, std::string realm, std::string name, plugins::StatusHandler handler) {
    (void)realm;
    (void)name;
    _unsupported(std::move(on), std::move(handler), "room_delete");
  }

  // Writes a member, adding or replacing it by its id. Refused when its room is not stored, or when it was written
  // under an epoch below the room's: a holder that has lost the room changes nothing in it.
  virtual void member_put(plugins::Executor on, types::Member member, plugins::StatusHandler handler) {
    (void)member;
    _unsupported(std::move(on), std::move(handler), "member_put");
  }

  // Removes a member; one that is not there is not an error.
  virtual void member_delete(plugins::Executor on, std::string realm, std::string room, std::string id, plugins::StatusHandler handler) {
    (void)realm;
    (void)room;
    (void)id;
    _unsupported(std::move(on), std::move(handler), "member_delete");
  }

  // A room's members, in the order they joined (`joined_at`, then `id`); none for a room not stored.
  virtual void member_list(plugins::Executor on, std::string realm, std::string room, plugins::Handler<std::vector<types::Member>> handler) {
    (void)realm;
    (void)room;
    _unsupported<std::vector<types::Member>>(std::move(on), std::move(handler), "member_list");
  }

  // A named counter the cluster shares, for a script's limits: adds `delta`, which may be negative, and answers the
  // new value. With `seconds`, the counter lapses that long after it was made, so it counts within a window; 0
  // keeps it until it is changed back to nothing. Optional.
  virtual void counter_add(plugins::Executor on, std::string name, std::int64_t delta, std::uint32_t seconds, plugins::Handler<std::int64_t> handler) {
    (void)name;
    (void)delta;
    (void)seconds;
    _unsupported<std::int64_t>(std::move(on), std::move(handler), "counter_add");
  }

  // A counter's value: 0 for one never made, or lapsed.
  virtual void counter_get(plugins::Executor on, std::string name, plugins::Handler<std::int64_t> handler) {
    (void)name;
    _unsupported<std::int64_t>(std::move(on), std::move(handler), "counter_get");
  }

  // Subscribers.
  virtual void subscriber_get(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity,
                              plugins::Handler<std::shared_ptr<types::Subscriber>> handler) = 0;
  virtual void subscriber_create(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) = 0;
  virtual void subscriber_update(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) = 0;
  virtual void subscriber_delete(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity, plugins::StatusHandler handler) = 0;
  virtual void subscriber_list(plugins::Executor on, std::string realm_name, plugins::Handler<std::vector<std::shared_ptr<types::Subscriber>>> handler) = 0;

  // Registrations (RFC 3261 section 10 bindings). The binding carries the RFC 3327 Path,
  // the flow it was learned over (RFC 5626) and the node holding that flow. The store fills
  // registered_at and expires_at from expires_seconds, the lifetime the registrar granted.
  virtual void subscriber_register(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, types::Location binding, std::uint32_t expires_seconds,
                                   plugins::StatusHandler handler) = 0;
  virtual void subscriber_unregister(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                     plugins::StatusHandler handler) = 0;

  // The flow a binding was made on is gone (RFC 5626 section 7): removes the binding of `contact` only while it still
  // names `node_id` and `flow_id`, in one step, so one written since on another flow or node stays. Answers whether it
  // removed one. Optional; a node without it leaves the binding to expire.
  virtual void location_remove_on_flow(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                       std::string node_id, std::string flow_id, plugins::Handler<bool> handler) {
    (void)subscriber;
    (void)contact;
    (void)node_id;
    (void)flow_id;
    _unsupported<bool>(std::move(on), std::move(handler), "location_remove_on_flow");
  }

  // Every unexpired binding for a subscriber (RFC 3261 16.5 needs them all).
  virtual void location_list(plugins::Executor on, std::uint64_t subscriber_id, plugins::Handler<std::vector<types::Location>> handler) = 0;

  // Calls.
  virtual void call_create(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) = 0;
  virtual void call_update(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) = 0;
  virtual void call_get(plugins::Executor on, std::string id, plugins::Handler<std::shared_ptr<Call>> handler) = 0;
  virtual void call_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) = 0;

  // Every call not yet closed with a participant whose `subscriber` is this address of record, at either end: what
  // the dialog package (RFC 4235) reports for it. A closed call is not returned, though its record is kept.
  // Optional, with presence (below).
  virtual void call_list_for_subscriber(plugins::Executor on, std::string aor, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) {
    (void)aor;
    _unsupported<std::vector<std::shared_ptr<Call>>>(std::move(on), std::move(handler), "call_list_for_subscriber");
  }

  // Presence (docs/design/presence.md): subscriptions and publications, each with a lifetime the store enforces.
  // Optional as a set: a driver that implements them says so here, and a node on a driver that does not has
  // presence off and proxies SUBSCRIBE and PUBLISH as before.
  virtual bool supports_presence() const { return false; }

  // Writes the record whole, replacing any of the same kind and ID, for `seconds` from now; the store fills
  // `expires_at`. A record with no ID, no presentity or no lifetime is refused. A record whose holder changed is
  // listed under the new holder only.
  virtual void presence_put(plugins::Executor on, types::PresenceRecord record, std::uint32_t seconds, plugins::StatusHandler handler) {
    (void)record;
    (void)seconds;
    _unsupported(std::move(on), std::move(handler), "presence_put");
  }

  // The record, or none if it is not there or has lapsed.
  virtual void presence_get(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id,
                            plugins::Handler<std::optional<types::PresenceRecord>> handler) {
    (void)kind;
    (void)id;
    _unsupported<std::optional<types::PresenceRecord>>(std::move(on), std::move(handler), "presence_get");
  }

  // Every unlapsed record of this kind for this presentity.
  virtual void presence_list(plugins::Executor on, std::string aor, types::PresenceRecord::Kind kind,
                             plugins::Handler<std::vector<types::PresenceRecord>> handler) {
    (void)aor;
    (void)kind;
    _unsupported<std::vector<types::PresenceRecord>>(std::move(on), std::move(handler), "presence_list");
  }

  // Succeeds whether or not the record was there: an unsubscribe and an expiry may both remove it.
  virtual void presence_delete(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id, plugins::StatusHandler handler) {
    (void)kind;
    (void)id;
    _unsupported(std::move(on), std::move(handler), "presence_delete");
  }

  // Every unlapsed record this node holds: the subscriptions to resume on restart, or to take over from a dead node.
  virtual void presence_list_node(plugins::Executor on, std::string node_id, plugins::Handler<std::vector<types::PresenceRecord>> handler) {
    (void)node_id;
    _unsupported<std::vector<types::PresenceRecord>>(std::move(on), std::move(handler), "presence_list_node");
  }

  // Typed access to the PluginRegistry for datastores.
  template <typename T, typename = std::enable_if_t<std::is_base_of_v<Datastore, T>>>
  static void register_driver(std::shared_ptr<loggers::Logger> logger, std::string scheme) {
    plugins::PluginRegistry::instance().add<T>(std::move(logger), plugins::kinds::datastore, std::move(scheme));
  }

  static std::shared_ptr<Datastore> create_driver(std::shared_ptr<loggers::Logger> logger, const std::string& url_string) {
    return plugins::PluginRegistry::instance().create_as<Datastore>(std::move(logger), plugins::kinds::datastore, url_string);
  }
};

}  // namespace athenasip::datastores
