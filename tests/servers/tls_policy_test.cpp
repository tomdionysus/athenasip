//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
// RSA is refused, of any key length (the maintainer, 2026-11-30, on a complete classical break of RSA): nothing this
// node serves rests on it, nothing it trusts in the cluster or from Redis and a broker does, and where a third party
// offers nothing else a named exception accepts it on that connection alone. TLS 1.2 is ECDHE with AEAD, so recorded
// traffic never rests on a certificate's key.
#include "servers/tls_policy.h"

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <unistd.h>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "../mocks/logger_mock.h"
#include "cluster_ca.h"
#include "servers/tls_context.h"

using namespace athenasip;
namespace ssl = boost::asio::ssl;
namespace tls = athenasip::servers::tls;

namespace {

std::string source(const std::string& path) { return std::string(ATHENA_TEST_SOURCE_DIR) + "/" + path; }
std::string ec_cert() { return source("tls/snakeoil.cer"); }
std::string ec_key() { return source("tls/snakeoil.key"); }
std::string rsa_cert() { return source("tls/rsa-test.cer"); }
std::string rsa_key() { return source("tls/rsa-test.key"); }
std::string ca_cert() { return source("tls/ca/snakeca.crt"); }

using KeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using CertPtr = std::unique_ptr<X509, decltype(&X509_free)>;

CertPtr certify(EVP_PKEY* subject_key, const std::string& name, EVP_PKEY* issuer_key, X509* issuer, bool authority) {
  CertPtr certificate(X509_new(), X509_free);
  X509_set_version(certificate.get(), 2);
  ASN1_INTEGER_set(X509_get_serialNumber(certificate.get()), authority ? 1 : 2);
  X509_gmtime_adj(X509_getm_notBefore(certificate.get()), -60);
  X509_gmtime_adj(X509_getm_notAfter(certificate.get()), 3600);
  X509_set_pubkey(certificate.get(), subject_key);
  X509_NAME_add_entry_by_txt(X509_get_subject_name(certificate.get()), "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(name.c_str()), -1, -1, 0);
  X509_set_issuer_name(certificate.get(), issuer ? X509_get_subject_name(issuer) : X509_get_subject_name(certificate.get()));

  X509V3_CTX context;
  X509V3_set_ctx(&context, issuer ? issuer : certificate.get(), certificate.get(), nullptr, nullptr, 0);
  const char* constraints = authority ? "critical,CA:TRUE" : "CA:FALSE";
  if (auto* extension = X509V3_EXT_conf_nid(nullptr, &context, NID_basic_constraints, constraints)) {
    X509_add_ext(certificate.get(), extension, -1);
    X509_EXTENSION_free(extension);
  }
  X509_sign(certificate.get(), issuer_key, EVP_sha256());
  return certificate;
}

// An EC certificate and key, signed by an RSA authority, with that authority after it in the chain file: the shape of a
// chain carrying a cross-certificate from an RSA root.
struct RsaSignedChain {
  std::filesystem::path directory = std::filesystem::temp_directory_path() / ("athenasip-rsa-signed-" + std::to_string(::getpid()));
  std::string chain = (directory / "chain.pem").string();
  std::string key = (directory / "key.pem").string();

  RsaSignedChain() {
    std::filesystem::create_directories(directory);
    KeyPtr authority_key(EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", static_cast<size_t>(2048)), EVP_PKEY_free);
    KeyPtr leaf_key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"), EVP_PKEY_free);
    auto authority = certify(authority_key.get(), "RSA root", authority_key.get(), nullptr, true);
    auto leaf = certify(leaf_key.get(), "localhost", authority_key.get(), authority.get(), false);

    std::unique_ptr<FILE, decltype(&std::fclose)> chain_file(std::fopen(chain.c_str(), "w"), std::fclose);
    PEM_write_X509(chain_file.get(), leaf.get());
    PEM_write_X509(chain_file.get(), authority.get());
    std::unique_ptr<FILE, decltype(&std::fclose)> key_file(std::fopen(key.c_str(), "w"), std::fclose);
    PEM_write_PrivateKey(key_file.get(), leaf_key.get(), nullptr, nullptr, 0, nullptr, nullptr);
  }

  ~RsaSignedChain() {
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
  }
};

struct Outcome {
  boost::system::error_code server;
  boost::system::error_code client;
  bool ok() const { return !server && !client; }
};

// One handshake on loopback between two contexts. `prepare` sets up the client's stream, as the node's clients do.
Outcome handshake(ssl::context& server_context, ssl::context& client_context,
                  const std::function<void(ssl::stream<boost::asio::ip::tcp::socket>&)>& prepare = nullptr) {
  boost::asio::io_context io;
  boost::asio::ip::tcp::acceptor acceptor(io, boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));
  ssl::stream<boost::asio::ip::tcp::socket> server(io, server_context);
  ssl::stream<boost::asio::ip::tcp::socket> client(io, client_context);
  if (prepare) prepare(client);

  Outcome outcome;
  outcome.server = boost::asio::error::timed_out;
  outcome.client = boost::asio::error::timed_out;

  acceptor.async_accept(server.next_layer(), [&](boost::system::error_code ec) {
    if (ec) {
      outcome.server = ec;
      return;
    }
    server.async_handshake(ssl::stream_base::server, [&](boost::system::error_code done) { outcome.server = done; });
  });
  client.next_layer().async_connect(acceptor.local_endpoint(), [&](boost::system::error_code ec) {
    if (ec) {
      outcome.client = ec;
      return;
    }
    client.async_handshake(ssl::stream_base::client, [&](boost::system::error_code done) {
      outcome.client = done;
      if (done) {
        boost::system::error_code ignored;
        client.next_layer().close(ignored);
      }
    });
  });
  io.run_for(std::chrono::seconds(5));
  return outcome;
}

// A server the far end might run, with no policy of ours: whatever certificate it is given, and every cipher.
void plain_server(ssl::context& context, const std::string& cert, const std::string& key) {
  context.use_certificate_chain_file(cert);
  context.use_private_key_file(key, ssl::context::pem);
}

// The node's own client, as its push, Redis, MQTT and trunk clients make one.
void node_client(ssl::context& context) {
  tls::harden(context);
  context.load_verify_file(ca_cert());
  context.set_verify_mode(ssl::verify_peer);
}

}  // namespace

// What a listener serves is never RSA: an EC certificate loads, an RSA one is refused with the reason.
TEST(TlsPolicyTest, AListenerLoadsAnEcCertificateAndRefusesAnRsaOne) {
  auto logger = std::make_shared<MockLogger>();

  ssl::context ec(ssl::context::tls_server);
  EXPECT_TRUE(servers::load_tls_certificates(logger, ec, ec_cert(), ec_key())) << logger->text();

  ssl::context rsa(ssl::context::tls_server);
  EXPECT_FALSE(servers::load_tls_certificates(logger, rsa, rsa_cert(), rsa_key()));
  EXPECT_NE(logger->text().find("RSA is refused"), std::string::npos) << logger->text();
}

// Nor any certificate in the chain it serves signed with RSA: a cross-certificate from an RSA root is left out.
TEST(TlsPolicyTest, AListenerRefusesAChainSignedWithRsa) {
  auto logger = std::make_shared<MockLogger>();
  RsaSignedChain chain;

  ssl::context context(ssl::context::tls_server);
  EXPECT_FALSE(servers::load_tls_certificates(logger, context, chain.chain, chain.key));
  EXPECT_NE(logger->text().find("signed with RSA"), std::string::npos) << logger->text();

  EXPECT_NE(tls::rsa_in_file(chain.chain, true).find("signed with RSA"), std::string::npos);
  EXPECT_NE(tls::rsa_in_file(rsa_cert()).find("RSA key"), std::string::npos);
  EXPECT_TRUE(tls::rsa_in_file(ec_cert(), true).empty());
}

// A cluster file holds ML-DSA-65 and nothing else (Decisions, 2026-12-24): the first certificate that is not is named,
// with what it is, and RSA is named as refused. A file that cannot be read is left to whatever loads it.
TEST(TlsPolicyTest, AClusterFileThatIsNotMlDsa65IsNamed) {
  const auto root = std::filesystem::temp_directory_path() / ("athenasip-cluster-file-" + std::to_string(::getpid()));
  ASSERT_TRUE(athenasip::ca::init(root.string()).ok);
  ASSERT_TRUE(athenasip::ca::issue_node(root.string(), "node-a", {}).ok);

  EXPECT_EQ(tls::not_cluster_grade((root / "ca.crt").string()), "");
  EXPECT_EQ(tls::not_cluster_grade((root / "node-a.crt").string()), "");
  EXPECT_NE(tls::not_cluster_grade(ec_cert()).find("EC key"), std::string::npos) << tls::not_cluster_grade(ec_cert());
  EXPECT_NE(tls::not_cluster_grade(rsa_cert()).find("RSA is refused"), std::string::npos) << tls::not_cluster_grade(rsa_cert());
  EXPECT_EQ(tls::not_cluster_grade((root / "missing.crt").string()), "");

  std::error_code ignored;
  std::filesystem::remove_all(root, ignored);
}

// The cluster's authority is never RSA, so mutual TLS will not trust one.
TEST(TlsPolicyTest, MutualTlsRefusesAnRsaAuthority) {
  auto logger = std::make_shared<MockLogger>();

  ssl::context rsa(ssl::context::tls_server);
  EXPECT_FALSE(servers::require_peer_certificates(logger, rsa, rsa_cert()));

  ssl::context ec(ssl::context::tls_server);
  EXPECT_TRUE(servers::require_peer_certificates(logger, ec, ca_cert()));
}

// A peer presenting an RSA certificate is refused, even one the cluster's authority signed.
TEST(TlsPolicyTest, MutualTlsRefusesAPeerWithAnRsaCertificate) {
  auto logger = std::make_shared<MockLogger>();

  ssl::context server(ssl::context::tls_server);
  ASSERT_TRUE(servers::load_tls_certificates(logger, server, ec_cert(), ec_key()));
  ASSERT_TRUE(servers::require_peer_certificates(logger, server, ca_cert()));

  ssl::context rsa_peer(ssl::context::tls_client);
  plain_server(rsa_peer, rsa_cert(), rsa_key());
  rsa_peer.load_verify_file(ca_cert());
  rsa_peer.set_verify_mode(ssl::verify_peer);
  EXPECT_FALSE(handshake(server, rsa_peer).ok());

  ssl::context ec_peer(ssl::context::tls_client);
  plain_server(ec_peer, ec_cert(), ec_key());
  ec_peer.load_verify_file(ca_cert());
  ec_peer.set_verify_mode(ssl::verify_peer);
  EXPECT_TRUE(handshake(server, ec_peer).ok());
}

// The node's clients refuse a server whose certificate is RSA, though a trusted authority signed it.
TEST(TlsPolicyTest, AClientRefusesAnRsaServer) {
  ssl::context rsa_server(ssl::context::tls_server);
  plain_server(rsa_server, rsa_cert(), rsa_key());
  ssl::context client(ssl::context::tls_client);
  node_client(client);

  const auto refused =
      handshake(rsa_server, client, [](auto& stream) { stream.set_verify_callback(tls::refusing_rsa(ssl::host_name_verification("localhost"))); });
  EXPECT_FALSE(refused.ok());

  ssl::context ec_server(ssl::context::tls_server);
  plain_server(ec_server, ec_cert(), ec_key());
  const auto accepted =
      handshake(ec_server, client, [](auto& stream) { stream.set_verify_callback(tls::refusing_rsa(ssl::host_name_verification("localhost"))); });
  EXPECT_TRUE(accepted.ok()) << accepted.client.message();
}

// The chain check refuses an RSA certificate by itself, whatever signatures the connection would agree to.
TEST(TlsPolicyTest, TheChainCheckRefusesRsaOnItsOwn) {
  ssl::context rsa_server(ssl::context::tls_server);
  plain_server(rsa_server, rsa_cert(), rsa_key());
  ssl::context client(ssl::context::tls_client);
  node_client(client);

  const auto refused = handshake(rsa_server, client, [](auto& stream) {
    ASSERT_TRUE(tls::permit_rsa(stream.native_handle()));
    stream.set_verify_callback(tls::refusing_rsa(ssl::host_name_verification("localhost")));
  });
  EXPECT_FALSE(refused.ok());
}

// A named exception accepts that one far end's RSA certificate, and still only with ECDHE.
TEST(TlsPolicyTest, AnExceptionAcceptsRsaOnThatConnectionOnly) {
  ssl::context rsa_server(ssl::context::tls_server);
  plain_server(rsa_server, rsa_cert(), rsa_key());
  ssl::context client(ssl::context::tls_client);
  node_client(client);

  const auto accepted = handshake(rsa_server, client, [](auto& stream) {
    ASSERT_TRUE(tls::permit_rsa(stream.native_handle()));
    stream.set_verify_callback(tls::refusing_rsa(ssl::host_name_verification("localhost"), true));
  });
  EXPECT_TRUE(accepted.ok()) << accepted.client.message();

  // A server offering only RSA key transport, which recorded traffic would rest on, is not agreed with.
  ssl::context static_rsa(ssl::context::tls_server);
  plain_server(static_rsa, rsa_cert(), rsa_key());
  SSL_CTX_set_max_proto_version(static_rsa.native_handle(), TLS1_2_VERSION);
  ASSERT_EQ(SSL_CTX_set_cipher_list(static_rsa.native_handle(), "AES128-GCM-SHA256:AES256-GCM-SHA384"), 1);
  const auto refused = handshake(static_rsa, client, [](auto& stream) {
    ASSERT_TRUE(tls::permit_rsa(stream.native_handle()));
    stream.set_verify_callback(tls::refusing_rsa(ssl::host_name_verification("localhost"), true));
  });
  EXPECT_FALSE(refused.ok());
}

// A listener's TLS 1.2 is ECDHE with AEAD: a client offering only CBC suites, or TLS 1.1, is not served.
TEST(TlsPolicyTest, AListenerSpeaksTls12OnlyWithEcdheAndAead) {
  auto logger = std::make_shared<MockLogger>();
  ssl::context server(ssl::context::tls_server);
  ASSERT_TRUE(servers::load_tls_certificates(logger, server, ec_cert(), ec_key()));

  ssl::context cbc(ssl::context::tls_client);
  SSL_CTX_set_max_proto_version(cbc.native_handle(), TLS1_2_VERSION);
  ASSERT_EQ(SSL_CTX_set_cipher_list(cbc.native_handle(), "ECDHE-ECDSA-AES128-SHA256:ECDHE-ECDSA-AES128-SHA"), 1);
  EXPECT_FALSE(handshake(server, cbc).ok());

  ssl::context old(ssl::context::tls_client);
  SSL_CTX_set_min_proto_version(old.native_handle(), TLS1_VERSION);
  SSL_CTX_set_max_proto_version(old.native_handle(), TLS1_1_VERSION);
  SSL_CTX_set_security_level(old.native_handle(), 0);
  EXPECT_FALSE(handshake(server, old).ok());

  ssl::context aead(ssl::context::tls_client);
  SSL_CTX_set_max_proto_version(aead.native_handle(), TLS1_2_VERSION);
  ASSERT_EQ(SSL_CTX_set_cipher_list(aead.native_handle(), "ECDHE-ECDSA-AES128-GCM-SHA256"), 1);
  const auto served = handshake(server, aead);
  EXPECT_TRUE(served.ok()) << served.server.message() << " / " << served.client.message();
}

// An exception names hosts exactly, or a domain and what is under it; nothing that merely ends the same way.
TEST(TlsPolicyTest, AnExceptionNamesHostsExactlyOrByDomain) {
  tls::RsaExceptions exceptions;
  exceptions.hosts = {"api.push.apple.com", ".push.services.mozilla.com"};

  EXPECT_TRUE(exceptions.allows("api.push.apple.com"));
  EXPECT_FALSE(exceptions.allows("evil-api.push.apple.com"));
  EXPECT_FALSE(exceptions.allows("push.apple.com"));
  EXPECT_TRUE(exceptions.allows("updates.push.services.mozilla.com"));
  EXPECT_TRUE(exceptions.allows("push.services.mozilla.com"));
  EXPECT_FALSE(exceptions.allows("evilpush.services.mozilla.com"));
  EXPECT_FALSE(tls::RsaExceptions{}.allows("api.push.apple.com"));
}
