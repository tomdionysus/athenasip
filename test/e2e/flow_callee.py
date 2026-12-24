#!/usr/bin/env python3
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
#
"""A callee that is only reachable down the connection it registered over.

    flow_callee.py --host 172.32.0.11 --transport tcp --user bob --password bob-secret
    flow_callee.py --host 172.32.0.11 --transport ws  --user bob --password bob-secret

It registers over TCP or a WebSocket, keeps that connection, and answers one call on it:
200 to the INVITE, then it waits for the ACK and the BYE. Nothing listens at its Contact,
so a call reaches it down the flow or not at all, like a browser or a phone behind NAT.
sipp cannot do this: it registers in one run and listens in another.

With --instance and --second-host it is one client with a flow to each of two nodes (RFC 5626),
and the call must arrive once, down the flow --expect-flow names.

Exit status 0 when the whole call was seen, 1 otherwise. Standard library only; the
transports are test/interop/smoke.py's.
"""

import argparse
import os
import queue
import sys
import threading
import time
import uuid

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "interop"))

from smoke import CRLF, Stream, authorization_for, connect, header, parse_challenge, register_message, status_of  # noqa: E402


class BodyStream(Stream):
    """Reads the body Content-Length declares; smoke.py's Stream frames by the blank line."""

    def receive(self):
        while True:
            # A CRLF keep-alive answer (RFC 5626 4.4.1) is not the start of a message.
            self._buffer = self._buffer.lstrip(b"\r\n")

            if b"\r\n\r\n" in self._buffer:
                head, rest = self._buffer.split(b"\r\n\r\n", 1)
                text = head.decode(errors="replace") + CRLF + CRLF
                length = int(header(text, "Content-Length") or header(text, "l") or 0)

                if len(rest) >= length:
                    self._buffer = rest[length:]
                    return text + rest[:length].decode(errors="replace")

            chunk = self._socket.recv(65535)
            if not chunk:
                raise ConnectionError("closed before a whole message arrived")
            self._buffer += chunk


def headers_named(message, name):
    """Every value of a header, in order."""
    values = []
    for line in message.split(CRLF):
        if not line:
            break
        if line.lower().startswith(name.lower() + ":"):
            values.append(line.split(":", 1)[1].strip())
    return values


def method_of(message):
    first = message.split(CRLF, 1)[0]
    return "" if first.startswith("SIP/2.0") else first.split(" ", 1)[0]


def response_to(request, code, reason, contact=None, body=""):
    lines = [f"SIP/2.0 {code} {reason}"]
    lines += [f"Via: {value}" for value in headers_named(request, "Via")]
    lines += [f"Record-Route: {value}" for value in headers_named(request, "Record-Route")]
    lines.append(f"From: {header(request, 'From')}")

    to = header(request, "To")
    lines.append(f"To: {to}" if "tag=" in to else f"To: {to};tag=flow-callee")

    lines.append(f"Call-ID: {header(request, 'Call-ID')}")
    lines.append(f"CSeq: {header(request, 'CSeq')}")
    if contact:
        lines.append(f"Contact: <{contact}>")
    if body:
        lines.append("Content-Type: application/sdp")
    lines += [f"Content-Length: {len(body)}", "", body]
    return CRLF.join(lines)


