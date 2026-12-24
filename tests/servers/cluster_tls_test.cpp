//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <gtest/gtest.h>
#include <unistd.h>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <filesystem>
#include <future>
#include <memory>
#include <string>

#include "../helpers/core_fixture_helper.h"
#include "../helpers/ec_authority_helper.h"
#include "../helpers/peer_transport_helper.h"
#include "channel.h"
#include "cli_check.h"
#include "cluster_ca.h"
#include "config.h"
#include "node_directory.h"
#include "servers/peer_server.h"
#include "servers/tls_connection.h"
#include "servers/tls_server.h"

using namespace athenasip;

namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = boost::asio::ip::tcp;

namespace {

// A cluster of two, node-a and node-b; an outsider with a certificate from its own authority; and a carrier, whose
// authority is EC as the public ones are.
struct Certificates {
  std::filesystem::path root;
  std::filesystem::path cluster;
  std::filesystem::path outsider;
  std::filesystem::path carrier;

  Certificates() {
    root = std::filesystem::temp_directory_path() / ("athenasip-cluster-" + std::to_string(::getpid()) + "-" + std::to_string(std::rand()));
    cluster = root / "cluster";
    outsider = root / "outsider";
    carrier = root / "carrier";

    ca::init(cluster.string());
    ca::issue_node(cluster.string(), "node-a", {"127.0.0.1"});
    ca::issue_node(cluster.string(), "node-b", {"127.0.0.1"});

    ca::init(outsider.string());
    ca::issue_node(outsider.string(), "node-x", {"127.0.0.1"});

    EcAuthority(carrier).issue("node-x", "DNS:node-x,IP:127.0.0.1");
  }

  ~Certificates() {
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
  }

  std::string file(const std::filesystem::path& dir, const std::string& name) const { return (dir / name).string(); }
};

// A base before CoreFixture, so that the clock outlives the Core's connector.
struct PeersFixture {
  PeerTransportFixture peers;
};

struct ClusterFixture : PeersFixture, CoreFixture {
  Certificates certificates;
  std::shared_ptr<servers::PeerServer> server;

  // The inter-node listener (peers.listen, Dannan's): node-a's certificate, and a peer must show one from the
  // cluster CA.
  explicit ClusterFixture(const std::string& server_dir = "cluster", const std::string& server_node = "node-a") {
    seed_realm("example.com");

    const auto& dir = server_dir == "cluster" ? certificates.cluster : certificates.outsider;
    server = std::make_shared<servers::PeerServer>(logger, core, "127.0.0.1", 0, peers.transport);
    EXPECT_TRUE(server->open(certificates.file(certificates.cluster, "ca.crt"), certificates.file(dir, server_node + ".crt"),
                             certificates.file(dir, server_node + ".key")))
        << logger->text();
    core->server_register(server);
    server->start();
  }

  ~ClusterFixture() {
    on_strand([this]() { core->channel_close_all(); });
    settle();
    core->server_stop_all();
  }

  // A client handshake from outside the node: with which certificate, if any.
  boost::system::error_code handshake_as(const std::filesystem::path& dir, const std::string& node, const char* groups = nullptr) {
    net::io_context io;
    ssl::context context(ssl::context::tls_client);
    context.load_verify_file(certificates.file(certificates.cluster, "ca.crt"));
    context.set_verify_mode(ssl::verify_peer);
    if (groups != nullptr) SSL_CTX_set1_groups_list(context.native_handle(), groups);
    if (!node.empty()) {
      context.use_certificate_chain_file(certificates.file(dir, node + ".crt"));
      context.use_private_key_file(certificates.file(dir, node + ".key"), ssl::context::pem);
    }

    ssl::stream<tcp::socket> stream(io, context);
    stream.lowest_layer().connect(tcp::endpoint(net::ip::make_address("127.0.0.1"), server->port()));

    boost::system::error_code error;
    stream.handshake(ssl::stream_base::client, error);

    // TLS 1.3 sends the client's certificate after the client considers the handshake done, so a refusal arrives
    // on the first read. A member is answered: a REGISTER with no credentials is challenged.
    if (!error) {
      std::string request = "REGISTER sip:example.com SIP/2.0\r\n";
      request += "Via: SIP/2.0/TLS 127.0.0.1:9;branch=z9hG4bK-cluster\r\n";
      request += "From: <sip:alice@example.com>;tag=a\r\nTo: <sip:alice@example.com>\r\n";
      request += "Call-ID: cluster\r\nCSeq: 1 REGISTER\r\nContact: <sip:alice@127.0.0.1:9>\r\nMax-Forwards: 70\r\nContent-Length: 0\r\n\r\n";
      net::write(stream, net::buffer(request), error);

      std::array<char, 2048> buffer{};
      bool answered = false;
      if (!error) {
        stream.async_read_some(net::buffer(buffer), [&error, &answered](const boost::system::error_code& ec, std::size_t) {
          error = ec;
          answered = !ec;
        });
        io.run_for(std::chrono::seconds(2));
        if (!answered && !error) error = net::error::timed_out;
      }
    }
    return error;
  }

