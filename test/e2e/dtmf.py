#!/usr/bin/env python3
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# The media half of the DTMF scenarios, which sipp has no way to assert on.
#
#   dtmf.py capture <file> [digit]                  writes a capture for sipp's play_pcap_audio: three seconds of
#                                                   PCMA silence, with one RFC 4733 event after the first when a
#                                                   digit is given
#   dtmf.py listen <address> <port> [digits]        takes RTP until SIGTERM, then exits 0 if audio came and the
#                                                   events heard were exactly those digits (none when not given)

import signal
import socket
import struct
import sys

PCMA = 8
EVENT = 101  # telephone-event's payload type in every description the scenarios send
DIGITS = "0123456789*#ABCD"  # RFC 4733 3.2: the event codes 0 to 15
FRAME = 160  # 20 ms at 8000 Hz


def rtp_stream(digit):
    """(seconds, RTP packet) in the order they are sent."""
    sequence = 0

    def packet(payload_type, marker, timestamp, payload):
        nonlocal sequence
        sequence += 1
        return struct.pack("!BBHII", 0x80, marker << 7 | payload_type, sequence, timestamp, 0x41544845) + payload

    frame = 0
    while frame < 150:
        if digit and frame == 50:
            # RFC 4733 2.5.1: one timestamp for the event, a growing duration, and the end sent three times.
            code, start = DIGITS.index(digit), frame * FRAME
            for i in range(1, 6):
                yield (frame + i) * 0.02, packet(EVENT, i == 1, start, struct.pack("!BBH", code, 10, i * FRAME))
            for _ in range(3):
                yield (frame + 6) * 0.02, packet(EVENT, 0, start, struct.pack("!BBH", code, 0x80 | 10, 6 * FRAME))
            frame += 7
            continue
        yield frame * 0.02, packet(PCMA, frame == 0, frame * FRAME, b"\xd5" * FRAME)
        frame += 1


def capture(path, digit=""):
    with open(path, "wb") as out:
        out.write(struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, 1))
        for at, rtp in rtp_stream(digit):
            udp = struct.pack("!HHHH", 6000, 6000, 8 + len(rtp), 0) + rtp
            ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(udp), 0, 0, 64, 17, 0, b"\x7f\0\0\1", b"\x7f\0\0\1")
            frame = b"\0" * 12 + b"\x08\x00" + ip + udp
            out.write(struct.pack("<IIII", int(at), round(at % 1 * 1000000), len(frame), len(frame)) + frame)
    return 0


def listen(address, port, expected=""):
    stopped = False

    def stop(*_):
        nonlocal stopped
        stopped = True

    signal.signal(signal.SIGTERM, stop)
    listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    listener.bind((address, int(port)))
    listener.settimeout(0.2)
    packets, events = {}, {}
    while not stopped:
        try:
            data = listener.recv(2048)
        except socket.timeout:
            continue
        if len(data) < 12 or data[0] >> 6 != 2:
            continue
        payload_type, payload = data[1] & 0x7F, data[12 + 4 * (data[0] & 0x0F):]
        packets[payload_type] = packets.get(payload_type, 0) + 1
        # One event is all the packets of one timestamp.
        if payload_type == EVENT and len(payload) >= 4 and payload[0] < len(DIGITS):
            events.setdefault(data[4:12], DIGITS[payload[0]])
    heard = "".join(events.values())
    print(f"packets by payload type {packets}; events heard '{heard}', expected '{expected}'", flush=True)
    return 0 if packets.get(PCMA) and heard == expected else 1


if __name__ == "__main__":
    sys.exit({"capture": capture, "listen": listen}[sys.argv[1]](*sys.argv[2:]))
