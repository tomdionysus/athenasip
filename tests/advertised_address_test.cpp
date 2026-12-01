//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "channel.h"
#include "helpers/core_fixture_helper.h"
#include "helpers/proxy_fixture_helper.h"

using namespace athenasip;

namespace {

// A node at 192.168.1.2 behind a router that forwards public 203.0.113.5:5080/UDP to local 5060.
struct AdvertisedFixture : CoreFixture {
  AdvertisedFixture() {
    config->sip_public_address = "203.0.113.5";
    config->udp_public_port = 5080;
    config->sip_localnet = {"192.168.0.0/16"};
    EXPECT_TRUE(config->parse_localnet());
  }

  std::shared_ptr<Channel> channel_from(const std::string& remote, const std::string& local = "192.168.1.2", const std::string& transport = "udp") {
    auto connection = std::make_shared<MockConnection>(transport, remote, 5060, local, 5060);
    auto channel = std::make_shared<Channel>(logger, core, connection);
    on_strand([&channel]() { channel->start(); });
    return channel;
  }

  Core::Advertised advertised(const std::shared_ptr<Channel>& channel) {
    return on_strand([this, &channel]() { return core->advertised_for(*channel); });
  }

  Core::Advertised routed(const std::shared_ptr<Channel>& channel) {
    return on_strand([this, &channel]() { return core->route_for(*channel); });
  }

  // A TLS flow from a client that asked for sni (empty for none), started once the name is set.
  std::shared_ptr<Channel> tls_from(const std::string& remote, const std::string& sni, const std::string& transport = "tls") {
    auto connection = std::make_shared<MockConnection>(transport, remote, 5061, "192.168.1.2", 5061);
    connection->sni = sni;
    auto channel = std::make_shared<Channel>(logger, core, connection);
    on_strand([&channel]() { channel->start(); });
    return channel;
  }
};

}  // namespace

// A peer outside the localnet is given the public address and the forwarded port.
TEST(AdvertisedAddressTest, AFarEndOutsideTheLanIsGivenThePublicAddressAndPort) {
  AdvertisedFixture f;

  const auto seen = f.advertised(f.channel_from("198.51.100.9"));
  EXPECT_EQ(seen.host, "203.0.113.5");
  EXPECT_EQ(seen.port, 5080);
}

// A peer inside the localnet is given the local address: the public one needs a hairpinning router.
TEST(AdvertisedAddressTest, AFarEndOnTheLanIsGivenTheLocalAddressAndPort) {
  AdvertisedFixture f;

  const auto seen = f.advertised(f.channel_from("192.168.1.20"));
  EXPECT_EQ(seen.host, "192.168.1.2");
  EXPECT_EQ(seen.port, 5060);
}

// A wildcard bind advertises the source address that reaches the peer, never 0.0.0.0.
TEST(AdvertisedAddressTest, AWildcardBindIsResolvedToTheInterfaceThatReachesThePeer) {
  AdvertisedFixture f;
  f.config->sip_localnet = {"127.0.0.0/8"};
  ASSERT_TRUE(f.config->parse_localnet());

  const auto seen = f.advertised(f.channel_from("127.0.0.1", "0.0.0.0"));
  EXPECT_EQ(seen.host, "127.0.0.1");
}

// With no public address configured, the bound address is advertised.
TEST(AdvertisedAddressTest, WithNoPublicAddressTheLocalOneIsUsed) {
  AdvertisedFixture f;
  f.config->sip_public_address.clear();

  const auto seen = f.advertised(f.channel_from("198.51.100.9"));
  EXPECT_EQ(seen.host, "192.168.1.2");
  EXPECT_EQ(seen.port, 5060);
}

// With no public port configured, the bound port is advertised.
TEST(AdvertisedAddressTest, WithNoPublicPortTheBoundPortIsUsed) {
  AdvertisedFixture f;
  f.config->udp_public_port = 0;

  EXPECT_EQ(f.advertised(f.channel_from("198.51.100.9")).port, 5060);
}

