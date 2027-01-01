//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "focus.h"

#include <algorithm>
#include <boost/asio/post.hpp>

#include "channel.h"
#include "headers/string_header.h"
#include "notifier.h"
#include "util.h"

namespace athenasip {

namespace {

std::string value_of(const SIPMessage& message, const std::string& name) {
  return message.header->contains(name) ? message.header->headers_map[name][0]->to_string() : std::string();
}

std::shared_ptr<types::SIPIdentity> identity_of(const SIPMessage& message, const std::string& name) {
  if (!message.header->contains(name)) return nullptr;
  auto header = message.header->headers_map[name][0]->as<headers::SIPIdentityHeader>();
  return header != nullptr ? header->value : nullptr;
}

std::string tag_of(const SIPMessage& message, const std::string& name) {
  auto identity = identity_of(message, name);
  if (!identity) return "";
  auto found = identity->tags.find("tag");
  return found == identity->tags.end() ? "" : found->second;
}

std::uint64_t cseq_of(const SIPMessage& message) {
  try {
    return std::stoull(value_of(message, "CSeq"));
  } catch (const std::exception&) {
    return 0;
  }
}

// The leg a request inside it belongs to: the participant is the caller, the focus the callee.
std::string leg_of(const SIPMessage& request) {
  types::Dialog dialog;
  dialog.call_id = value_of(request, "Call-ID");
  dialog.caller_tag = tag_of(request, "From");
  dialog.callee_tag = tag_of(request, "To");
  return dialog.id();
}

}  // namespace

Focus::Focus(std::shared_ptr<loggers::Logger> logger, plugins::Executor strand, std::shared_ptr<datastores::Datastore> datastore,
             std::shared_ptr<media::MediaEngine> engine, std::shared_ptr<TimerSource> timers, WallClock wall, Settings settings, Send send, RouteTo route_to)
    : _logger(std::make_shared<loggers::LoggerScoped>("focus", logger)),
      _strand(std::move(strand)),
      _datastore(std::move(datastore)),
      _engine(std::move(engine)),
      _timers(std::move(timers)),
      _wall(std::move(wall)),
      _settings(std::move(settings)),
      _send(std::move(send)),
      _route_to(std::move(route_to)) {}

std::shared_ptr<Focus> Focus::_self() { return std::static_pointer_cast<Focus>(shared_from_this()); }

// A timer fires on the io_context; what it does runs on the strand, and not once the focus has stopped.
std::shared_ptr<Timer> Focus::_after(std::chrono::milliseconds delay, std::function<void()> fn) {
  std::weak_ptr<TransactionUser> weak = weak_from_this();
  auto strand = _strand;
  return _timers->schedule(delay, [weak, strand, fn = std::move(fn)]() {
    boost::asio::post(strand, [weak, fn]() {
      auto self = weak.lock();
      if (self && !std::static_pointer_cast<Focus>(self)->_stopped) fn();
    });
  });
}

bool Focus::owns(const SIPMessage& request) {
  return request.header->request_uri && request.header->request_uri->has_parameter(kFocusParameter) && !tag_of(request, "To").empty();
}

void Focus::take(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::shared_ptr<types::SIPUri> room) {
  const auto& method = request->header->request_method;
  if (method == "ACK") return;

  if (_stopped || !room || room->user.empty() || room->host.empty()) return _send_status(transaction, request, 480, "Temporarily Unavailable");

  if (method == "INVITE") {
    const auto realm = Util::to_lower(room->host);
    const auto name = room->user;
    auto self = _self();
    return _serially(name + "@" + realm, [self, request, transaction, realm, name](std::function<void()> done) {
      self->_join(request, transaction, realm, name, std::move(done));
    });
  }

  // RFC 3261 11.2: a room answers OPTIONS as a UA would.
  if (method == "OPTIONS") return _send_status(transaction, request, 200, "OK", {{"Accept", "application/sdp"}});

  // 15.1.2: a BYE outside any leg of the room.
  if (method == "BYE") return _send_status(transaction, request, 481, "Call/Transaction Does Not Exist");

  _send_status(transaction, request, 405, "Method Not Allowed");
}

void Focus::_join(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::string realm, std::string name,
                  std::function<void()> done) {
  // RFC 3261 8.1.1.8: an INVITE carries the Contact its dialog is reached at.
  auto contact = identity_of(*request, "Contact");
  if (!contact || !contact->uri || !identity_of(*request, "From") || tag_of(*request, "From").empty() || !identity_of(*request, "To")) {
    _send_status(transaction, request, 400, "Bad Request");
    return done();
  }

  // 13.2.1 lets an INVITE leave the offer to the answer. The room makes none of its own yet.
  if (request->body.empty()) {
    _logger->info("INVITE for " + name + "@" + realm + " without an offer - 488");
    _send_status(transaction, request, 488, "Not Acceptable Here");
    return done();
  }

  const auto key = name + "@" + realm;
  auto self = _self();
  _open(key, realm, name, [self, request, transaction, realm, name, done](std::uint16_t failure) {
    if (failure == 0) return self->_admit(request, transaction, realm, name, done);

    self->_send_status(transaction, request, failure, failure == 480 ? "Temporarily Unavailable" : "Server Internal Error");
    done();
  });
}

// The room is open here: the participant's offer goes to the engine, the member to the store, the answer back.
void Focus::_admit(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::string realm, std::string name,
                   std::function<void()> done) {
  const auto key = name + "@" + realm;
  const auto room = _rooms.find(key);
  if (room == _rooms.end()) {
    _send_status(transaction, request, 500, "Server Internal Error");
    return done();
  }

  auto from = identity_of(*request, "From");
  auto to = std::make_shared<types::SIPIdentity>(*identity_of(*request, "To"));
  to->tags["tag"] = Util::generate_random_string("athena-", 10);

  types::Member member;
  member.realm = realm;
  member.room = name;
  member.node_id = _settings.node_id;
  member.epoch = room->second.record.epoch;
  member.joined_at = _wall();
  if (from->display_name) member.display_name = *from->display_name;

  auto& dialog = member.dialog;
  dialog.call_id = value_of(*request, "Call-ID");
  dialog.caller_tag = tag_of(*request, "From");
  dialog.callee_tag = to->tags["tag"];
  dialog.caller = from;
  dialog.callee = to;
  dialog.caller_target = identity_of(*request, "Contact")->uri;
  dialog.caller_cseq = cseq_of(*request);
  dialog.secure = request->header->request_uri && request->header->request_uri->scheme == "sips";
  dialog.state = types::Dialog::State::Confirmed;
  dialog.created_at = member.joined_at;
  dialog.confirmed_at = member.joined_at;
  dialog.from_node = _settings.node_id;

  // 12.1.1: the route set is the Record-Route in order. This node's own entry heads it, with the flow the INVITE came
  // by, as a proxy in front of the focus would have recorded it.
  if (auto channel = request->channel.lock(); channel && _route_to) {
    if (auto own = _route_to(*channel, dialog.secure); own && own->value && own->value->uri) dialog.route_set.push_back(own->value->uri);
  }
  if (request->header->contains("Record-Route")) {
    for (const auto& route : request->header->headers_map["Record-Route"]) {
      if (auto recorded = route->as<headers::SIPIdentityHeader>(); recorded && recorded->value && recorded->value->uri) {
        dialog.route_set.push_back(recorded->value->uri);
      }
    }
  }
  member.id = dialog.id();

  auto self = _self();
  _engine->member_add(_strand, key, member.id, request->body, media::Flags::from_sdp(request->body),
                      [self, request, transaction, realm, name, key, member, done](media::Result added) {
                        if (!added.ok) {
                          self->_logger->info("The room " + key + " cannot take the offer of " + member.id + " - 488: " + added.error);
                          self->_send_status(transaction, request, 488, "Not Acceptable Here");
                          return self->_close_if_empty(key, realm, name, done);
                        }

                        self->_datastore->member_put(
                            self->_strand, member, [self, request, transaction, realm, name, key, member, done, answer = added.sdp](plugins::Status stored) {
                              if (!stored.ok) {
                                self->_logger->error("The member " + member.id + " of " + key + " could not be stored - " + stored.error);
                                self->_send_status(transaction, request, 500, "Server Internal Error");
                                return self->_engine->member_remove(self->_strand, key, member.id, [self, key, realm, name, done](plugins::Status) {
                                  self->_close_if_empty(key, realm, name, done);
                                });
                              }

                              Leg leg;
                              leg.member = member;
                              leg.room = key;
                              leg.answer = answer;
                              self->_legs[member.id] = std::move(leg);

                              self->_logger->info(member.dialog.caller->uri->to_string() + " joined " + key);
                              self->_answer(member.id, request, transaction, true);
                              done();
                            });
                      });
}

// The lease says which node holds the room (docs/design/conferencing.md): this one, under an epoch, or another.
void Focus::_open(const std::string& key, const std::string& realm, const std::string& name, Opened then) {
  auto self = _self();
  _datastore->lease_epoch(_strand, "conference/" + key, _settings.node_id, _settings.lease_seconds,
                          [self, key, realm, name, then](plugins::Result<std::optional<std::uint64_t>> leased) {
                            if (!leased.ok) {
                              self->_logger->error("The lease of " + key + " could not be read - " + leased.error);
                              return then(500);
                            }
                            // Another node serves the room; step 7 forwards to it.
                            if (!leased.value) {
                              self->_logger->info("Another node holds " + key + " - 480");
                              return then(480);
                            }

                            const auto epoch = *leased.value;
                            if (auto open = self->_rooms.find(key); open != self->_rooms.end()) {
                              if (open->second.record.epoch == epoch) return then(0);
                              // The lease lapsed and was taken again: the room is opened afresh under the new epoch.
                              if (open->second.renew) open->second.renew->cancel();
                              self->_rooms.erase(open);
                            }

                            self->_store_room(realm, name, epoch, 3, [self, key, epoch, then](std::optional<types::Room> stored) {
                              if (!stored) return then(500);

                              self->_engine->room_open(self->_strand, key, epoch, [self, key, stored, then](plugins::Status opened) {
                                if (!opened.ok) {
                                  self->_logger->error("The engine could not open " + key + " - " + opened.error);
                                  return self->_datastore->room_delete(self->_strand, stored->realm, stored->name, [then](plugins::Status) { then(500); });
                                }

                                Room room;
                                room.record = *stored;
                                self->_rooms[key] = std::move(room);
                                self->_renew(key);
                                then(0);
                              });
                            });
                          });
}

// A conditional write: read, set this node and the epoch, write if nothing came between.
void Focus::_store_room(const std::string& realm, const std::string& name, std::uint64_t epoch, int attempts,
                        std::function<void(std::optional<types::Room>)> then) {
  auto self = _self();
  _datastore->room_get(_strand, realm, name, [self, realm, name, epoch, attempts, then](plugins::Result<std::shared_ptr<types::Room>> found) {
    if (!found.ok) {
      self->_logger->error("The room " + name + "@" + realm + " could not be read - " + found.error);
      return then(std::nullopt);
    }

    types::Room room;
    if (found.value) {
      room = *found.value;
    } else {
      room.realm = realm;
      room.name = name;
      room.created_at = self->_wall();
    }
    room.node_id = self->_settings.node_id;
    room.epoch = epoch;

    self->_datastore->room_put(self->_strand, room,
                               [self, realm, name, epoch, attempts, then, room](plugins::Result<std::optional<std::uint64_t>> put) mutable {
                                 if (put.ok && put.value) {
                                   room.version = *put.value;
                                   return then(room);
                                 }
                                 if (put.ok && attempts > 1) return self->_store_room(realm, name, epoch, attempts - 1, then);

                                 self->_logger->error("The room " + name + "@" + realm + " could not be written" +
                                                      (put.ok ? std::string(": written elsewhere meanwhile") : " - " + put.error));
                                 then(std::nullopt);
                               });
  });
}

// An open room keeps its lease. One lost means another node has taken the room; step 7 hands its members over.
void Focus::_renew(const std::string& key) {
  auto room = _rooms.find(key);
  if (room == _rooms.end()) return;

  auto self = _self();
  room->second.renew = _after(std::chrono::seconds(std::max<std::uint32_t>(1, _settings.lease_seconds / 3)), [self, key]() {
    auto room = self->_rooms.find(key);
    if (room == self->_rooms.end()) return;
    const auto epoch = room->second.record.epoch;

    self->_datastore->lease_epoch(self->_strand, "conference/" + key, self->_settings.node_id, self->_settings.lease_seconds,
                                  [self, key, epoch](plugins::Result<std::optional<std::uint64_t>> leased) {
                                    if (leased.ok && leased.value && *leased.value != epoch) {
                                      self->_logger->warn("The lease of " + key + " lapsed and was taken again, epoch " + std::to_string(*leased.value));
                                    } else if (leased.ok && !leased.value) {
                                      self->_logger->warn("Another node has taken " + key);
                                    } else if (!leased.ok) {
                                      self->_logger->error("The lease of " + key + " could not be renewed - " + leased.error);
                                    }
                                    self->_renew(key);
                                  });
  });
}

void Focus::_close_if_empty(const std::string& key, const std::string& realm, const std::string& name, std::function<void()> done) {
  auto self = _self();
  _datastore->member_list(_strand, realm, name, [self, key, realm, name, done](plugins::Result<std::vector<types::Member>> members) {
    if (!members.ok || !members.value.empty()) return done();

    self->_engine->room_close(self->_strand, key, [self, key, realm, name, done](plugins::Status) {
      self->_datastore->room_delete(self->_strand, realm, name, [self, key, done](plugins::Status deleted) {
        if (!deleted.ok) self->_logger->error("The room " + key + " could not be removed - " + deleted.error);
        if (auto room = self->_rooms.find(key); room != self->_rooms.end()) {
          if (room->second.renew) room->second.renew->cancel();
          self->_rooms.erase(room);
        }
        self->_logger->info("The room " + key + " closed");
        done();
      });
    });
  });
}

// The 2xx to an INVITE of the leg, sent again until its ACK (RFC 3261 13.3.1.4).
void Focus::_answer(const std::string& id, const std::shared_ptr<SIPMessage>& request, const std::shared_ptr<transactions::TransactionBase>& transaction,
                    bool initial) {
  auto found = _legs.find(id);
  if (found == _legs.end() || !transaction) return;
  auto& leg = found->second;
  const auto& dialog = leg.member.dialog;

  auto response = _response(request, 200, "OK", dialog.callee_tag);

  // RFC 4579 5.2: the focus says it is one. The Contact brings the leg's requests back to it (12.1.1: sips when the
  // Request-URI was).
  const auto& room = *dialog.callee->uri;
  response->header->add("Contact", std::make_shared<headers::StringHeader>("<" + std::string(dialog.secure ? "sips:" : "sip:") + room.user + "@" + room.host +
                                                                           ";" + kFocusParameter + ">;isfocus"));

  // 12.1.1: the Record-Route is the route set as the request built it, in order.
  if (initial) {
    for (const auto& route : dialog.route_set) response->header->add("Record-Route", std::make_shared<headers::StringHeader>("<" + route->to_string() + ">"));
  }

  response->header->add("Content-Type", std::make_shared<headers::StringHeader>("application/sdp"));
  response->body = leg.answer;
  response->body_length = static_cast<unsigned int>(leg.answer.size());

  if (leg.resend) leg.resend->cancel();
  if (leg.give_up) leg.give_up->cancel();

  leg.unacknowledged = response;
  leg.invite_cseq = cseq_of(*request);
  leg.transaction = transaction;
  leg.interval = _settings.timers.t1;

  transaction->send(response);

  auto self = _self();
  leg.resend = _after(leg.interval, [self, id]() { self->_resend(id); });
  leg.give_up = _after(_settings.timers.t1 * 64, [self, id]() { self->_unanswered(id); });
}

void Focus::_resend(const std::string& id) {
  auto found = _legs.find(id);
  if (found == _legs.end() || !found->second.unacknowledged) return;
  auto& leg = found->second;

  leg.transaction->send(leg.unacknowledged);
  leg.interval = std::min(leg.interval * 2, _settings.timers.t2);

  auto self = _self();
  leg.resend = _after(leg.interval, [self, id]() { self->_resend(id); });
}

// 13.3.1.4: no ACK by 64*T1, and the leg is ended with a BYE.
void Focus::_unanswered(const std::string& id) {
  auto found = _legs.find(id);
  if (found == _legs.end() || !found->second.unacknowledged) return;

  _logger->info("No ACK for the answer to " + id + " - hanging up");
  _hang_up(found->second);

  const auto key = found->second.room;
  auto self = _self();
  _serially(key, [self, id](std::function<void()> done) { self->_leave(id, std::move(done)); });
}

void Focus::_acknowledged(const std::string& id, std::uint64_t cseq) {
  auto found = _legs.find(id);
  if (found == _legs.end() || !found->second.unacknowledged || cseq != found->second.invite_cseq) return;
  auto& leg = found->second;

  if (leg.resend) leg.resend->cancel();
  if (leg.give_up) leg.give_up->cancel();
  leg.resend.reset();
  leg.give_up.reset();
  leg.unacknowledged.reset();
  leg.transaction.reset();
}

// A BYE from the focus, inside the leg: by its route set, whose first entry is this node with the participant's flow.
void Focus::_hang_up(Leg& leg) {
  auto& dialog = leg.member.dialog;
  if (!dialog.caller_target || !dialog.caller || !dialog.caller->uri || !dialog.callee || !dialog.callee->uri || !_send) return;

  const auto branch = std::string("z9hG4bK") + Util::generate_random_string("", 16);

  std::string raw = "BYE " + dialog.caller_target->to_string() + " SIP/2.0\r\n";
  raw += "Via: SIP/2.0/UDP " + _settings.via_host + ";branch=" + branch + "\r\n";
  raw += "Max-Forwards: 70\r\n";
  for (const auto& route : dialog.route_set) raw += "Route: <" + route->to_string() + ">\r\n";
  raw += "From: <" + dialog.callee->uri->to_string() + ">;tag=" + dialog.callee_tag + "\r\n";
  raw += "To: <" + dialog.caller->uri->to_string() + ">;tag=" + dialog.caller_tag + "\r\n";
  raw += "Call-ID: " + dialog.call_id + "\r\n";
  raw += "CSeq: " + std::to_string(++dialog.callee_cseq) + " BYE\r\n";
  raw += "Content-Length: 0\r\n";

  auto bye = std::make_shared<SIPMessage>();
  bye->header = std::make_shared<SIPHeader>(raw);
  bye->branch = branch;

  auto logger = _logger;
  const auto id = leg.member.id;
  _send(bye, [logger, id](std::shared_ptr<SIPMessage> response) {
    if (response && response->header && response->header->response_code >= 300) {
      logger->info("The BYE to " + id + " was answered " + std::to_string(response->header->response_code));
    }
  });
}

void Focus::_leave(const std::string& id, std::function<void()> done) {
  auto found = _legs.find(id);
  if (found == _legs.end()) return done();

  auto& leg = found->second;
  if (leg.resend) leg.resend->cancel();
  if (leg.give_up) leg.give_up->cancel();

  const auto key = leg.room;
  const auto realm = leg.member.realm;
  const auto name = leg.member.room;
  const auto who = leg.member.dialog.caller && leg.member.dialog.caller->uri ? leg.member.dialog.caller->uri->to_string() : id;
  _legs.erase(found);

  auto self = _self();
  _datastore->member_delete(_strand, realm, name, id, [self, id, key, realm, name, who, done](plugins::Status deleted) {
    if (!deleted.ok) self->_logger->error("The member " + id + " of " + key + " could not be removed - " + deleted.error);

    self->_engine->member_remove(self->_strand, key, id, [self, key, realm, name, who, done](plugins::Status) {
      self->_logger->info(who + " left " + key);
      self->_close_if_empty(key, realm, name, done);
    });
  });
}

void Focus::on_request(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction) {
  const auto& method = request->header->request_method;
  const auto id = leg_of(*request);
  auto found = _legs.find(id);

  if (method == "ACK") {
    if (found != _legs.end()) _acknowledged(id, cseq_of(*request));
    return;
  }

  if (!transaction) return;

  // 15.1.2 and 12.2.2: a request for no leg held here.
  if (found == _legs.end()) return _send_status(transaction, request, 481, "Call/Transaction Does Not Exist");

  // 9.2: the INVITE a CANCEL names has been answered already.
  if (method == "CANCEL") return _send_status(transaction, request, 200, "OK");

  // 12.2.2: below the participant's last sequence number is out of order.
  auto& dialog = found->second.member.dialog;
  const auto cseq = cseq_of(*request);
  if (cseq < dialog.caller_cseq) return _send_status(transaction, request, 500, "Server Internal Error");
  dialog.caller_cseq = cseq;

  if (method == "BYE") {
    _send_status(transaction, request, 200, "OK");
    const auto key = found->second.room;
    auto self = _self();
    return _serially(key, [self, id](std::function<void()> done) { self->_leave(id, std::move(done)); });
  }

  if (method == "INVITE" || method == "UPDATE") return _offer(request, transaction, id);

  if (method == "OPTIONS") return _send_status(transaction, request, 200, "OK", {{"Accept", "application/sdp"}});

  _send_status(transaction, request, 405, "Method Not Allowed");
}

// A new offer inside the leg: a re-INVITE (RFC 3261 14.2) or an UPDATE (RFC 3311 5.2), answered from the engine. A
// re-INVITE without one is answered with the last description sent.
void Focus::_offer(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::string id) {
  const bool invite = request->header->request_method == "INVITE";
  auto found = _legs.find(id);
  if (found == _legs.end()) return _send_status(transaction, request, 481, "Call/Transaction Does Not Exist");

  if (request->body.empty()) {
    if (invite) return _answer(id, request, transaction, false);
    return _send_status(transaction, request, 200, "OK");
  }

  auto self = _self();
  _engine->member_update(_strand, found->second.room, id, request->body, media::Flags::from_sdp(request->body),
                         [self, request, transaction, id, invite](media::Result updated) {
                           auto found = self->_legs.find(id);
                           if (found == self->_legs.end()) return self->_send_status(transaction, request, 481, "Call/Transaction Does Not Exist");
                           if (!updated.ok) {
                             self->_logger->info("The room " + found->second.room + " cannot take the new offer of " + id + " - 488: " + updated.error);
                             return self->_send_status(transaction, request, 488, "Not Acceptable Here");
                           }

                           found->second.answer = updated.sdp;
                           if (invite) return self->_answer(id, request, transaction, false);

                           auto response = self->_response(request, 200, "OK");
                           response->header->add("Content-Type", std::make_shared<headers::StringHeader>("application/sdp"));
                           response->body = updated.sdp;
                           response->body_length = static_cast<unsigned int>(updated.sdp.size());
                           transaction->send(response);
                         });
}

// A response to a request of the room's: its To tag the leg's when one is given, its Allow the room's own.
std::shared_ptr<SIPMessage> Focus::_response(const std::shared_ptr<SIPMessage>& request, std::uint16_t code, const std::string& reason,
                                             const std::string& to_tag) const {
  auto response = request->generate_response();
  response->header->response_code = code;
  response->header->response_message = reason;

  if (!to_tag.empty()) {
    if (auto to = identity_of(*request, "To")) {
      auto tagged = std::make_shared<types::SIPIdentity>(*to);
      tagged->tags["tag"] = to_tag;
      response->header->clear("To");
      response->header->add("To", tagged->to_string());
    }
  }

  response->header->clear("Allow");
  response->header->add("Allow", std::make_shared<headers::StringHeader>(allowed()));
  return response;
}

void Focus::_send_status(const std::shared_ptr<transactions::TransactionBase>& transaction, const std::shared_ptr<SIPMessage>& request, std::uint16_t code,
                         const std::string& reason, const std::vector<std::pair<std::string, std::string>>& headers) {
  if (!transaction) return;

  auto response = _response(request, code, reason);
  for (const auto& [name, value] : headers) response->header->add(name, std::make_shared<headers::StringHeader>(value));
  transaction->send(response);
}

void Focus::_serially(const std::string& key, Task task) {
  auto& queue = _queues[key];
  queue.push_back(std::move(task));
  if (queue.size() == 1) _run_next(key);
}

void Focus::_run_next(const std::string& key) {
  auto queue = _queues.find(key);
  if (queue == _queues.end() || queue->second.empty()) return;

  auto task = queue->second.front();
  std::weak_ptr<TransactionUser> weak = weak_from_this();
  task([weak, key]() {
    auto locked = weak.lock();
    if (!locked) return;
    auto self = std::static_pointer_cast<Focus>(locked);
    auto queue = self->_queues.find(key);
    if (queue == self->_queues.end()) return;
    queue->second.pop_front();
    if (queue->second.empty()) {
      self->_queues.erase(queue);
    } else {
      self->_run_next(key);
    }
  });
}

void Focus::stop() {
  _stopped = true;
  for (auto& [id, leg] : _legs) {
    if (leg.resend) leg.resend->cancel();
    if (leg.give_up) leg.give_up->cancel();
  }
  for (auto& [key, room] : _rooms) {
    if (room.renew) room.renew->cancel();
  }
}

}  // namespace athenasip
