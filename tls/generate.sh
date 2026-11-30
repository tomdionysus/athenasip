#!/usr/bin/env bash
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# Regenerates the snakeoil CA and server certificate in this directory, and the RSA certificate the tests use to prove
# RSA is refused.
#
#   tls/generate.sh                                     the CA, the server certificate and the RSA one
#   tls/generate.sh --server-only --out DIR 10.0.0.5    a server certificate for an
#                                                       address the checked-in one does
#                                                       not name, signed by the same CA
#
# The second form is for a fixture reached on an address other than loopback. The CA is
# unchanged, so a client trusting tls/ca/snakeca.crt needs nothing new.
#
# For trying TLS and WSS without a certificate authority. Not for production: the
# private keys are in the repository.
#
# The certificates pass strict verification: the CA asserts keyCertSign (RFC 5280
# section 4.2.1.3), and the server certificate carries serverAuth, and clientAuth for the
# tests that present it as a peer in mutual TLS, and names every address a local test
# reaches it on.
#
# The keys are EC P-256: AthenaSIP refuses RSA wherever it or its operator chooses the keys (2026-11-30, on a complete
# classical break of RSA). rsa-test.cer and rsa-test.key, RSA 3072 and signed by the same CA, exist only for the tests
# that prove the refusal.
#
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CA_DIR="$HERE/ca"
OUT_DIR="$HERE"
SERVER_ONLY="no"
EXTRA_NAMES=()

while (( $# > 0 )); do
  case "$1" in
    --server-only) SERVER_ONLY="yes" ;;
    --out) shift; OUT_DIR="$1" ;;
    -*) echo "Unknown option: $1" >&2; exit 1 ;;
    *) EXTRA_NAMES+=("$1") ;;
  esac
  shift
done

DAYS_CA="${DAYS_CA:-3650}"
DAYS_CERT="${DAYS_CERT:-3650}"
SUBJECT_BASE="/C=XX/ST=State/L=City/O=AthenaSIP"

mkdir -p "$CA_DIR" "$OUT_DIR"

if [[ "$SERVER_ONLY" == "no" ]]; then
  echo "Certificate authority..."
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -sha256 -days "$DAYS_CA" -nodes \
    -keyout "$CA_DIR/snakeca.key" -out "$CA_DIR/snakeca.crt" \
    -subj "${SUBJECT_BASE}/OU=CA/CN=AthenaSIP Snakeoil CA" \
    -addext "basicConstraints=critical,CA:TRUE,pathlen:0" \
    -addext "keyUsage=critical,keyCertSign,cRLSign" \
    -addext "subjectKeyIdentifier=hash" 2>/dev/null
fi

echo "Server key and request..."
openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -sha256 -nodes \
  -keyout "$OUT_DIR/snakeoil.key" -out "$OUT_DIR/snakeoil.csr" \
  -subj "${SUBJECT_BASE}/CN=localhost" 2>/dev/null

# Every name a local test reaches this node by, plus any given on the command line.
names="DNS:localhost, DNS:athenasip.org, DNS:sip.athenasip.org, IP:127.0.0.1, IP:0:0:0:0:0:0:0:1"

for name in ${EXTRA_NAMES+"${EXTRA_NAMES[@]}"}; do
  # Verifiers match addresses and host names against different fields: IP: and DNS:.
  if [[ "$name" =~ ^[0-9]+(\.[0-9]+){3}$ || "$name" == *:* ]]; then
    names="${names}, IP:${name}"
  else
    names="${names}, DNS:${name}"
  fi
done

cat > "$OUT_DIR/snakeoil.v3.ext" <<EXT
basicConstraints = CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = serverAuth, clientAuth
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid,issuer
subjectAltName = ${names}
EXT

echo "Signing..."

# --server-only uses a random serial, so the checked-in CA serial file is not rewritten.
if [[ "$SERVER_ONLY" == "yes" ]]; then
  serial=(-set_serial "0x$(openssl rand -hex 8)")
else
  serial=(-CAcreateserial)
fi

openssl x509 -req -in "$OUT_DIR/snakeoil.csr" -sha256 -days "$DAYS_CERT" \
  -CA "$CA_DIR/snakeca.crt" -CAkey "$CA_DIR/snakeca.key" "${serial[@]}" \
  -extfile "$OUT_DIR/snakeoil.v3.ext" -out "$OUT_DIR/snakeoil.cer" 2>/dev/null

if [[ "$SERVER_ONLY" == "no" ]]; then
  echo "RSA test certificate..."
  openssl req -newkey rsa:3072 -sha256 -nodes \
    -keyout "$OUT_DIR/rsa-test.key" -out "$OUT_DIR/rsa-test.csr" \
    -subj "${SUBJECT_BASE}/CN=localhost" 2>/dev/null
  sed 's/^keyUsage = .*/keyUsage = critical,digitalSignature,keyEncipherment/' "$OUT_DIR/snakeoil.v3.ext" > "$OUT_DIR/rsa-test.v3.ext"
  openssl x509 -req -in "$OUT_DIR/rsa-test.csr" -sha256 -days "$DAYS_CERT" \
    -CA "$CA_DIR/snakeca.crt" -CAkey "$CA_DIR/snakeca.key" -set_serial "0x$(openssl rand -hex 8)" \
    -extfile "$OUT_DIR/rsa-test.v3.ext" -out "$OUT_DIR/rsa-test.cer" 2>/dev/null
  rm -f "$OUT_DIR/rsa-test.csr" "$OUT_DIR/rsa-test.v3.ext"
fi

echo
openssl verify -CAfile "$CA_DIR/snakeca.crt" "$OUT_DIR/snakeoil.cer"
openssl x509 -in "$OUT_DIR/snakeoil.cer" -noout -dates -ext subjectAltName