  plugins::Result<std::shared_ptr<Channel>> connect(std::uint16_t port) {
    std::promise<plugins::Result<std::shared_ptr<Channel>>> promise;
    auto future = promise.get_future();
    core->post([&]() {
      core->channel_connect("tls", "127.0.0.1", port, [&promise](plugins::Result<std::shared_ptr<Channel>> result) { promise.set_value(std::move(result)); });
    });
    return future.get();
  }
};

}  // namespace

// Mutual TLS: a peer that shows a certificate from the cluster CA is let in.
TEST(ClusterTlsTest, APeerWithAClusterCertificateIsLetIn) {
  ClusterFixture f;
  EXPECT_FALSE(f.handshake_as(f.certificates.cluster, "node-b")) << "node-b is a member of the cluster";
}

// A peer that shows no certificate, or one from another authority, is refused.
TEST(ClusterTlsTest, APeerWithoutOneIsRefused) {
  ClusterFixture f;
  EXPECT_TRUE(f.handshake_as(f.certificates.cluster, "")) << "no certificate";
  EXPECT_TRUE(f.handshake_as(f.certificates.outsider, "node-x")) << "another authority's certificate";
}

// The inter-node listener never serves RSA (Decisions, 2026-11-30): an RSA certificate is refused when it opens,
// and the reason is said, whether it is the node's own under a sound CA or the CA itself.
TEST(ClusterTlsTest, TheInterNodeListenerRefusesAnRsaCertificate) {
  PeerTransportFixture peers;
  Certificates certificates;
  const std::string rsa = std::string(ATHENA_TEST_SOURCE_DIR) + "/tls/rsa-test";
  const auto cluster = [&certificates](const std::string& name) { return certificates.file(certificates.cluster, name); };

  const auto refusal = [&peers](const std::string& ca, const std::string& certificate, const std::string& key) {
    CoreFixture f;
    auto server = std::make_shared<servers::PeerServer>(f.logger, f.core, "127.0.0.1", 0, peers.transport);
    EXPECT_FALSE(server->open(ca, certificate, key));
    return f.logger->text();
  };

  const auto own = refusal(cluster("ca.crt"), rsa + ".cer", rsa + ".key");
  EXPECT_NE(own.find("peers.tls.certificate"), std::string::npos) << own;
  EXPECT_NE(own.find("RSA is refused"), std::string::npos) << own;

  const auto authority = refusal(rsa + ".cer", cluster("node-a.crt"), cluster("node-a.key"));
  EXPECT_NE(authority.find("peers.tls.ca"), std::string::npos) << authority;
  EXPECT_NE(authority.find("RSA is refused"), std::string::npos) << authority;
}

