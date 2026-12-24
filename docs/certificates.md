# AthenaSIP - Certificates

A node uses certificates in two places:

- **For clients**: phones on TLS, browsers on secure WebSocket, and the admin listener on
  HTTPS. These need a certificate the clients already trust, from a public authority.
- **For the cluster**: nodes talk SIP to each other over mutual TLS, under an authority
  the cluster makes for itself.

## No RSA

RSA is refused, of any key length, as possibly broken. A listener does not start on an RSA
certificate or key, or on a chain holding an RSA certificate or one signed with RSA (a
cross-certificate from an RSA root: leave it out of the chain file). The cluster's
authority and certificates, and what Redis, an MQTT broker and the other nodes present,
are refused the same way. For clients use an EC key: P-256 is what certbot makes by default.
The cluster's own certificates are ML-DSA-65 and nothing else
([Certificates for a cluster](#certificates-for-a-cluster)).

TLS 1.2 is offered only with ECDHE and AES-GCM or ChaCha20-Poly1305, so a session's key
never rests on a certificate's key, and TLS 1.3 is preferred.

Some services this node reaches serve nothing but RSA, and are accepted as named
exceptions, each warned of at startup and by `athenasip --check`:

| Service | What is accepted |
|---|---|
| APNs | Apple's RSA certificates on `api.push.apple.com` and `api.sandbox.push.apple.com` |
| Web Push to Firefox | Mozilla's RSA certificates on `*.push.services.mozilla.com` |
| FCM | The RSA key Google issues for the service account, which FCM requires to sign the sign-in. Google's servers are ECDSA and held to it. |
| A trunk with `tls_allow_rsa: true` | Its carrier's RSA certificate, for that trunk only, warned at each connection too |

Chrome's and Apple's Web Push serve ECDSA and are held to it.

### Old Android clients

A Let's Encrypt chain with no RSA in it ends at ISRG Root X2, the ECDSA root. Android trusts that
root only from Android 14; Android 7 to 13 trust only ISRG Root X1, which reaches the ECDSA chain
through an RSA cross-certificate that the chain no longer carries. So on Android 13 and earlier a
client using the system's roots refuses the node ("Trust anchor for certification path not
found"): an old phone's browser opening the console, or a softphone over TLS or WSS.
Browsers that ship their own roots (Chrome, Firefox) and every other current platform are
unaffected. A client of your own can trust ISRG Root X2 beside the system's roots, as AthenaPhone
does with a network security config pinned to its fingerprint; for anyone else's, an Android 14
device is the fix.

## Certificates for clients

| Listener | Keys | Without its own |
|---|---|---|
| SIP over TLS | `tls.cert_pem_filename`, `tls.key_pem_filename` | Required when `tls` is enabled |
| Secure WebSocket, `websocket.tls: true` | `websocket.cert_pem_filename`, `websocket.key_pem_filename` | The `tls` section's |
| Secure WebSocket, `websocket.secure_port` | `websocket.cert_pem_filename`, `websocket.key_pem_filename` | The `tls` section's |
| Admin API and console over HTTPS (`http.tls.enable`) | `http.tls.cert_pem_filename`, `http.tls.key_pem_filename` | The `tls` section's |

Each is a PEM file. The certificate file may hold the whole chain, the server certificate
first, and must name the host name clients connect to.

### From a public authority

Clients, and browsers especially, accept only a certificate from an authority they
already trust. [Let's Encrypt](https://letsencrypt.org/) issues them free. With
[certbot](https://certbot.eff.org/), for `sip.example.com`:

```sh
certbot certonly --standalone -d sip.example.com
```

```yaml
tls:
  enable: true
  port: 5061
  cert_pem_filename: /etc/athenasip/tls/fullchain.pem
  key_pem_filename: /etc/athenasip/tls/privkey.pem

websocket:
  port: 9443
  tls: true
  cert_pem_filename: /etc/athenasip/tls/fullchain.pem
  key_pem_filename: /etc/athenasip/tls/privkey.pem

http:
  port: 8080
  tls:
    enable: true      # HTTPS on 8443, with the tls section's files
```

Use `fullchain.pem`, not `cert.pem`: without the intermediate certificate many clients
refuse the connection. The certificate is an EC one: certbot makes ECDSA keys by default
since 2.0, and `--key-type ecdsa` says so on an older one. certbot keeps its files readable by root only, and the systemd unit
runs the node as the `athenasip` user, so copy the two files somewhere that user can read
them, as above, from a certbot deploy hook. The node reads certificates when it starts:
restart it after each renewal.

`athenasip --check` loads every certificate a listener needs and reports each.

### The snakeoil certificate

`tls/` holds a certificate and a certificate authority for trying TLS and WSS on a test
machine. Their private keys are in the repository, so anyone can impersonate a node using
them: never use them on a node others can reach. Clients refuse them unless told to
trust `tls/ca/snakeca.crt`. `tls/generate.sh` makes them again.

## Certificates for a cluster

Each node holds a certificate signed by the cluster's own certificate authority and
trusts only what that authority signed. AthenaSIP makes both; no `openssl` commands are
needed. [Running a cluster](clustering.md) is the whole setup.

The authority and the certificates are ML-DSA-65 (FIPS 204), a post-quantum signature, and
nodes agree their session keys with a post-quantum hybrid. A node refuses any other kind of
certificate here, and says which file holds it. A cluster made by an earlier release has P-256
ones: see [Moving a cluster from P-256](#moving-a-cluster-from-p-256).

### Make the authority, once

```sh
athenasip --ca-init
```

This writes `ca.key` and `ca.crt` to `~/.athenasip/ca`, or to `--ca-dir PATH`. Anyone
holding `ca.key` can make a certificate every node will trust: keep it on one machine,
backed up. It is written readable by its owner only. `--ca-init` refuses to overwrite an
existing authority, because that would orphan every certificate it signed.

### Issue each node its certificate

```sh
athenasip --ca-node node-a --san 10.101.1.20 --san node-a.example.com
```

This writes `node-a.key` and `node-a.crt` beside the authority. The certificate always
names the node ID, `node-a`; give a `--san` for every other address and host name another
node reaches this one by. An address is written as an IP name and anything else as a DNS
name, as peers check them. `--replace` issues again over an
existing certificate, to renew it or change its names.

Copy `ca.crt`, `node-a.crt` and `node-a.key` to node A. `ca.key` stays where it is.

### Use them

```yaml
peers:
  enable: true
  listen:
    address: 0.0.0.0
    port: 5062
    advertise: node-a.internal
  tls:
    ca: /etc/athenasip/cluster/ca.crt
    certificate: /etc/athenasip/cluster/node-a.crt
    key: /etc/athenasip/cluster/node-a.key
```

Until 2026-11-30 this section was `cluster:`, with `address`, `port` and `advertise` beside the
files and the certificate as `cert`. Those keys are still read, each with a warning naming its new
place, where there is no `peers:` section; move them. `cluster:` is to be Dannan's node's, for the
in-process datastore and bus.

This is the inter-node listener. A peer must present a certificate the cluster CA
signed. The same files are used for the connections this node opens to its peers, where
the peer's certificate must also name the address that was dialled. A node with
`peers.enable` set and any of the three files missing refuses to start.

`listen.advertise` is the name or address this node tells its peers to dial. It must be one the
node's certificate carries (`--san`). It defaults to `listen.address`, or to
`sip.public_address` where that is `0.0.0.0`.

`athenasip --check` verifies the certificates and tries the other nodes.

### Moving a cluster from P-256

Releases up to 0.14 made the cluster's authority and certificates with P-256 keys, which later ones
refuse: a node with `peers.enable` set does not start on them, and `athenasip --check` names the
file. The old authority cannot be converted, so make a new one beside it, with the new release, and
a certificate for every node:

```sh
athenasip --ca-dir ~/.athenasip/ca-mldsa --ca-init
athenasip --ca-dir ~/.athenasip/ca-mldsa --ca-node node-a --san 10.101.1.20 --san node-a.example.com
athenasip --ca-dir ~/.athenasip/ca-mldsa --ca-node node-b --san 10.101.1.21 --san node-b.example.com
```

Give each node the same `--san` names as before. Nodes under the two authorities cannot reach each
other, so do the whole cluster in one maintenance window: copy the new `ca.crt`, certificate and key
to every node, upgrade each, run `athenasip --check`, and restart it. Phones, browsers and trunks
use other certificates and are not affected. Once every node is moved, delete the old `ca.key`.

### What is made

| | Authority | Node |
|---|---|---|
| Key | ML-DSA-65 | ML-DSA-65 |
| Lifetime | ten years | two years |
| Basic constraints | `CA:TRUE`, path length 0 | `CA:FALSE` |
| Usage | certificate and CRL signing | digital signature; server and client authentication |
