//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/asio/steady_timer.hpp>
#include <chrono>
#include <utility>

namespace athenasip::servers {

// How long a listener waits after a failed accept. The usual cause, no descriptor left, lasts until something closes,
// and the connection that could not be taken stays in the backlog: accepting again at once would spin on it.
inline constexpr std::chrono::milliseconds kAcceptPause{100};

// Calls accept once the pause is over, and never if the timer goes first.
template <typename Accept>
void accept_after_pause(boost::asio::steady_timer& timer, Accept accept) {
  timer.expires_after(kAcceptPause);
  timer.async_wait([accept = std::move(accept)](const boost::system::error_code& cancelled) mutable {
    if (!cancelled) accept();
  });
}

}  // namespace athenasip::servers