// RFC 5922 7.2: a client following a route over TLS verifies the certificate against the URI's host, so on the LAN,
// where advertised_for gives the local address, the route names the host the client verified on this flow.
TEST(AdvertisedAddressTest, ARouteOverTlsNamesTheHostTheClientVerified) {
  AdvertisedFixture f;

  const auto seen = f.routed(f.tls_from("192.168.1.20", "sip.example.com"));
  EXPECT_EQ(seen.host, "sip.example.com");
  EXPECT_EQ(seen.port, 5061);
}

// The same over WSS (RFC 7118): a browser that follows the route opens a new TLS connection too.
TEST(AdvertisedAddressTest, ARouteOverWssNamesTheHostTheClientVerified) {
  AdvertisedFixture f;
  EXPECT_EQ(f.routed(f.tls_from("192.168.1.20", "sip.example.com", "wss")).host, "sip.example.com");
}

// A client that sent no name: a public address that is a name stands in for it, even on the LAN.
TEST(AdvertisedAddressTest, ARouteOverTlsWithoutSniNamesAPublicName) {
  AdvertisedFixture f;
  f.config->sip_public_address = "sip.example.com";

  EXPECT_EQ(f.routed(f.tls_from("192.168.1.20", "")).host, "sip.example.com");
}

// A public address that is an address names nothing a certificate is likely to cover, so the route is unchanged.
TEST(AdvertisedAddressTest, ARouteOverTlsWithNoNameToGiveIsTheAdvertisedAddress) {
  AdvertisedFixture f;

  const auto channel = f.tls_from("192.168.1.20", "");
  EXPECT_EQ(f.routed(channel).host, f.advertised(channel).host);
}

// Over UDP and TCP the route keeps the address that reaches the far end's side.
TEST(AdvertisedAddressTest, ARouteOverUdpIsTheAdvertisedAddress) {
  AdvertisedFixture f;
  f.config->sip_public_address = "sip.example.com";

  EXPECT_EQ(f.routed(f.channel_from("192.168.1.20")).host, "192.168.1.2");
}

// A Route naming this node by the host a TLS client verified is this node's (RFC 3261 16.4), so the request is not
// forwarded back to it.
TEST(AdvertisedAddressTest, TheNameARouteCarriesIsRecognisedAsThisNode) {
  AdvertisedFixture f;

  f.tls_from("192.168.1.20", "sip.example.com");
  EXPECT_TRUE(f.on_strand([&f]() { return f.core->is_local_address("sip.example.com", 5061); }));
}

// Double Record-Route (RFC 5658 section 3): the Via and the Record-Route facing the LAN callee carry
// the local address, the Record-Route facing the outside caller the public one.
TEST(AdvertisedAddressTest, EachEndOfACallIsGivenTheAddressThatReachesItsSide) {
  ProxyFixture f("203.0.113.5");
  f.config->udp_public_port = 5080;
  f.config->sip_localnet = {"192.0.2.20/32"};
  EXPECT_TRUE(f.config->parse_localnet());
  f.bind_bob();

  f.receive(f.caller, f.invite());

  auto forwarded = ProxyFixture::request_with(f.callee_connection, "INVITE");
  ASSERT_NE(forwarded, nullptr);

  EXPECT_NE(forwarded->header->headers_map["Via"][0]->to_string().find("192.0.2.1:5060"), std::string::npos)
      << forwarded->header->headers_map["Via"][0]->to_string();

  const auto& routes = forwarded->header->headers_map["Record-Route"];
  ASSERT_EQ(routes.size(), 2u);
  EXPECT_NE(routes[0]->to_string().find("192.0.2.1:5060"), std::string::npos) << routes[0]->to_string();
  EXPECT_NE(routes[1]->to_string().find("203.0.113.5:5080"), std::string::npos) << routes[1]->to_string();
}
