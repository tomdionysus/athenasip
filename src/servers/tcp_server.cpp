//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "tcp_server.h"

#include <boost/asio/ip/address.hpp>  // For ip::make_address

#include "../channel.h"
#include "accept_pause.h"

using namespace boost::asio;
using namespace boost::asio::ssl;

namespace athenasip::servers {

TCPServer::TCPServer(std::shared_ptr<Logger> logger, std::shared_ptr<Core> core, const std::string& bind_address, short port)
    : Server(std::make_unique<LoggerScoped>("tcp_server", logger), core),
      _acceptor(_io_context, ip::tcp::endpoint(ip::make_address(bind_address), port)),
      _port(port) {}

void TCPServer::start() {
  _logger->debug("Starting...");

  // The first accept runs on the listener's own thread.
  boost::asio::post(_io_context, [this]() {
    _logger->info("Listening on " + _acceptor.local_endpoint().address().to_string() + ":" + std::to_string(_acceptor.local_endpoint().port()) + " (tcp://)");
    start_accept();
  });

  _thread = std::make_shared<std::thread>([this]() { _io_context.run(); });
}

void TCPServer::stop() {
  _logger->debug("Stopping...");

  if (_thread) {
    _io_context.stop();
    if (_thread->joinable()) {
      _thread->join();
      _thread.reset();
    }
    _logger->info("Stopped");
  } else {
    _logger->debug("Already Stopped");
  }
}

void TCPServer::start_accept() {
  auto new_connection = std::make_shared<ip::tcp::socket>(_io_context);
  _acceptor.async_accept(*new_connection, boost::bind(&TCPServer::_handle_accept, this, placeholders::error, new_connection));
}

void TCPServer::_handle_accept(const boost::system::error_code& error, std::shared_ptr<ip::tcp::socket> socket) {
  if (error) {
    _logger->error("Incoming TCP Connection Accept Error: " + error.message());
    accept_after_pause(_accept_pause, [this]() { start_accept(); });
    return;
  }

  std::shared_ptr<Connection> new_connection = std::make_shared<TCPConnection>(socket);
  _logger->debug("Starting TCP Connection: " + new_connection->remote_endpoint_name());

  if (new_connection->start()) {
    auto new_channel = std::make_shared<Channel>(_logger->base_logger(), _core, new_connection);
    _logger->info("Incoming TCP Connection Accepted: " + new_connection->remote_endpoint_name());

    new_channel->start();
  } else {
    _logger->info("Incoming TCP Connection Error: " + new_connection->remote_endpoint_name());

    new_connection->shutdown();
    new_connection->close();
  }

  boost::asio::post(_io_context, [this]() { start_accept(); });
}

}  // namespace athenasip::servers