// Nor anything else that is not ML-DSA-65 (Decisions, 2026-12-24): a cluster made before that is told by name, at the
// listener and at the flows this node opens.
TEST(ClusterTlsTest, AnEcCertificateIsRefusedAtBothEnds) {
  CoreFixture f;
  PeerTransportFixture peers;
  Certificates certificates;
  const auto file = [&certificates](const std::string& name) { return certificates.file(certificates.carrier, name); };

  auto server = std::make_shared<servers::PeerServer>(f.logger, f.core, "127.0.0.1", 0, peers.transport);
  EXPECT_FALSE(server->open(file("ca.crt"), file("node-x.crt"), file("node-x.key")));
  EXPECT_NE(f.logger->text().find("ML-DSA-65"), std::string::npos) << f.logger->text();

  f.on_strand([&]() { EXPECT_FALSE(f.core->cluster_tls_set(file("ca.crt"), file("node-x.crt"), file("node-x.key"), peers.transport)); });

  Config config(f.logger);
  config.peers_ca = file("ca.crt");
  config.peers_certificate = file("node-x.crt");
  config.peers_key = file("node-x.key");
  NodeDirectory::Node node;
  node.id = "node-a";
  node.cluster_address = "127.0.0.1";
  node.cluster_port = 9;
  const auto checked = cli::check_peer(config, node, peers.transport);
  EXPECT_FALSE(checked.ok);
  EXPECT_NE(checked.detail.find("ML-DSA-65"), std::string::npos) << checked.detail;
}

// The key exchange between nodes is a post-quantum hybrid: a member that offers only a classical group is refused.
TEST(ClusterTlsTest, AClassicalKeyExchangeIsRefused) {
  ClusterFixture f;
  EXPECT_TRUE(f.handshake_as(f.certificates.cluster, "node-b", "X25519"));
}

// Outbound: this node shows its own certificate and checks the peer's against the cluster CA and the address
// it dialled. The channel says which node is at the other end.
TEST(ClusterTlsTest, ANodeOpensTlsToAPeerAndKnowsWhoItIs) {
  ClusterFixture f;
  f.on_strand([&f]() {
    f.core->cluster_tls_set(f.certificates.file(f.certificates.cluster, "ca.crt"), f.certificates.file(f.certificates.cluster, "node-b.crt"),
                            f.certificates.file(f.certificates.cluster, "node-b.key"), f.peers.transport);
  });

  const auto opened = f.connect(f.server->port());
  ASSERT_TRUE(opened.ok) << opened.error;
  EXPECT_EQ(opened.value->peer_node(), "node-a");
}

// A server that cannot prove it is a member is refused.
TEST(ClusterTlsTest, ANodeRefusesAPeerFromAnotherAuthority) {
  ClusterFixture f("outsider", "node-x");
  f.on_strand([&f]() {
    f.core->cluster_tls_set(f.certificates.file(f.certificates.cluster, "ca.crt"), f.certificates.file(f.certificates.cluster, "node-b.crt"),
                            f.certificates.file(f.certificates.cluster, "node-b.key"), f.peers.transport);
  });

  EXPECT_FALSE(f.connect(f.server->port()).ok);
}

namespace {

// `athenasip --check`'s handshake with a peer, as node-b, against the fixture's listener.
cli::CheckLine check_peer_as_node_b(ClusterFixture& f) {
  Config config(f.logger);
  config.peers_ca = f.certificates.file(f.certificates.cluster, "ca.crt");
  config.peers_certificate = f.certificates.file(f.certificates.cluster, "node-b.crt");
  config.peers_key = f.certificates.file(f.certificates.cluster, "node-b.key");

  NodeDirectory::Node node;
  node.id = "node-a";
  node.status = "ok";
  node.cluster_address = "127.0.0.1";
  node.cluster_port = f.server->port();
  return cli::check_peer(config, node, f.peers.transport);
}

}  // namespace

// --check dials a peer the way the node does, and says which node answered.
TEST(ClusterTlsTest, TheCheckShakesHandsWithAPeerAndNamesIt) {
  ClusterFixture f;
  const auto checked = check_peer_as_node_b(f);
  EXPECT_TRUE(checked.ok) << checked.detail;
  EXPECT_NE(checked.detail.find("node node-a"), std::string::npos) << checked.detail;
}

