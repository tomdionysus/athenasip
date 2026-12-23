//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <array>
#include <atomic>
#include <boost/asio.hpp>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "datastores/resp.h"

// A Redis server on loopback that answers each command as the test says, and remembers what it was sent.
namespace athenasip::scripted_resp {

using Command = std::vector<std::string>;

// What the server does with one command: answer with these bytes, say nothing, or close the connection.
struct Action {
  std::string reply;
  bool close = false;
  static Action answer(std::string bytes) { return {std::move(bytes), false}; }
  static Action silence() { return {"", false}; }
  static Action hang_up() { return {"", true}; }
};

class ScriptedServer {
 public:
  using Script = std::function<Action(const Command&, int connection)>;

  explicit ScriptedServer(Script script) : _script(std::move(script)), _acceptor(_io) {
    const boost::asio::ip::tcp::endpoint endpoint(boost::asio::ip::make_address("127.0.0.1"), 0);
    _acceptor.open(endpoint.protocol());
    _acceptor.set_option(boost::asio::socket_base::reuse_address(true));
    _acceptor.bind(endpoint);
    _acceptor.listen();
    _port = _acceptor.local_endpoint().port();
    _accept();
    _thread = std::thread([this]() { _io.run(); });
  }

  ~ScriptedServer() {
    _io.stop();
    if (_thread.joinable()) _thread.join();
  }

  std::uint16_t port() const { return _port; }

  std::vector<Command> commands() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _commands;
  }

  int connections() const { return _connections.load(); }

 private:
  struct Session {
    boost::asio::ip::tcp::socket socket;
    datastores::resp::Decoder decoder;
    std::array<char, 4096> buffer{};
    int id;
    explicit Session(boost::asio::ip::tcp::socket s, int n) : socket(std::move(s)), id(n) {}
  };

  void _accept() {
    _acceptor.async_accept([this](boost::system::error_code ec, boost::asio::ip::tcp::socket socket) {
      if (ec) return;
      auto session = std::make_shared<Session>(std::move(socket), ++_connections);
      _read(session);
      _accept();
    });
  }

  void _read(std::shared_ptr<Session> session) {
    session->socket.async_read_some(boost::asio::buffer(session->buffer), [this, session](boost::system::error_code ec, std::size_t length) {
      if (ec) return;
      session->decoder.feed(std::string_view(session->buffer.data(), length));
      while (auto request = session->decoder.next()) {
        Command command;
        for (const auto& element : request->elements) command.push_back(element.text);
        {
          std::lock_guard<std::mutex> lock(_mutex);
          _commands.push_back(command);
        }
        const auto action = _script(command, session->id);
        if (action.close) {
          boost::system::error_code ignored;
          session->socket.close(ignored);
          return;
        }
        if (!action.reply.empty()) boost::asio::write(session->socket, boost::asio::buffer(action.reply));
      }
      _read(session);
    });
  }

  Script _script;
  boost::asio::io_context _io;
  boost::asio::ip::tcp::acceptor _acceptor;
  std::uint16_t _port = 0;
  std::thread _thread;
  std::atomic<int> _connections{0};
  mutable std::mutex _mutex;
  std::vector<Command> _commands;
};

}  // namespace athenasip::scripted_resp