class Flow:
    """One registration and the connection it was made over."""

    def __init__(self, args, host, reg_id, instance):
        self.args = argparse.Namespace(**{**vars(args), "host": host})
        self.reg_id = reg_id

        self.stream = connect(self.args, args.transport)
        if args.transport == "tcp":
            self.stream = BodyStream(self.stream._socket, "tcp")

        # A WebSocket client's Contact names nothing reachable, on purpose (RFC 7118 section 5).
        self.local = self.stream.local() if args.transport == "tcp" else f"{uuid.uuid4().hex[:12]}.invalid"
        self.contact = f"sip:{args.user}@{self.local};transport={args.transport}"

        # RFC 5626 4.2: the instance and the reg-id make the registration a flow of one client.
        self.outbound = {}
        if instance:
            self.outbound = {"contact_parameters": f';+sip.instance="<{instance}>";reg-id={reg_id}', "supported": "outbound, path"}

    def _register(self, call_id, cseq, authorization=None):
        branch = f"z9hG4bK{uuid.uuid4().hex[:12]}"
        self.stream.send(register_message(self.args, self.args.transport, branch, call_id, cseq, self.local, authorization, **self.outbound))
        return self.stream.receive()

    def register(self):
        call_id = f"flow-callee-{uuid.uuid4().hex[:12]}"

        challenged = self._register(call_id, 1)
        if status_of(challenged) != 401:
            print(f"REGISTER was answered {status_of(challenged)}, not challenged", flush=True)
            return False

        challenge = parse_challenge(header(challenged, "WWW-Authenticate"))
        registered = self._register(call_id, 2, authorization_for(self.args, challenge, f"sip:{self.args.realm}"))
        if status_of(registered) != 200:
            print(f"REGISTER was refused: {status_of(registered)}", flush=True)
            return False
        self.registered = registered

        print(f"registered flow {self.reg_id} with {self.args.host} over {self.args.transport} from {self.stream.local()}", flush=True)
        return True

    def read_into(self, inbox):
        """Reads the connection on a thread of its own; what ends the reading is put last."""

        def read():
            try:
                while True:
                    inbox.put((self, self.stream.receive()))
            except Exception as error:  # noqa: BLE001 - handed to the main thread
                inbox.put((self, error))

        threading.Thread(target=read, daemon=True).start()

    def answer(self, invite, code):
        if code != 200:
            self.stream.send(response_to(invite, code, "Busy Here" if code == 486 else "Refused"))
            return

        # Answer in kind when there was an offer. No media is sent: this tests signalling.
        host = self.stream.local().rsplit(":", 1)[0]
        body = ""
        if "application/sdp" in (header(invite, "Content-Type") or ""):
            body = CRLF.join(["v=0", f"o=bob 1 1 IN IP4 {host}", "s=-", f"c=IN IP4 {host}", "t=0 0", "m=audio 40000 RTP/AVP 8", "a=rtpmap:8 PCMA/8000", ""])
        self.stream.send(response_to(invite, 200, "OK", self.contact, body))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", required=True)
    parser.add_argument("--bind", help="the address to connect from")
    parser.add_argument("--transport", choices=["tcp", "ws"], required=True)
    parser.add_argument("--realm", default="example.com")
    parser.add_argument("--user", required=True)
    parser.add_argument("--password", required=True)
    parser.add_argument("--sip-port", type=int, default=5060)
    parser.add_argument("--ws-port", type=int, default=9500)
    parser.add_argument("--ws-path", default="/")
    parser.add_argument("--timeout", type=float, default=30)
    parser.add_argument("--instance", help="the client's +sip.instance, a URN; given, it registers for outbound (RFC 5626)")
    parser.add_argument("--second-host", help="a second node, for a second flow (reg-id 2) registered after the first")
    parser.add_argument("--close-second", action="store_true", help="close the second flow once registered, without taking its binding away")
    parser.add_argument("--answer", type=int, default=200, help="the final response to the INVITE")
    parser.add_argument("--expect-flow", type=int, default=1, help="the reg-id of the flow the call must arrive on")
    args = parser.parse_args()

    if args.second_host and not args.instance:
        parser.error("--second-host needs --instance: two flows are one client only by its instance")
    if args.close_second and not args.second_host:
        parser.error("--close-second needs --second-host")

    flows = [Flow(args, args.host, 1, args.instance)]
    if not flows[0].register():
        return 1

    if args.second_host:
        # Bindings are dated to the second, and the latest registered is tried first.
        time.sleep(2)
        flows.append(Flow(args, args.second_host, 2, args.instance))
        if not flows[1].register():
            return 1
        if args.close_second:
            flows.pop().stream.close()
            print("closed flow 2", flush=True)

    inbox = queue.Queue()
    for flow in flows:
        flow.read_into(inbox)
    print("ready", flush=True)

    seen = []
    wait = args.timeout
    while True:
        try:
            flow, message = inbox.get(timeout=wait)
        except queue.Empty:
            break
        if isinstance(message, Exception):
            raise message

        method = method_of(message)
        if not method:
            continue

        seen.append((flow.reg_id, method))
        print(f"< flow {flow.reg_id}: {message.split(CRLF, 1)[0]}", flush=True)

        if method == "INVITE":
            flow.answer(message, args.answer)
        elif method == "ACK" and args.answer != 200:
            # Refused. A second INVITE, on either flow, would come at once.
            wait = 5
        elif method == "BYE":
            flow.stream.send(response_to(message, 200, "OK"))
            break
        elif method not in ("ACK", "CANCEL"):
            flow.stream.send(response_to(message, 200, "OK"))

    for flow in flows:
        flow.stream.close()

    expected = ["INVITE", "ACK"] + (["BYE"] if args.answer == 200 else [])
    if seen == [(args.expect_flow, method) for method in expected]:
        print(f"the call arrived down flow {args.expect_flow}, once: {', '.join(expected)}", flush=True)
        return 0

    print(f"not the call that was expected: {seen}", flush=True)
    return 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:  # noqa: BLE001 - whatever it was, the harness wants to read it
        print(f"failed: {error}", flush=True)
        sys.exit(1)
