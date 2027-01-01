//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstdint>
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "datastores/datastore.h"
#include "headers/sip_identity_header.h"
#include "loggers/logger.h"
#include "loggers/logger_scoped.h"
#include "media/media_engine.h"
#include "plugins/plugin.h"
#include "sip_message.h"
#include "timer_source.h"
#include "transaction_user.h"
#include "transactions/transaction_base.h"
#include "types/room.h"
#include "types/sip_uri.h"

namespace athenasip {

class Channel;

// The node's own conference focus (RFC 4579, docs/design/conferencing.md, "The node is the focus"): the far end of
// every participant's leg into a room this node serves. The rooms and their members live in the datastore; the media
// is the engine's. Made in the composition root from ports alone, and used on the strand.
class Focus : public TransactionUser {
 public:
  // Sends a request this node makes, routed as if it had arrived, with its final answer to on_final
  // (Core::local_request).
  using Send = std::function<void(std::shared_ptr<SIPMessage>, transactions::TransactionBase::SendFn)>;

  // This node as a Record-Route names it to the end a channel faces, with that channel's flow token (RFC 5626 5.1).
  using RouteTo = std::function<std::shared_ptr<headers::SIPIdentityHeader>(const Channel&, bool secure)>;

  // The time of day, for the records' timestamps.
  using WallClock = std::function<std::time_t()>;

  struct Settings {
    std::string node_id;
    transactions::Timers timers;
    // How long a room's lease is taken for; an open room renews it at a third of this.
    std::uint32_t lease_seconds = 30;
    // The host in the Via of a request the focus sends; the proxy's own Via goes above it.
    std::string via_host = "athenasip.invalid";
  };

  Focus(std::shared_ptr<loggers::Logger> logger, plugins::Executor strand, std::shared_ptr<datastores::Datastore> datastore,
        std::shared_ptr<media::MediaEngine> engine, std::shared_ptr<TimerSource> timers, WallClock wall, Settings settings, Send send, RouteTo route_to);

  // The Request-URI parameter on the Contact the focus gives a participant. It brings the leg's requests here.
  static constexpr const char* kFocusParameter = "athena-focus";

  // The methods a room answers, as its Allow lists them.
  static const char* allowed() { return "INVITE, ACK, BYE, CANCEL, OPTIONS, UPDATE"; }

  // Whether a request is addressed to a Contact the focus gave: inside a participant's leg.
  static bool owns(const SIPMessage& request);

  // An initial request the policy routed to `room`, a room this node serves: an INVITE joins it.
  void take(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::shared_ptr<types::SIPUri> room);

  // A request inside a participant's leg. The ACK to a 2xx comes with no transaction (RFC 3261 17.1.1.3).
  void on_request(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction) override;

  // Cancels the focus's timers. The rooms stay in the datastore, for whichever node takes them next.
  void stop();

 private:
  using Task = std::function<void(std::function<void()> done)>;

  // A participant's leg while the room is open here. The member's dialog is the leg as the focus, its callee, holds
  // it: the route set, the participant's target and both sequence numbers.
  struct Leg {
    types::Member member;
    std::string room;    // the engine's name for the room, name@realm
    std::string answer;  // the SDP last sent

    // The 2xx waiting for its ACK (RFC 3261 13.3.1.4), the INVITE it answers, and the transaction it goes out on.
    std::shared_ptr<SIPMessage> unacknowledged;
    std::uint64_t invite_cseq = 0;
    std::shared_ptr<transactions::TransactionBase> transaction;
    std::shared_ptr<Timer> resend;
    std::shared_ptr<Timer> give_up;
    std::chrono::milliseconds interval{0};
  };

  struct Room {
    types::Room record;
    std::shared_ptr<Timer> renew;
  };

  // 0 when the room is open here, else the status to answer with.
  using Opened = std::function<void(std::uint16_t)>;

  std::shared_ptr<Focus> _self();
  std::shared_ptr<Timer> _after(std::chrono::milliseconds delay, std::function<void()> fn);

  void _join(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::string realm, std::string name,
             std::function<void()> done);
  void _admit(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::string realm, std::string name,
              std::function<void()> done);
  void _open(const std::string& key, const std::string& realm, const std::string& name, Opened then);
  void _store_room(const std::string& realm, const std::string& name, std::uint64_t epoch, int attempts, std::function<void(std::optional<types::Room>)> then);
  void _renew(const std::string& key);
  void _close_if_empty(const std::string& key, const std::string& realm, const std::string& name, std::function<void()> done);

  void _answer(const std::string& id, const std::shared_ptr<SIPMessage>& request, const std::shared_ptr<transactions::TransactionBase>& transaction,
               bool initial);
  void _resend(const std::string& id);
  void _unanswered(const std::string& id);
  void _acknowledged(const std::string& id, std::uint64_t cseq);
  void _hang_up(Leg& leg);
  void _leave(const std::string& id, std::function<void()> done);
  void _offer(std::shared_ptr<SIPMessage> request, std::shared_ptr<transactions::TransactionBase> transaction, std::string id);

  std::shared_ptr<SIPMessage> _response(const std::shared_ptr<SIPMessage>& request, std::uint16_t code, const std::string& reason,
                                        const std::string& to_tag = "") const;
  void _send_status(const std::shared_ptr<transactions::TransactionBase>& transaction, const std::shared_ptr<SIPMessage>& request, std::uint16_t code,
                    const std::string& reason, const std::vector<std::pair<std::string, std::string>>& headers = {});

  void _serially(const std::string& key, Task task);
  void _run_next(const std::string& key);

  std::shared_ptr<loggers::LoggerScoped> _logger;
  plugins::Executor _strand;
  std::shared_ptr<datastores::Datastore> _datastore;
  std::shared_ptr<media::MediaEngine> _engine;
  std::shared_ptr<TimerSource> _timers;
  WallClock _wall;
  Settings _settings;
  Send _send;
  RouteTo _route_to;

  std::map<std::string, Leg> _legs;
  std::map<std::string, Room> _rooms;
  std::map<std::string, std::deque<Task>> _queues;
  bool _stopped = false;
};

}  // namespace athenasip
