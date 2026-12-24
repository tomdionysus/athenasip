//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <cstdint>

#include "server.h"
#include "tcp_connection.h"

using namespace athenasip::loggers;

namespace athenasip::servers {

class TCPServer : public Server {
 public:
  TCPServer(std::shared_ptr<Logger> logger, std::shared_ptr<Core> core, const std::string& bind_address, short port);

  void start() override;
  void stop() override;

  // The port being listened on, which is the operating system's choice when zero was configured.
  std::uint16_t port() const { return _acceptor.local_endpoint().port(); }

 protected:
  void _handle_accept(const boost::system::error_code& error, std::shared_ptr<boost::asio::ip::tcp::socket> new_connection);
  void start_accept();

  boost::asio::io_context _io_context;
  boost::asio::ip::tcp::acceptor _acceptor;
  boost::asio::steady_timer _accept_pause{_io_context};
  uint16_t _port;
  std::shared_ptr<std::thread> _thread;
};

}  // namespace athenasip::servers
