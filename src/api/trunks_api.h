//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/json.hpp>
#include <memory>
#include <string>

#include "api/router.h"
#include "datastores/datastore.h"
#include "events/event_system.h"
#include "loggers/logger.h"
#include "plugins/plugin.h"
#include "trunk_registrar.h"
#include "types/realm.h"
#include "types/trunk.h"

namespace athenasip::api {

// /api/v1/trunks: the carriers and PBXs calls leave by and arrive from (types/trunk.h). manage-trunks for all of
// it. A trunk's password is written and never read back, as a subscriber's is.
//
// /api/v1/focuses: the trunks that are conference focuses (RFC 4579, docs/design/conferencing.md, decision 1), read
// only. The same records, with the focus attribute's prefix and realms beside the trunk's fields; a focus is made,
// changed and removed as a trunk.
class TrunksAPI : public std::enable_shared_from_this<TrunksAPI> {
 public:
  TrunksAPI(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<datastores::Datastore> datastore, plugins::Executor executor);

  void register_routes(Router& router);

  // Where a trunk created, changed or deleted is announced (trunks/changed), so every node's registrar reads
  // the trunks at once. Without it they wait for their next scan.
  void events_register(std::shared_ptr<events::EventSystem> events) { _events = std::move(events); }

  // A trunk as the API shows it: everything but the password, and whether one is set, and its registration as
  // the node holding it last recorded it (the datastore's trunk_status_get), null when it registers nowhere or no
  // node has said yet.
  static boost::json::object to_json(const types::Trunk& trunk, const std::optional<boost::json::object>& status);

  // A trunk's focus as the API shows it: the trunk as above, with its focus's prefix and realms (/api/v1/focuses
  // adds kind trunk).
  static boost::json::object to_json(const types::Trunk& trunk, const types::TrunkFocus& focus, const std::optional<boost::json::object>& status);

  // A realm's own focus, the node itself (docs/design/conferencing.md, "The node is the focus"): kind local, the
  // realm's name, its conference prefix, and the realm as the one it serves.
  static boost::json::object local_focus(const types::Realm& realm);

  // Applies a request body to a trunk: on a create every field, on an update only those given. Empty when it
  // applied, else what is wrong, for a 400.
  static std::string apply(const boost::json::object& body, types::Trunk& trunk, bool creating);

 private:
  // Every trunk, or with focuses only the trunks that are focuses, each as it is shown, then the realms' own.
  void _list(RouteContext context, bool focuses);
  void _create(RouteContext context);
  void _get(RouteContext context);
  void _update(RouteContext context);
  void _delete(RouteContext context);
  void _focus_get(RouteContext context);
  void _local_focus_get(RouteContext context, const std::string& name);
  void _announce(const std::string& name);

  // Reads the trunk's status and answers with the trunk as the API shows it, as a focus when focus is set.
  void _shown(std::shared_ptr<types::Trunk> trunk, std::function<void(boost::json::object)> then, bool focus = false);

  std::shared_ptr<loggers::Logger> _logger;
  std::shared_ptr<datastores::Datastore> _datastore;
  plugins::Executor _executor;
  std::shared_ptr<events::EventSystem> _events;
};

}  // namespace athenasip::api
