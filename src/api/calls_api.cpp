//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "calls_api.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include "../call.h"
#include "../core.h"
#include "../local_ua.h"
#include "../loggers/logger_scoped.h"
#include "../push/push_parameters.h"
#include "../qualifier.h"
#include "../types/user.h"
#include "../util.h"
#include "api_json.h"

namespace athenasip::api {

namespace {

// The room as the call records name it, from however the request spelt it (docs/design/conferencing.md, The
// room's name); a text that is no URI is matched as it is.
std::string room_of(const std::string& text) {
  const types::SIPUri uri(text);
  return uri.valid ? uri.canonical_address() : text;
}

boost::json::value profile_json(const std::optional<media::Profile>& profile) {
  if (!profile) return nullptr;

  switch (*profile) {
    case media::Profile::WebRtc:
      return "webrtc";
    case media::Profile::PlainRtp:
      return "plain-rtp";
    case media::Profile::SrtpSdes:
      return "srtp-sdes";
    case media::Profile::Mirror:
      break;
  }
  return nullptr;
}

// A profile as the behaviour settings name it, so a reported value can be set as is.
boost::json::value setting_json(const std::optional<media::Profile>& profile) {
  if (!profile) return nullptr;

  return media::setting_name(*profile);
}

boost::json::value time_json(std::time_t when) {
  if (when == 0) return nullptr;
  return boost::json::string(Util::to_iso8601(when));
}

// The HELP and TYPE lines of one Prometheus metric (text exposition format 0.0.4).
void metric(std::string& out, const std::string& name, const std::string& type, const std::string& help) {
  out += "# HELP " + name + " " + help + "\n";
  out += "# TYPE " + name + " " + type + "\n";
}

// A Prometheus label value: backslash, quote and line feed escaped.
std::string label(const std::string& value) {
  std::string out;
  for (const char c : value) {
    if (c == '\\' || c == '"') out += '\\';
    if (c == '\n') {
      out += "\\n";
      continue;
    }
    out += c;
  }
  return out;
}

}  // namespace

CallsAPI::CallsAPI(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<Core> core, plugins::Executor executor)
    : _logger(std::make_shared<loggers::LoggerScoped>("calls_api", std::move(logger))), _core(core), _executor(std::move(executor)) {}

void CallsAPI::register_routes(Router& router) {
  using types::roles::manage_cluster;
  using types::roles::view_cluster_status;
  auto self = shared_from_this();

  // Live state takes the status role, as registrations do.
  router.add(http::verb::get, "/api/v1/calls", {view_cluster_status}, [self](RouteContext c) { self->_list(std::move(c)); });
  router.add(http::verb::get, "/api/v1/calls/{call}", {view_cluster_status}, [self](RouteContext c) { self->_get(std::move(c)); });

  // Ending a call changes the cluster's state, so reading calls is not enough.
  router.add(http::verb::delete_, "/api/v1/calls/{call}", {manage_cluster}, [self](RouteContext c) { self->_hang_up(std::move(c)); });
  router.add(http::verb::get, "/api/v1/call-records", {view_cluster_status}, [self](RouteContext c) { self->_records(std::move(c)); });
  router.add(http::verb::get, "/api/v1/conferences", {view_cluster_status}, [self](RouteContext c) { self->_conferences(std::move(c)); });
  router.add(http::verb::get, "/api/v1/conferences/{uri}", {view_cluster_status}, [self](RouteContext c) { self->_conference(std::move(c)); });
  router.add(http::verb::delete_, "/api/v1/conferences/{uri}/calls/{call}", {manage_cluster}, [self](RouteContext c) { self->_leave(std::move(c)); });
  router.add(http::verb::get, "/api/v1/media", {view_cluster_status}, [self](RouteContext c) { self->_media(std::move(c)); });
  router.add(http::verb::get, "/api/v1/media/reoffers", {view_cluster_status}, [self](RouteContext c) { self->_reoffers(std::move(c)); });
  router.add(http::verb::get, "/api/v1/qualify", {view_cluster_status}, [self](RouteContext c) { self->_qualify(std::move(c)); });

  // This node's policy only: each node of a cluster reads its own scripts.
  router.add(http::verb::post, "/api/v1/policy/reload", {manage_cluster}, [self](RouteContext c) { self->_policy_reload(std::move(c)); });

  // Outside /api/v1, where Prometheus expects it, behind the same credential.
  router.add(http::verb::get, "/metrics", {view_cluster_status}, [self](RouteContext c) { self->_metrics(std::move(c)); });
}

void CallsAPI::_policy_reload(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  core->post([core, context]() mutable {
    const auto error = core->policy_reload();
    if (!error.empty()) {
      write_error(context.response, http::status::unprocessable_entity, "policy_not_reloaded", error);
      return context.done();
    }

    boost::json::object out;
    out["driver"] = core->policy()->describe();
    if (const auto fingerprint = core->policy()->fingerprint(); !fingerprint.empty()) out["fingerprint"] = fingerprint;
    write_json(context.response, http::status::ok, out);
    context.done();
  });
}

void CallsAPI::_list(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  auto self = shared_from_this();
  core->post([self, core, context]() mutable {
    self->_describe(core->call_list(), [context](boost::json::array calls) mutable {
      write_json(context.response, http::status::ok, calls);
      context.done();
    });
  });
}

// Ended calls, from the datastore, so every node of a cluster gives the same list: newest
// first, up to `limit`. Live calls are on /calls, on the node carrying them.
void CallsAPI::_records(RouteContext context) {
  auto core = _core.lock();
  if (!core || !core->datastore) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  std::size_t limit = 100;
  if (const auto asked = context.query.find("limit"); asked != context.query.end()) {
    try {
      limit = std::clamp<std::size_t>(std::stoul(asked->second), 1, 1000);
    } catch (const std::exception&) {
      write_error(context.response, http::status::bad_request, "invalid_request", "limit is a number from 1 to 1000");
      return context.done();
    }
  }

  core->datastore->call_list(_executor, [context, limit](plugins::Result<std::vector<std::shared_ptr<Call>>> found) mutable {
    if (!found.ok) {
      write_error(context.response, http::status::internal_server_error, "datastore_error", found.error);
      return context.done();
    }

    auto& calls = found.value;
    calls.erase(std::remove_if(calls.begin(), calls.end(), [](const std::shared_ptr<Call>& call) { return !call || call->state != Call::State::Closed; }),
                calls.end());
    std::sort(calls.begin(), calls.end(), [](const std::shared_ptr<Call>& a, const std::shared_ptr<Call>& b) { return a->ended_at > b->ended_at; });
    if (calls.size() > limit) calls.resize(limit);

    boost::json::array out;
    for (const auto& call : calls) out.push_back(_record_json(*call));

    write_json(context.response, http::status::ok, out);
    context.done();
  });
}

// Every room with anyone in it, as the call records say, wherever in the cluster each participant's call is: the
// room's URI, its focus trunk, and each participant with when they joined.
void CallsAPI::_rooms(RouteContext context, std::function<void(boost::json::array)> then) {
  auto core = _core.lock();
  if (!core || !core->datastore) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  core->datastore->call_list(_executor, [context, then = std::move(then)](plugins::Result<std::vector<std::shared_ptr<Call>>> found) mutable {
    if (!found.ok) {
      write_error(context.response, http::status::internal_server_error, "datastore_error", found.error);
      return context.done();
    }

    std::map<std::string, boost::json::object> rooms;
    for (const auto& call : found.value) {
      if (!call || !call->focus || call->state == Call::State::Closed) continue;
      const auto uri = call->focus->to_string();

      auto& room = rooms[uri];
      if (room.empty()) {
        room["uri"] = uri;
        room["focus"] = nullptr;
        room["participants"] = boost::json::array{};
      }

      for (const auto& participant : call->participants) {
        if (!participant.trunk.empty() && !participant.originator) {
          room["focus"] = participant.trunk;
          continue;
        }
        boost::json::object entry;
        entry["call"] = call->id;
        entry["identity"] = participant.identity && participant.identity->uri ? participant.identity->uri->to_string() : std::string();
        entry["subscriber"] = participant.subscriber.empty() ? boost::json::value(nullptr) : boost::json::value(participant.subscriber);
        entry["state"] = Call::state_to_string(call->state);
        entry["joined_at"] = time_json(call->answered_at != 0 ? call->answered_at : call->created_at);
        entry["node"] = participant.node_id;
        room["participants"].as_array().push_back(std::move(entry));
      }
    }

    boost::json::array out;
    for (auto& [uri, room] : rooms) out.push_back(std::move(room));
    then(std::move(out));
  });
}

void CallsAPI::_leave(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  const auto room = room_of(context.parameter("uri"));
  const auto id = context.parameter("call");
  auto self = shared_from_this();

  core->post([self, core, context, room, id]() mutable {
    auto call = core->call_get(id);
    const bool in_room = call && call->focus && call->focus->to_string() == room;
    const bool sent = in_room && core->local_ua()->hang_up(id, "removed from " + room + " over the admin API");

    boost::asio::post(self->_executor, [context, room, id, in_room, sent]() mutable {
      if (!in_room) {
        write_error(context.response, http::status::not_found, "not_found", "no live call with that Call-ID in " + room);
      } else if (!sent) {
        write_error(context.response, http::status::conflict, "not_answered", "the focus has not answered; the caller ends it with a CANCEL");
      } else {
        write_json(context.response, http::status::accepted, boost::json::object{{"id", id}, {"conference", room}});
      }
      context.done();
    });
  });
}

void CallsAPI::_conferences(RouteContext context) {
  _rooms(context, [context](boost::json::array rooms) mutable {
    write_json(context.response, http::status::ok, rooms);
    context.done();
  });
}


void CallsAPI::_conference(RouteContext context) {
  const auto wanted = room_of(context.parameter("uri"));
  _rooms(context, [context, wanted](boost::json::array rooms) mutable {
    for (auto& room : rooms) {
      if (room.as_object().at("uri").as_string() == wanted) {
        write_json(context.response, http::status::ok, room.as_object());
        return context.done();
      }
    }
    write_error(context.response, http::status::not_found, "not_found", "nobody is in " + wanted);
    context.done();
  });
}

// One call record: who called whom, when, for how long, through which nodes and engine.
boost::json::object CallsAPI::_record_json(const Call& call) {
  boost::json::object out;
  out["id"] = call.id;
  out["created_at"] = time_json(call.created_at);
  out["answered_at"] = time_json(call.answered_at);
  out["ended_at"] = time_json(call.ended_at);

  // Seconds in conversation; zero for a call nobody answered.
  out["duration"] = call.answered_at != 0 && call.ended_at >= call.answered_at ? static_cast<std::int64_t>(call.ended_at - call.answered_at) : 0;

  out["caller"] = nullptr;
  out["callee"] = nullptr;
  out["caller_trunk"] = nullptr;
  out["callee_trunk"] = nullptr;

  // The nodes that carried it, the caller's first, each once.
  boost::json::array nodes;
  const auto add_node = [&nodes](const std::string& id) {
    if (id.empty()) return;
    for (const auto& seen : nodes) {
      if (seen.as_string() == id) return;
    }
    nodes.push_back(boost::json::string(id));
  };

  add_node(call.node);
  for (const auto& participant : call.participants) {
    const auto uri = participant.identity && participant.identity->uri ? participant.identity->uri->to_string() : std::string();
    out[participant.originator ? "caller" : "callee"] = uri;
    if (!participant.trunk.empty()) out[participant.originator ? "caller_trunk" : "callee_trunk"] = participant.trunk;
    add_node(participant.node_id);
  }
  out["nodes"] = std::move(nodes);

  out["media_engine"] = call.media_engine.empty() ? boost::json::value(nullptr) : boost::json::value(call.media_engine);
  return out;
}

void CallsAPI::_get(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  // The router percent-decodes after splitting the path, so a Call-ID containing "/"
  // (RFC 3261 25.1) arrives whole.
  const auto id = context.parameter("call");
  auto self = shared_from_this();

  core->post([self, core, context, id]() mutable {
    auto call = core->call_get(id);

    if (!call) {
      return boost::asio::post(self->_executor, [context]() mutable {
        write_error(context.response, http::status::not_found, "not_found", "no live call with that Call-ID");
        context.done();
      });
    }

    self->_describe({call}, [context](boost::json::array calls) mutable {
      write_json(context.response, http::status::ok, calls.empty() ? boost::json::value(nullptr) : calls[0]);
      context.done();
    });
  });
}

// The node sends each end of the call a BYE (LocalUA). 202: they are on their way, and the
// call ends as the ends answer.
void CallsAPI::_hang_up(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  const auto id = context.parameter("call");
  auto self = shared_from_this();

  core->post([self, core, context, id]() mutable {
    const bool live = core->call_get(id) != nullptr;
    const bool sent = live && core->local_ua()->hang_up(id, "ended over the admin API");

    boost::asio::post(self->_executor, [context, id, live, sent]() mutable {
      if (!live) {
        write_error(context.response, http::status::not_found, "not_found", "no live call with that Call-ID");
      } else if (!sent) {
        write_error(context.response, http::status::conflict, "not_answered", "the call has not been answered; the caller ends it with a CANCEL");
      } else {
        write_json(context.response, http::status::accepted, boost::json::object{{"id", id}});
      }
      context.done();
    });
  });
}

void CallsAPI::_describe(std::vector<std::shared_ptr<Call>> calls, std::function<void(boost::json::array)> then) {
  auto core = _core.lock();

  // The engine answers on the executor in any order; `then` runs once every call has its
  // media.
  struct Gather {
    std::mutex mutex;
    boost::json::array calls;
    std::size_t waiting = 0;
    std::function<void(boost::json::array)> then;
  };

  auto gather = std::make_shared<Gather>();
  gather->then = std::move(then);

  // A Call is written on the strand, so it is read there.
  for (const auto& call : calls) gather->calls.push_back(_call_json(*call));

  auto engine = core ? core->media : nullptr;
  const auto engine_name = engine ? engine->name() : std::string();

  std::vector<std::size_t> anchored;
  for (std::size_t i = 0; i < calls.size(); ++i) {
    if (engine && calls[i]->media_policy.anchor) anchored.push_back(i);
  }

  if (anchored.empty()) {
    return boost::asio::post(_executor, [gather]() { gather->then(std::move(gather->calls)); });
  }

  gather->waiting = anchored.size();

  for (const auto index : anchored) {
    engine->query(_executor, calls[index], [gather, index, engine_name](plugins::Result<std::string> document) {
      std::lock_guard lock(gather->mutex);

      gather->calls[index].as_object()["media"] = _media_json(document.ok ? document.value : std::string("{}"), engine_name);
      if (--gather->waiting == 0) gather->then(std::move(gather->calls));
    });
  }
}

boost::json::object CallsAPI::_call_json(const Call& call) {
  boost::json::object out;
  out["id"] = call.id;
  out["state"] = Call::state_to_string(call.state);
  out["created_at"] = time_json(call.created_at);
  out["answered_at"] = time_json(call.answered_at);

  // The conference this call is a leg of, when its callee is a room's focus (RFC 4579); null for a call between two.
  out["focus"] = call.focus ? boost::json::value(call.focus->to_string()) : boost::json::value(nullptr);

  boost::json::array participants;
  for (const auto& participant : call.participants) {
    boost::json::object entry;
    entry["identity"] = participant.identity && participant.identity->uri ? participant.identity->uri->to_string() : std::string();
    entry["originator"] = participant.originator;
    entry["profile"] = profile_json(participant.profile);
    entry["dtmf"] = participant.dtmf ? boost::json::value(types::MediaPolicy::to_string(*participant.dtmf)) : boost::json::value(nullptr);
    if (participant.trunk.empty()) {
      entry["trunk"] = nullptr;
    } else {
      entry["trunk"] = participant.trunk;
    }
    participants.push_back(std::move(entry));
  }
  out["participants"] = std::move(participants);

  // Null unless the engine anchors the call and describes its media.
  out["media"] = nullptr;
  return out;
}

// The engine's query document, cut down to what the API promises. Counts pass through as
// given, so a direction the engine did not report is absent rather than zero.
// "participant" is null: a relay knows a leg by its packets' source address, which behind
// NAT matches no participant.
boost::json::value CallsAPI::_media_json(const std::string& document, const std::string& engine) {
  boost::json::object out;
  out["engine"] = engine;
  out["idle_seconds"] = nullptr;
  out["legs"] = boost::json::array();

  boost::system::error_code ec;
  const auto parsed = boost::json::parse(document, ec);
  if (ec || !parsed.is_object()) return out;

  const auto& from = parsed.as_object();

  if (const auto* idle = from.if_contains("idle_seconds"); idle && idle->is_int64()) out["idle_seconds"] = idle->as_int64();

  if (const auto* legs = from.if_contains("legs"); legs && legs->is_array()) {
    boost::json::array copied;
    for (const auto& leg : legs->as_array()) {
      if (!leg.is_object()) continue;

      boost::json::object entry;
      entry["participant"] = nullptr;
      for (const auto* key : {"packets_in", "bytes_in", "packets_out", "bytes_out"}) {
        if (const auto* value = leg.as_object().if_contains(key); value && value->is_int64()) entry[key] = value->as_int64();
      }
      copied.push_back(std::move(entry));
    }
    out["legs"] = std::move(copied);
  }

  return out;
}

void CallsAPI::_media(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  auto self = shared_from_this();
  core->post([self, core, context]() mutable {
    boost::json::object out;
    auto engine = core->media;

    // The engine's name and capabilities, never its URL, which may carry credentials.
    out["engine"] = engine ? boost::json::value(engine->name()) : boost::json::value(nullptr);
    out["connected"] = engine && engine->is_connected();

    boost::json::array capabilities;
    if (engine) {
      const auto can = engine->capabilities();
      if (can.bridge) capabilities.push_back("bridge");
      if (can.conference) capabilities.push_back("conference");
      if (can.record) capabilities.push_back("record");
      if (can.transcode) capabilities.push_back("transcode");
      if (can.dtmf) capabilities.push_back("dtmf");
    }
    out["capabilities"] = std::move(capabilities);

    boost::asio::post(self->_executor, [context, out = std::move(out)]() mutable {
      write_json(context.response, http::status::ok, out);
      context.done();
    });
  });
}

// The subscribers this node re-offered another profile to after a 488, and the outcome.
// suggested_media_profile is advice for the operator; nothing sets it.
void CallsAPI::_reoffers(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  auto self = shared_from_this();
  core->datastore->reoffer_list(_executor, [self, context](plugins::Result<std::vector<media::Reoffer>> found) mutable {
    // A store that keeps none has none to list.
    if (!found.ok && found.error.find("does not support") == std::string::npos) {
      write_error(context.response, http::status::internal_server_error, "datastore_error", found.error);
      return context.done();
    }

    boost::json::array out;
    for (const auto& reoffer : found.value) {
      boost::json::object entry;
      entry["subscriber"] = reoffer.subscriber;
      entry["rejected"] = setting_json(reoffer.rejected);
      entry["took"] = setting_json(reoffer.took);
      entry["count"] = reoffer.count;
      entry["last_at"] = time_json(reoffer.last_at);
      entry["suggested_media_profile"] = setting_json(reoffer.took);
      out.push_back(std::move(entry));
    }

    write_json(context.response, http::status::ok, out);
    context.done();
  });
}

// The registered clients this node probes with OPTIONS, and what each answered. Per node:
// only the node holding a client's flow can probe it.
void CallsAPI::_qualify(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  auto self = shared_from_this();
  core->post([self, core, context]() mutable {
    boost::json::array out;

    for (const auto& probe : core->qualifier()->list()) {
      boost::json::object entry;
      entry["subscriber"] = probe.aor;
      entry["contact"] = probe.contact ? boost::json::value(push::without_push_parameters(*probe.contact).to_string()) : boost::json::value(nullptr);
      entry["interval"] = probe.interval;
      entry["answered_at"] = time_json(probe.answered_at);
      entry["unanswered"] = probe.unanswered;
      entry["said_media_profile"] = setting_json(probe.said);
      out.push_back(std::move(entry));
    }

    boost::asio::post(self->_executor, [context, out = std::move(out)]() mutable {
      write_json(context.response, http::status::ok, out);
      context.done();
    });
  });
}

void CallsAPI::_metrics(RouteContext context) {
  auto core = _core.lock();
  if (!core) {
    write_error(context.response, http::status::service_unavailable, "unavailable", "the node is shutting down");
    return context.done();
  }

  auto self = shared_from_this();
  core->post([self, core, context]() mutable {
    std::string body;

    metric(body, "athenasip_calls_active", "gauge", "Calls this node is carrying.");
    body += "athenasip_calls_active " + std::to_string(core->call_count()) + "\n";

    metric(body, "athenasip_dialogs_active", "gauge", "Dialogs this node is on the path of.");
    body += "athenasip_dialogs_active " + std::to_string(core->dialogs()->size()) + "\n";

    metric(body, "athenasip_channels_open", "gauge", "Transport flows this node holds, by transport.");
    for (const auto& [transport, count] : core->channel_counts()) {
      body += "athenasip_channels_open{transport=\"" + transport + "\"} " + std::to_string(count) + "\n";
    }

    metric(body, "athenasip_transactions_active", "gauge", "SIP transactions in progress.");
    body += "athenasip_transactions_active " + std::to_string(core->transaction_count()) + "\n";

    // Per trunk: the calls on it now, whether this node holds its registration, and how its branches ended.
    std::map<std::string, std::size_t> on_trunk;
    for (const auto& call : core->call_list()) {
      std::set<std::string> trunks;
      for (const auto& participant : call->participants) {
        if (!participant.trunk.empty()) trunks.insert(participant.trunk);
      }
      for (const auto& trunk : trunks) on_trunk[trunk]++;
    }
    if (!on_trunk.empty()) {
      metric(body, "athenasip_trunk_calls_active", "gauge", "Calls this node is carrying over each trunk.");
      for (const auto& [trunk, count] : on_trunk) body += "athenasip_trunk_calls_active{trunk=\"" + label(trunk) + "\"} " + std::to_string(count) + "\n";
    }

    if (const auto statuses = core->trunk_registrar()->statuses(); !statuses.empty()) {
      metric(body, "athenasip_trunk_registered", "gauge", "1 when this node holds a trunk's registration and the carrier granted it.");
      for (const auto& [trunk, status] : statuses) {
        body += "athenasip_trunk_registered{trunk=\"" + label(trunk) + "\"} " + (status.state == "registered" ? "1" : "0") + "\n";
      }
    }

    if (!core->trunk_responses().empty()) {
      metric(body, "athenasip_trunk_responses_total", "counter", "Final responses to branches sent out by each trunk, by code.");
      for (const auto& [key, count] : core->trunk_responses()) {
        body +=
            "athenasip_trunk_responses_total{trunk=\"" + label(key.first) + "\",code=\"" + std::to_string(key.second) + "\"} " + std::to_string(count) + "\n";
      }
    }

    // Omitted for an engine that cannot count, rather than reported as zero.
    if (core->media) {
      if (const auto relayed = core->media->packets_relayed()) {
        metric(body, "athenasip_media_packets_relayed_total", "counter", "Media packets the engine has sent on since it started.");
        body += "athenasip_media_packets_relayed_total " + std::to_string(*relayed) + "\n";
      }
    }

    boost::asio::post(self->_executor, [context, body = std::move(body)]() mutable {
      context.response->result(http::status::ok);
      context.response->set(http::field::content_type, "text/plain; version=0.0.4");
      context.response->body() = std::move(body);
      context.response->prepare_payload();
      context.done();
    });
  });
}

}  // namespace athenasip::api
