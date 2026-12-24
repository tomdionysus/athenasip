#!/usr/bin/env python3
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# The media half of the DTMF scenarios, which sipp has no way to assert on.
#
#   dtmf.py capture <file> [digit [tones|<payload type>]]
#                                                   writes a capture for sipp's play_pcap_audio: three seconds of
#                                                   PCMA silence, with one key press after the first when a digit is
#                                                   given: an RFC 4733 event, 101 unless told, or its tones
#   dtmf.py listen <address> <port> <events|tones> [digits]
#                                                   takes RTP until SIGTERM, then exits 0 if audio came and exactly
#                                                   those digits (none when not given) were heard that way, and none
#                                                   the other

import math
import signal
import socket
import struct
import sys

PCMA = 8
EVENT = 101  # telephone-event's payload type in what the scenarios send; one rtpengine offers has a number of its own
DIGITS = "0123456789*#ABCD"  # RFC 4733 3.2: the event codes 0 to 15
FRAME = 160  # 20 ms at 8000 Hz
ROWS, COLUMNS = (697, 770, 852, 941), (1209, 1336, 1477, 1633)  # ITU-T Q.23, in Hz
KEYS = "123A456B789C*0#D"


def rtp_stream(digit, sent_as):
    """(seconds, RTP packet) in the order they are sent."""
    sequence = 0

    def packet(payload_type, marker, timestamp, payload):
        nonlocal sequence
        sequence += 1
        return struct.pack("!BBHII", 0x80, marker << 7 | payload_type, sequence, timestamp, 0x41544845) + payload

    frame = 0
    while frame < 150:
        if digit and sent_as == "tones" and 50 <= frame < 58:
            yield frame * 0.02, packet(PCMA, 0, frame * FRAME, key_tones(digit, (frame - 50) * FRAME))
            frame += 1
            continue
        if digit and frame == 50:
            # RFC 4733 2.5.1: one timestamp for the event, a growing duration, and the end sent three times.
            code, start = DIGITS.index(digit), frame * FRAME
            for i in range(1, 6):
                yield (frame + i) * 0.02, packet(int(sent_as), i == 1, start, struct.pack("!BBH", code, 10, i * FRAME))
            for _ in range(3):
                yield (frame + 6) * 0.02, packet(int(sent_as), 0, start, struct.pack("!BBH", code, 0x80 | 10, 6 * FRAME))
            frame += 7
            continue
        yield frame * 0.02, packet(PCMA, frame == 0, frame * FRAME, b"\xd5" * FRAME)
        frame += 1


def capture(path, digit="", sent_as=EVENT):
    with open(path, "wb") as out:
        out.write(struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, 1))
        for at, rtp in rtp_stream(digit, sent_as):
            udp = struct.pack("!HHHH", 6000, 6000, 8 + len(rtp), 0) + rtp
            ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(udp), 0, 0, 64, 17, 0, b"\x7f\0\0\1", b"\x7f\0\0\1")
            frame = b"\0" * 12 + b"\x08\x00" + ip + udp
            out.write(struct.pack("<IIII", int(at), round(at % 1 * 1000000), len(frame), len(frame)) + frame)
    return 0


def linear(byte):
    """One A-law byte as a linear sample (ITU-T G.711)."""
    byte ^= 0x55
    value, segment = (byte & 0x0F) << 4, (byte & 0x70) >> 4
    value = value + 8 if segment == 0 else (value + 0x108) << (segment - 1)
    return value if byte & 0x80 else -value


A_LAW = {byte: linear(byte) for byte in range(256)}


def key_tones(digit, start):
    """One frame of a key's two tones, each at -9 dBm0 or so, from this sample of them on."""
    row, column = divmod(KEYS.index(digit), 4)
    turns = [2 * math.pi * hz / 8000 for hz in (ROWS[row], COLUMNS[column])]
    samples = [sum(8000 * math.sin(turn * i) for turn in turns) for i in range(start, start + FRAME)]
    return bytes(min(A_LAW, key=lambda byte: abs(A_LAW[byte] - sample)) for sample in samples)


def tone(payload):
    """The key whose two tones carry most of this audio, or None."""
    samples = [linear(byte) for byte in payload]
    power = sum(sample * sample for sample in samples)
    if len(samples) < FRAME or power / len(samples) < 100 * 100:
        return None

    def share(hz):
        turn = 2 * math.pi * hz / 8000
        real = sum(sample * math.cos(turn * i) for i, sample in enumerate(samples))
        imaginary = sum(sample * math.sin(turn * i) for i, sample in enumerate(samples))
        return 2 * (real * real + imaginary * imaginary) / (len(samples) * power)

    rows, columns = [share(hz) for hz in ROWS], [share(hz) for hz in COLUMNS]
    if max(rows) < 0.3 or max(columns) < 0.3:
        return None
    return KEYS[4 * rows.index(max(rows)) + columns.index(max(columns))]


def listen(address, port, heard_as, expected=""):
    stopped = False

    def stop(*_):
        nonlocal stopped
        stopped = True

    signal.signal(signal.SIGTERM, stop)
    listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    listener.bind((address, int(port)))
    listener.settimeout(0.2)
    packets, events, tones, sounding = {}, {}, "", None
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
        if payload_type >= 96 and len(payload) >= 4 and payload[0] < len(DIGITS):
            events.setdefault(data[4:12], DIGITS[payload[0]])
        if payload_type == PCMA:
            key = tone(payload)
            if key and key != sounding:
                tones += key
            sounding = key
    heard = {"events": "".join(events.values()), "tones": tones}
    wanted = {"events": "", "tones": "", heard_as: expected}
    print(f"packets by payload type {packets}; heard {heard}, expected {wanted}", flush=True)
    return 0 if packets.get(PCMA) and heard == wanted else 1


if __name__ == "__main__":
    sys.exit({"capture": capture, "listen": listen}[sys.argv[1]](*sys.argv[2:]))
