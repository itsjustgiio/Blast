"""Run the BLAST loss audit without discarding failed trials."""

import argparse
import concurrent.futures
import csv
import hashlib
from pathlib import Path
import random
import socket
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
LOSS_RATES = (0, 5, 10, 15, 20, 25)
STAT_FIELDS = (
    "send_attempts", "socket_submitted", "garbler_dropped", "records_transmitted",
    "records_retransmitted", "records_received", "control_retries",
    "transfer_seconds", "throughput_mb_s",
)


def read_stats(output, role):
    for line in output.splitlines():
        if line.startswith(f"STATS role={role} "):
            fields = dict(item.split("=", 1) for item in line.split()[2:])
            return {f"{role}_{key}": fields[key] for key in STAT_FIELDS}
    return {}


def collect(process, timeout):
    try:
        stdout, stderr = process.communicate(timeout=timeout)
        return stdout, stderr, False
    except subprocess.TimeoutExpired:
        process.kill()
        stdout, stderr = process.communicate()
        return stdout, stderr, True


def trial(loss, number, reservation, source, expected, timeout):
    port = str(reservation.getsockname()[1])
    reservation.close()
    output = source.parent / f"received-{loss}-{number}.bin"
    receiver_command = [ROOT / "receiver", port, output, str(loss)]
    sender_command = [ROOT / "sender", "127.0.0.1", port, source, "512", "1024", str(loss)]

    with subprocess.Popen(receiver_command, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True) as receiver:
        time.sleep(0.2)
        with subprocess.Popen(sender_command, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, text=True) as sender:
            sender_out, sender_error, sender_timeout = collect(sender, timeout)
        receiver_out, receiver_error, receiver_timeout = collect(receiver, 75)

    actual = hashlib.sha256(output.read_bytes()).hexdigest() if output.exists() else ""
    cmp_match = bool(actual) and subprocess.run(
        ["cmp", "-s", source, output], check=False
    ).returncode == 0
    sender_stats = read_stats(sender_out, "sender")
    receiver_stats = read_stats(receiver_out, "receiver")
    errors = []
    if sender_timeout or receiver_timeout:
        errors.append("harness timeout")
    for role, stats in (("sender", sender_stats), ("receiver", receiver_stats)):
        if not stats:
            errors.append(f"missing {role} statistics")
        elif int(stats[f"{role}_send_attempts"]) != (
            int(stats[f"{role}_socket_submitted"]) + int(stats[f"{role}_garbler_dropped"])
        ):
            errors.append(f"{role} send counters do not reconcile")
    if not cmp_match or actual != expected:
        errors.append("missing or mismatched output")
    passed = not errors and sender.returncode == receiver.returncode == 0
    return {
        "loss_percent": loss, "trial": number, "result": "PASS" if passed else "FAIL",
        "sender_exit": sender.returncode, "receiver_exit": receiver.returncode,
        "cmp_match": int(cmp_match), "source_sha256": expected, "received_sha256": actual,
        "error": " | ".join(errors + [text.strip() for text in (sender_error, receiver_error) if text.strip()]),
        **sender_stats, **receiver_stats,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--csv", type=Path, default=Path("blast-results.csv"))
    parser.add_argument("--jobs", type=int, default=1, help="concurrent trials (use 1 for benchmarking)")
    parser.add_argument("--timeout", type=int, default=360, help="sender deadline per trial in seconds")
    args = parser.parse_args()
    if args.jobs < 1 or args.timeout < 1:
        parser.error("--jobs and --timeout must be positive")

    fields = ["loss_percent", "trial", "result", "sender_exit", "receiver_exit",
              "cmp_match", "source_sha256", "received_sha256", "error"]
    fields += [f"{role}_{key}" for role in ("sender", "receiver") for key in STAT_FIELDS]
    failures = 0

    with tempfile.TemporaryDirectory(prefix="blast-sweep-") as tmp, args.csv.open("w", newline="") as stream:
        source = Path(tmp) / "source.bin"
        data = random.Random(20261211).randbytes(12_000_000)
        source.write_bytes(data)
        expected = hashlib.sha256(data).hexdigest()
        print(f"Input SHA-256 {expected}", flush=True)
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        stream.flush()

        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            pending = {}
            for loss in LOSS_RATES:
                for number in range(1, 4):
                    reservation = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                    reservation.bind(("127.0.0.1", 0))
                    job = pool.submit(trial, loss, number, reservation, source, expected, args.timeout)
                    pending[job] = loss, number

            for job in concurrent.futures.as_completed(pending):
                loss, number = pending[job]
                try:
                    row = job.result()
                except Exception as error:
                    row = {"loss_percent": loss, "trial": number, "result": "FAIL",
                           "source_sha256": expected, "error": str(error)}
                writer.writerow(row)
                stream.flush()
                failures += row["result"] == "FAIL"
                print(f"{loss:2}% trial {number}: {row['result']} "
                      f"sender={row.get('sender_transfer_seconds', '-')} s "
                      f"MB/s={row.get('sender_throughput_mb_s', '-')} "
                      f"dropped={row.get('sender_garbler_dropped', '-')}/"
                      f"{row.get('receiver_garbler_dropped', '-')} "
                      f"{row.get('error', '')}".rstrip(), flush=True)

    print(f"{18 - failures}/18 passed. CSV: {args.csv.resolve()}")
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
