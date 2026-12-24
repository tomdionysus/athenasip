#!/usr/bin/env python3
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
#
"""A callee that is asleep until a push wakes it, and the Web Push service that wakes it.

    push_callee.py --host 127.31.0.10 --bind 127.31.0.20 --user fay --password fay-secret \\
        --certificate push.pem --key push.key

It registers over TCP for Web Push (RFC 8599), its pn-prid being a URL of the HTTPS server it
runs itself, and closes the connection, as a phone does that has put its application to sleep.
A call must then bring one push to that URL. It checks the push as a push service would (RFC 8030,
RFC 8292), registers again over a new connection, and answers the call that was held for it there.

With --never-wake it takes the push and stays asleep.

Exit status 0 when all of that was seen, 1 otherwise. The standard library, and the openssl command
for the one thing it lacks, an ECDSA signature check.
"""

import argparse
import base64
import http.server
import json
import os
import queue
import re
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import uuid

from flow_callee import Flow, method_of, response_to
from smoke import CRLF, header

# RFC 5480 2.1.1: what precedes the uncompressed point in a P-256 SubjectPublicKeyInfo.
P256_KEY_PREFIX = bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d030107034200")


def base64url(text):
    return base64.urlsafe_b64decode(text + "=" * (-len(text) % 4))


def der_integer(raw):
    value = raw.lstrip(b"\0") or b"\0"
    if value[0] & 0x80:
        value = b"\0" + value
    return bytes([0x02, len(value)]) + value


def es256_verifies(point, signature, signed, directory):
    """RFC 7518 3.4: the signature is r and s end to end; openssl takes them as DER."""
    if len(point) != 65 or point[0] != 0x04 or len(signature) != 64:
        return False

    integers = der_integer(signature[:32]) + der_integer(signature[32:])
    key = base64.encodebytes(P256_KEY_PREFIX + point).decode()

    with tempfile.TemporaryDirectory(dir=directory) as work:
        key_file, signature_file = os.path.join(work, "key.pem"), os.path.join(work, "signature.der")
        with open(key_file, "w", encoding="ascii") as out:
            out.write(f"-----BEGIN PUBLIC KEY-----\n{key}-----END PUBLIC KEY-----\n")
        with open(signature_file, "wb") as out:
            out.write(bytes([0x30, len(integers)]) + integers)

        command = ["openssl", "dgst", "-sha256", "-verify", key_file, "-signature", signature_file]
        return subprocess.run(command, input=signed, capture_output=True, check=False).returncode == 0


def faults_in(push, path, origin, vapid_key, directory):
    """What a push service would refuse the request for, or a call would suffer from."""
    faults = []

    if push["path"] != path:
        faults.append(f"it was sent to {push['path']}, not to the subscription {path}")
    if push["body"]:
        faults.append("it has a body, which nothing here encrypted (RFC 8291)")
    if not (push["headers"].get("TTL") or "").isdigit():
        faults.append("it has no TTL (RFC 8030 5.2)")
    if push["headers"].get("Urgency") != "high":
        faults.append(f"its Urgency is {push['headers'].get('Urgency')}, not high (RFC 8030 5.3)")

    # RFC 8292 3: vapid t=<token>, k=<the key it is signed with>.
    vapid = re.fullmatch(r"vapid t=([\w-]+)\.([\w-]+)\.([\w-]+), ?k=([\w-]+)", push["headers"].get("Authorization") or "")
    if not vapid:
        return faults + ["it has no VAPID authorization (RFC 8292 3)"]

    head, claims, signature, key = vapid.groups()
    if key != vapid_key:
        faults.append("its key is not the one the registration was given (RFC 8599 12)")
    if json.loads(base64url(head)).get("alg") != "ES256":
        faults.append("its token is not ES256 (RFC 8292 2)")
    if not es256_verifies(base64url(key), base64url(signature), f"{head}.{claims}".encode(), directory):
        faults.append("its token's signature does not verify (RFC 8292 2)")

    claimed = json.loads(base64url(claims))
    if claimed.get("aud") != origin:
        faults.append(f"its token is for {claimed.get('aud')}, not {origin} (RFC 8292 2)")
    if not 0 < claimed.get("exp", 0) - time.time() <= 24 * 3600:
        faults.append("its token has expired, or lasts over 24 hours (RFC 8292 2)")
    return faults