// --check fails a peer that cannot prove it is a member, and says why.
TEST(ClusterTlsTest, TheCheckFailsAPeerFromAnotherAuthority) {
  ClusterFixture f("outsider", "node-x");
  const auto checked = check_peer_as_node_b(f);
  EXPECT_FALSE(checked.ok) << checked.detail;
  EXPECT_NE(checked.detail.find("127.0.0.1"), std::string::npos) << checked.detail;
}

// A certificate that verifies is not a cluster member unless it verified against the cluster. A connection made
// under any other authority - a carrier's, the system store - names no node, or the carrier would be trusted as
// a peer and skip authentication.
TEST(ClusterTlsTest, ACertificateFromAnotherAuthorityNamesNoNode) {
  Certificates certificates;
  const auto file = [&certificates](const std::string& name) { return certificates.file(certificates.outsider, name); };

  net::io_context io;
  ssl::context server_context(ssl::context::tls_server);
  server_context.use_certificate_chain_file(file("node-x.crt"));
  server_context.use_private_key_file(file("node-x.key"), ssl::context::pem);
  server_context.load_verify_file(file("ca.crt"));
  server_context.set_verify_mode(ssl::verify_peer | ssl::verify_fail_if_no_peer_cert);

  ssl::context client_context(ssl::context::tls_client);
  client_context.use_certificate_chain_file(file("node-x.crt"));
  client_context.use_private_key_file(file("node-x.key"), ssl::context::pem);
  client_context.load_verify_file(file("ca.crt"));
  client_context.set_verify_mode(ssl::verify_peer);

  tcp::acceptor acceptor(io, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0));
  auto server = std::make_shared<ssl::stream<tcp::socket>>(io, server_context);
  ssl::stream<tcp::socket> client(io, client_context);

  boost::system::error_code server_error = net::error::would_block;
  boost::system::error_code client_error = net::error::would_block;
  acceptor.async_accept(server->lowest_layer(), [&](const boost::system::error_code& ec) {
    if (ec) {
      server_error = ec;
      return;
    }
    server->async_handshake(ssl::stream_base::server, [&](const boost::system::error_code& done) { server_error = done; });
  });
  client.lowest_layer().async_connect(acceptor.local_endpoint(), [&](const boost::system::error_code& ec) {
    if (ec) {
      client_error = ec;
      return;
    }
    client.async_handshake(ssl::stream_base::client, [&](const boost::system::error_code& done) { client_error = done; });
  });
  io.run_for(std::chrono::seconds(5));

  ASSERT_FALSE(server_error) << server_error.message();
  ASSERT_FALSE(client_error) << client_error.message();

  servers::TLSConnection connection(server, true);
  EXPECT_EQ(connection.peer_identity(), "") << "verified, but not against the cluster";
}

namespace {

// A real handshake to a listener serving a certificate for sip.example.com, from a client asking for sni. Answers
// the accepted flow's server_name().
std::string server_name_after_handshake(const std::string& sni) {
  Certificates certificates;
  EXPECT_TRUE(ca::issue_node(certificates.cluster.string(), "named", {"sip.example.com"}).ok);
  const auto file = [&certificates](const std::string& name) { return certificates.file(certificates.cluster, name); };

  net::io_context io;
  ssl::context server_context(ssl::context::tls_server);
  server_context.use_certificate_chain_file(file("named.crt"));
  server_context.use_private_key_file(file("named.key"), ssl::context::pem);

  // The client does not verify: what it asks for is its own choice, and the node must not take it on trust.
  ssl::context client_context(ssl::context::tls_client);
  client_context.set_verify_mode(ssl::verify_none);

  tcp::acceptor acceptor(io, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0));
  auto server = std::make_shared<ssl::stream<tcp::socket>>(io, server_context);
  ssl::stream<tcp::socket> client(io, client_context);
  SSL_set_tlsext_host_name(client.native_handle(), sni.c_str());

