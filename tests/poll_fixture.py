"""Local WM-100 timing fixture. Serve synthetic responses only, for a bounded test.

Use the computer's LAN IPv4 as the first argument. The device must be pointed at
that address manually. No machine connection, NC content or audio transfer.
"""

import argparse
import ipaddress
import json
import socket
import struct
import time


def receive(sock, length):
    data = b""
    while len(data) < length:
        block = sock.recv(length - len(data))
        if not block:
            raise EOFError
        data += block
    return data


def response(moving):
    data = dict(
        mode=0, status=int(moving), feed=0, spindleTemp=25,
        spindleSpeed=12000 if moving else 0, toolInfo=dict(toolNo=1),
        program=dict(name="", curLine=0, totalLine=0, isFinish=False),
        originOffset=dict(index="G54", offset=[0] * 6), io=[], csType=0,
        feedRate=100, spindleRate=100, load=[0] * 7, MCS=[0] * 6, WCS=[0] * 6,
    )
    body = json.dumps(dict(action="RealTimeDataRes", data=data)).encode()
    return struct.pack("!I", len(body)) + body


def serve(ip, port, seconds):
    if not ip.is_private or ip.is_unspecified or ip.is_multicast:
        raise ValueError("Use the specific LAN address of the test computer")
    replies = [response(False), response(True)]
    until = time.monotonic() + seconds
    requests = 0
    sessions = 0
    with socket.socket() as server:
        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        server.bind((str(ip), port))
        server.listen(1)
        server.settimeout(0.5)
        print("ready", flush=True)
        while time.monotonic() < until:
            try:
                sock, _ = server.accept()
            except socket.timeout:
                continue
            with sock:
                sock.settimeout(3)
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                first = None
                try:
                    while time.monotonic() < until:
                        size, = struct.unpack("!I", receive(sock, 4))
                        if size > 128:
                            break
                        request = json.loads(receive(sock, size))
                        if request == {"action": "GetMachineInfoReq"}:
                            info = b'{"action":"GetMachineInfoRes","data":{"system":{"Sn":"TEST_ONLY01"}}}'
                            sock.sendall(struct.pack("!I",len(info)) + info)
                            continue
                        if request != {"action": "RealTimeDataReq"}:
                            break
                        now = time.monotonic()
                        if first is None:
                            first = now
                            sessions += 1
                        elapsed = now - first
                        # No program or line, so the board won't archive a fake job.
                        moving = sessions == 1 and 7 <= elapsed < 16
                        sock.sendall(replies[moving])
                        requests += 1
                        print(sessions, "%.6f" % elapsed, int(moving), flush=True)
                except (EOFError, ValueError, OSError):
                    pass
        print("end", sessions, requests)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("address", type=ipaddress.IPv4Address)
    parser.add_argument("--port", default=30002, type=int)
    parser.add_argument("--seconds", default=180, type=int)
    args = parser.parse_args()
    serve(args.address, args.port, args.seconds)