def push_service(args, pushes):
    """An HTTPS server that accepts every push and hands it over once it has answered."""

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            self.send_response(args.push_status)
            self.send_header("Content-Length", "0")
            self.end_headers()
            self.wfile.flush()
            pushes.put({"path": self.path, "headers": self.headers, "body": body})

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(args.certificate, args.key)
    server = http.server.ThreadingHTTPServer((args.bind, args.push_port), Handler)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()


class PushFlow(Flow):
    """A connection and the registration made over it, which asks to be woken at `subscription`."""

    def __init__(self, args, subscription):
        super().__init__(args, args.host, 1, None)
        self.early = []
        prid = urllib.parse.quote(subscription, safe="")
        self.outbound = {"uri_parameters": f";pn-provider=webpush;pn-prid={prid}", "expires": 3600}

    def _register(self, call_id, cseq, authorization=None):
        answer = super()._register(call_id, cseq, authorization)
        # The held call may come as soon as the binding is stored, before the 200 that says so.
        while method_of(answer):
            self.early.append(answer)
            answer = self.stream.receive()
        return answer

    def request(self):
        while True:
            message = self.early.pop(0) if self.early else self.stream.receive()
            if method_of(message):
                print(f"< {message.split(CRLF, 1)[0]}", flush=True)
                return message


def take_the_call(flow):
    """The whole call down this connection: INVITE to this contact, ACK, BYE."""
    invite = flow.request()
    if method_of(invite) != "INVITE" or f"@{flow.local}" not in invite.split(CRLF, 1)[0]:
        print(f"that is not an INVITE for {flow.local}", flush=True)
        return False
    flow.answer(invite, 200)

    for method in ("ACK", "BYE"):
        message = flow.request()
        if method_of(message) != method:
            print(f"that is not the {method}", flush=True)
            return False
    flow.stream.send(response_to(message, 200, "OK"))
    return True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", required=True)
    parser.add_argument("--bind", required=True, help="the address to connect from, and the push service's")
    parser.add_argument("--realm", default="example.com")
    parser.add_argument("--user", required=True)
    parser.add_argument("--password", required=True)
    parser.add_argument("--sip-port", type=int, default=5060)
    parser.add_argument("--push-port", type=int, default=8443)
    parser.add_argument("--push-status", type=int, default=201, help="what the push service answers")
    parser.add_argument("--certificate", required=True, help="the push service's, PEM, naming the address")
    parser.add_argument("--key", required=True)
    parser.add_argument("--timeout", type=float, default=30)
    parser.add_argument("--never-wake", action="store_true", help="take the push and stay asleep")
    args = parser.parse_args()
    args.transport = "tcp"

    pushes = queue.Queue()
    push_service(args, pushes)
    origin = f"https://{args.bind}:{args.push_port}"
    path = f"/push/{uuid.uuid4().hex}"

    asleep = PushFlow(args, origin + path)
    if not asleep.register():
        return 1

    # RFC 8599 5.4, 12: the node says that it will push, and with which key.
    capability = header(asleep.registered, "Feature-Caps") or ""
    vapid = re.search(r'\+sip\.vapid="([\w-]+)"', capability)
    if '+sip.pns="webpush"' not in capability or not vapid:
        print(f"the registration did not take push: Feature-Caps is '{capability}'", flush=True)
        return 1

    asleep.stream.close()
    time.sleep(1)
    print("ready", flush=True)

    try:
        push = pushes.get(timeout=args.timeout)
    except queue.Empty:
        print("no push came", flush=True)
        return 1

    print(f"pushed: {push['path']}", flush=True)
    faults = faults_in(push, path, origin, vapid.group(1), os.path.dirname(os.path.abspath(args.certificate)))
    for fault in faults:
        print(f"the push is wrong: {fault}", flush=True)

    if args.never_wake:
        # Longer than push.timeout: the node gives up in this time and must not push again.
        time.sleep(8)
        completed = True
    else:
        awake = PushFlow(args, origin + path)
        completed = awake.register() and take_the_call(awake)
        awake.stream.close()

    if not pushes.empty():
        print(f"pushed {pushes.qsize()} more times for one call", flush=True)
        return 1
    if faults or not completed:
        return 1

    print("pushed once, and stayed asleep" if args.never_wake else "woken by one push, and took the call", flush=True)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:  # noqa: BLE001 - whatever it was, the harness wants to read it
        print(f"failed: {error}", flush=True)
        sys.exit(1)
