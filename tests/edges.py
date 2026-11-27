"""Run the controlled BLAST loopback audit, including packet faults and bounds."""

import concurrent.futures
import hashlib
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

os.chdir(Path(__file__).resolve().parents[1])
MAX_UDP_PAYLOAD = 1472
FINAL_REPLIES_TO_DROP = 6


def endpoint():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 0))
    sock.settimeout(4)
    return sock

def start_receiver(output):
    with endpoint() as reservation:
        address = reservation.getsockname()
    receiver = subprocess.Popen(["./receiver", str(address[1]), str(output)])
    time.sleep(.15)
    return receiver, address

def proxy_case(label, data, rec_size, limit, disrupt=False):
    with tempfile.TemporaryDirectory() as tmp, endpoint() as relay:
        source, output = Path(tmp, "source"), Path(tmp, "output")
        source.write_bytes(data)
        receiver, address = start_receiver(output)
        relay.settimeout(.1)
        done = threading.Event()
        counts = dict(header_acks=0, final_replies=0, reordered=0,
                      duplicated=0, malformed=0, max_data=0, max_udp=0)
        blast_count = ((len(data) + rec_size - 1) // rec_size + limit - 1) // limit
        final = struct.pack("!BIH", 5, blast_count - 1, 0) if blast_count else None

        def forward():
            sender = held = None
            while not done.is_set():
                try:
                    packet, peer = relay.recvfrom(65535)
                except TimeoutError:
                    continue
                counts["max_udp"] = max(counts["max_udp"], len(packet))
                if peer == address:
                    if packet == b"\x02":
                        counts["header_acks"] += 1
                        if disrupt and counts["header_acks"] == 1:
                            continue
                    if packet == final:
                        counts["final_replies"] += 1
                        if disrupt and counts["final_replies"] <= FINAL_REPLIES_TO_DROP:
                            continue
                    relay.sendto(packet, sender)
                    continue
                sender = peer
                if packet[0] == 3:
                    counts["max_data"] = max(counts["max_data"], len(packet))
                    if disrupt and not counts["reordered"]:
                        if held is None:
                            held = packet
                            continue
                        relay.sendto(packet[:-1], address)
                        counts["malformed"] += 1
                        relay.sendto(packet, address)
                        relay.sendto(held, address)
                        relay.sendto(held, address)
                        counts["reordered"] += 1
                        counts["duplicated"] += 1
                        continue
                relay.sendto(packet, address)

        thread = threading.Thread(target=forward)
        thread.start()
        try:
            subprocess.run(["./sender", "127.0.0.1", str(relay.getsockname()[1]), str(source),
                            str(rec_size), str(limit)], check=True, timeout=28)
            assert receiver.wait(timeout=12) == 0
            assert output.read_bytes() == data
            assert counts["max_udp"] <= MAX_UDP_PAYLOAD, counts
            if disrupt:
                assert counts["header_acks"] == 2, counts
                assert counts["final_replies"] == FINAL_REPLIES_TO_DROP + 1, counts
                assert counts["max_data"] == 1034, counts
            print(f"{label}: PASS SHA-256={hashlib.sha256(data).hexdigest()} {counts}", flush=True)
        finally:
            done.set()
            thread.join()
            if receiver.poll() is None:
                receiver.terminate()
                receiver.wait()

def raw_case():
    data = bytes(range(256)) * 3 + b"tail"
    with tempfile.TemporaryDirectory() as tmp, endpoint() as client:
        output = Path(tmp, "output")
        receiver, address = start_receiver(output)
        client.connect(address)
        try:
            client.send(struct.pack("!BIHH", 1, len(data), 0, 200) + b"x\0")
            client.send(struct.pack("!BIHH", 1, len(data), 256, 199) + b"x\0")
            client.send(struct.pack("!BIHH", 1, len(data), 256, 10001) + b"x\0")
            client.send(struct.pack("!BIHH", 1, len(data), 256, 200) + b"x\0")
            assert client.recv(32) == b"\x02"
            valid = struct.pack("!BIBHH", 3, 0, 1, 1, 1) + data[256:512]
            client.send(valid[:-1])
            client.send(struct.pack("!BIBHH", 3, 1, 1, 1, 1) + data[256:512])
            client.send(struct.pack("!BIBHH", 3, 0, 1, 4, 4) + data[256:512])
            client.send(struct.pack("!BIBHH", 3, 0, 1, 2, 1) + data[256:512])
            query = struct.pack("!BI", 4, 0)
            client.send(query)
            assert client.recv(32) == struct.pack("!BIHHH", 5, 0, 1, 0, 3)
            client.send(struct.pack("!BIBHHHH", 3, 0, 2, 0, 0, 2, 3) + data[:256] + data[512:])
            client.send(query)
            assert client.recv(32) == struct.pack("!BIHHH", 5, 0, 1, 1, 1)
            client.send(valid)
            client.send(query)
            assert client.recv(32) == struct.pack("!BIH", 5, 0, 0)
            assert receiver.wait(timeout=12) == 0
            assert output.read_bytes() == data
            print("Invalid header/DATA, two DATA ranges, and exact missing ranges: PASS", flush=True)
        finally:
            if receiver.poll() is None:
                receiver.terminate()
                receiver.wait()

def large_rec_miss():
    records = 10000
    with tempfile.TemporaryDirectory() as tmp, endpoint() as client:
        output = Path(tmp, "output")
        receiver, address = start_receiver(output)
        client.connect(address)
        try:
            client.send(struct.pack("!BIHH", 1, records * 256, 256, records) + b"x\0")
            assert client.recv(32) == b"\x02"
            data = bytes(range(256))

            def record_packet(record):
                return struct.pack("!BIBHH", 3, 0, 1, record, record) + data

            for record in range(0, records, 2):
                client.send(record_packet(record))
                if record % 64 == 0:
                    time.sleep(.002)

            queries = 0
            max_reply = 0
            expected_missing = list(range(1, records, 2))
            query = struct.pack("!BI", 4, 0)
            while expected_missing:
                client.send(query)
                reply = client.recv(4096)
                max_reply = max(max_reply, len(reply))
                assert len(reply) <= MAX_UDP_PAYLOAD
                packet_type, blast, count = struct.unpack_from("!BIH", reply)
                ranges = list(struct.iter_unpack("!HH", reply[7:]))
                assert packet_type == 5 and blast == 0
                assert count == len(ranges) == min(366, len(expected_missing)), (count, len(ranges))
                assert ranges == [(r, r) for r in expected_missing[:count]], ranges[:5]
                for index, (record, _) in enumerate(ranges):
                    client.send(record_packet(record))
                    if index % 32 == 0:
                        time.sleep(.002)
                del expected_missing[:count]
                queries += 1

            client.send(query)
            assert client.recv(32) == struct.pack("!BIH", 5, 0, 0)
            assert receiver.wait(timeout=12) == 0
            assert output.read_bytes() == data * records
            assert max_reply == 1471
            print(f"Maximum blast: PASS; {queries} partial REC_MISS replies, maximum {max_reply} bytes",
                  flush=True)
        finally:
            if receiver.poll() is None:
                receiver.terminate()
                receiver.wait()


def repeated_empty_header():
    with tempfile.TemporaryDirectory() as tmp, endpoint() as client:
        output = Path(tmp, "empty")
        receiver, address = start_receiver(output)
        client.connect(address)
        header = struct.pack("!BIHH", 1, 0, 512, 200) + b"x\0"
        try:
            for delay in (0, 6, 6):
                time.sleep(delay)
                client.send(header)
                assert client.recv(32) == b"\x02"
            assert output.read_bytes() == b""
            assert receiver.wait(timeout=12) == 0
            print("Empty file linger: PASS; header acknowledged beyond initial 10 seconds", flush=True)
        finally:
            if receiver.poll() is None:
                receiver.terminate()
                receiver.wait()


def control_timeout():
    with tempfile.TemporaryDirectory() as tmp, endpoint() as peer:
        source = Path(tmp, "source")
        source.touch()
        started = time.monotonic()
        result = subprocess.run(["./sender", "127.0.0.1", str(peer.getsockname()[1]),
                                 str(source), "512", "200", "100"],
                                capture_output=True, text=True, timeout=34)
        elapsed = time.monotonic() - started
        assert result.returncode == 1 and "Timed out" in result.stderr
        assert "send_attempts=15" in result.stdout and "control_retries=14" in result.stdout
        assert "garbler_dropped=15" in result.stdout and "socket_submitted=0" in result.stdout
        assert 29 <= elapsed <= 34, elapsed
        print(f"Control timeout: PASS; 15 attempts, 14 retries, {elapsed:.2f} seconds", flush=True)


def malformed_replies():
    with tempfile.TemporaryDirectory() as tmp, endpoint() as peer:
        source = Path(tmp, "source")
        source.write_bytes(b"sample")
        command = ["./sender", "127.0.0.1", str(peer.getsockname()[1]), str(source)]
        sender = subprocess.Popen(command)
        try:
            header, address = peer.recvfrom(4096)
            assert header[0] == 1
            peer.sendto(b"\x02\x00", address)
            peer.sendto(b"\x02", address)
            assert peer.recvfrom(4096)[0] == struct.pack("!BIBHH", 3, 0, 1, 0, 0) + b"sample"
            assert peer.recvfrom(4096)[0] == struct.pack("!BI", 4, 0)
            for reply in (
                struct.pack("!BIH", 5, 1, 0),
                struct.pack("!BIH", 5, 0, 1),
                struct.pack("!BIHHH", 5, 0, 1, 0, 1),
                struct.pack("!BIH", 5, 0, 0) + bytes(4096),
            ):
                peer.sendto(reply, address)
            peer.sendto(struct.pack("!BIH", 5, 0, 0), address)
            assert sender.wait(timeout=5) == 0
            print("Malformed ACK and malformed/stale/oversized REC_MISS: PASS", flush=True)
        finally:
            if sender.poll() is None:
                sender.terminate()
                sender.wait()


def failed_write():
    with tempfile.TemporaryDirectory() as tmp, endpoint() as client:
        output = Path(tmp, "output")
        with endpoint() as reservation:
            address = reservation.getsockname()
        # The child can open the file, but even flushing stdio must fail.
        launcher = (
            "import os, resource, signal, sys; "
            "resource.setrlimit(resource.RLIMIT_FSIZE, (0, 0)); "
            "signal.signal(signal.SIGXFSZ, signal.SIG_IGN); "
            "os.execv(sys.argv[1], sys.argv[1:])"
        )
        command = [sys.executable, "-c", launcher, "./receiver", str(address[1]), str(output)]
        receiver = subprocess.Popen(command, stderr=subprocess.PIPE, text=True)
        try:
            time.sleep(.15)
            client.connect(address)
            client.send(struct.pack("!BIHH", 1, 6, 512, 200) + b"x\0")
            assert client.recv(32) == b"\x02"
            client.send(struct.pack("!BIBHH", 3, 0, 1, 0, 0) + b"sample")
            client.send(struct.pack("!BI", 4, 0))
            _, error = receiver.communicate(timeout=5)
            assert receiver.returncode == 1 and "File too large" in error, error
            assert not output.exists() and not list(Path(tmp).iterdir())
            client.setblocking(False)
            try:
                reply = client.recv(32)
            except (BlockingIOError, ConnectionRefusedError):
                pass
            else:
                raise AssertionError(f"receiver acknowledged an unwritten file: {reply!r}")
            print("Write failure: PASS; destination and final acknowledgement withheld", flush=True)
        finally:
            if receiver.poll() is None:
                receiver.terminate()
                receiver.wait()


def main():
    with concurrent.futures.ThreadPoolExecutor() as pool:
        work = [
            pool.submit(proxy_case, "Dropped setup reply and six final replies, duplicate/reordered DATA",
                        bytes(range(191)) * 540, 512, 200, True),
            pool.submit(proxy_case, "Empty file", b"", 256, 200),
            pool.submit(proxy_case, "256-byte records and a 10000-record blast",
                        bytes(range(200)) * 12801, 256, 10000),
            pool.submit(proxy_case, "1024-byte records and a partial final record",
                        bytes(range(200)) * 20, 1024, 200),
            pool.submit(raw_case),
            pool.submit(large_rec_miss),
            pool.submit(repeated_empty_header),
            pool.submit(control_timeout),
            pool.submit(malformed_replies),
            pool.submit(failed_write),
        ]
        for job in work:
            job.result()


if __name__ == "__main__":
    main()