  boost::system::error_code server_error = net::error::would_block;
  boost::system::error_code client_error = net::error::would_block;
  acceptor.async_accept(server->lowest_layer(), [&](const boost::system::error_code& ec) {
    if (ec) {
      server_error = ec;
      return;
    }
    server->async_handshake(ssl::stream_base::server, [&](const boost::system::error_code& done) { server_error = done; });
  });
  client.lowest_layer().async_connect(acceptor.local_endpoint(), [&](const boost::system::error_code& ec) {
    if (ec) {
      client_error = ec;
      return;
    }
    client.async_handshake(ssl::stream_base::client, [&](const boost::system::error_code& done) { client_error = done; });
  });
  io.run_for(std::chrono::seconds(5));

  EXPECT_FALSE(server_error) << server_error.message();
  EXPECT_FALSE(client_error) << client_error.message();

  servers::TLSConnection accepted(server, true);
  servers::TLSConnection dialled(std::shared_ptr<ssl::stream<tcp::socket>>(&client, [](auto*) {}), true);
  EXPECT_EQ(dialled.server_name(), "") << "a flow this node dialled names the far end, not this node";
  return accepted.server_name();
}

}  // namespace

// The name a TLS client asked for is the name it verified this node by (RFC 5922 7.2), and routes on the flow carry it.
TEST(ClusterTlsTest, AnAcceptedFlowKnowsTheNameTheClientAskedFor) { EXPECT_EQ(server_name_after_handshake("sip.example.com"), "sip.example.com"); }

// A name the certificate does not cover is the client's say-so, and is not taken.
TEST(ClusterTlsTest, ANameTheCertificateDoesNotCoverIsNotTaken) { EXPECT_EQ(server_name_after_handshake("other.example.net"), ""); }

namespace {

// A carrier's TLS listener: its own certificate from its own authority, asking nothing of the client.
struct CarrierFixture : CoreFixture {
  Certificates certificates;
  std::shared_ptr<servers::TLSServer> server;

  CarrierFixture() {
    server = std::make_shared<servers::TLSServer>(logger, core, "127.0.0.1", 0);
    EXPECT_TRUE(server->set_certificates(certificates.file(certificates.carrier, "node-x.crt"), certificates.file(certificates.carrier, "node-x.key")));
    core->server_register(server);
    server->start();
  }

  ~CarrierFixture() {
    on_strand([this]() { core->channel_close_all(); });
    settle();
    core->server_stop_all();
  }

  plugins::Result<std::shared_ptr<Channel>> connect(std::optional<std::string> trunk_ca) {
    std::promise<plugins::Result<std::shared_ptr<Channel>>> promise;
    auto future = promise.get_future();
    core->post([&]() {
      core->channel_connect(
          "tls", "127.0.0.1", server->port(), [&promise](plugins::Result<std::shared_ptr<Channel>> result) { promise.set_value(std::move(result)); },
          trunk_ca ? std::optional<types::TrunkTls>(types::TrunkTls{*trunk_ca}) : std::nullopt);
    });
    return future.get();
  }
};

}  // namespace

// TLS to a trunk is verified against the trunk's CA and the address dialled, and the carrier is never a node.
TEST(ClusterTlsTest, ANodeOpensTlsToATrunkUnderTheTrunksAuthority) {
  CarrierFixture f;

  const auto opened = f.connect(f.certificates.file(f.certificates.carrier, "ca.crt"));
  ASSERT_TRUE(opened.ok) << opened.error;
  EXPECT_EQ(opened.value->peer_node(), "") << "a carrier is not a cluster peer";
}

// A carrier whose certificate the trunk's CA did not sign is refused, as any TLS server would be.
TEST(ClusterTlsTest, ATrunkWhoseCertificateDoesNotVerifyIsRefused) {
  CarrierFixture f;
  EXPECT_FALSE(f.connect(f.certificates.file(f.certificates.cluster, "ca.crt")).ok);
}

// Without a trunk to trust and without the cluster's certificates, no TLS flow is opened at all.
TEST(ClusterTlsTest, TlsToAnythingElseIsStillRefused) {
  CarrierFixture f;
  EXPECT_FALSE(f.connect(std::nullopt).ok);
}
