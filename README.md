<!-- Owners: Gio and Wendy -->

# Blast

Blast transfers one file over IPv4 UDP. The sender groups records into blasts.
The receiver reports missing record ranges and the sender retransmits them.

## Build and run on Ubuntu

```sh
sudo apt update
sudo apt install build-essential python3
make clean
make CFLAGS='-std=c11 -Wall -Wextra -Werror'
make test
```

Start the receiver first, with a destination path that does not already exist:

```sh
./receiver 9000 received.bin &
receiver_pid=$!
sleep 1
./sender 127.0.0.1 9000 source.bin 512 1024 0
wait "$receiver_pid"
cmp source.bin received.bin
sha256sum source.bin received.bin
```

The receiver command is `./receiver PORT OUTPUT [LOSS_PERCENT]`. The sender command is
`./sender IPv4 PORT FILE [RECORD_SIZE [BLAST_LIMIT [LOSS_PERCENT]]]`.
Loss defaults to zero and can be set independently on each endpoint from 0
through 100. The garbler can drop any outgoing DATA or control packet.

## Wire format

All sizes below are UDP payload sizes. Packets use packed fields and network
byte order for integers wider than one byte. A range is two unsigned 16-bit
endpoints, both included.

| Message | Fields in wire order | Bytes sent |
| --- | --- | --- |
| FILE_HDR (1) | Type (1), file size (4), record size (2), blast limit (2), NUL-terminated filename | 9 plus filename bytes including NUL (11–265 total) |
| FILE_HDR_ACK (2) | Type (1) | 1 |
| DATA (3) | Type (1), blast number (4), range count (1), ranges (4 each), then record bytes | 6 plus the ranges and the actual data |
| IS_BLAST_OVER (4) | Type (1), blast number (4) | 5 |
| REC_MISS (5) | Type (1), blast number (4), missing range count (2), ranges (4 each) | 7–1,471 |

Record sizes are 256, 512, and 1,024 bytes, with 512 as the default. A blast
holds 200–10,000 records at its configured limit, with 1,024 as the default.
A final blast can have fewer records and the final record can be short. Blast
numbers start at zero, and record numbers restart at zero in each blast.

DATA allows up to 16 records in sorted, non-overlapping ranges. The sender
packs one range per packet and sends up to five 256-byte records, two 512-byte
records, or one 1,024-byte record. All outgoing datagrams are limited to 1,472
bytes. A REC_MISS carries up to the first 366 missing ranges. The sender resends
those records, asks again, and advances only on a zero-range reply.

Each sender control exchange uses a two-second `alarm()` timeout and at most
15 sends. A disk reader thread fills two blast buffers so the sender can
transmit one blast while reading the next. The current blast remains in memory
until it is acknowledged. The receiver queues up to 128 records for a disk
writer thread. The receiver drains that queue and closes and publishes the
output before sending its final empty REC_MISS.

The receiver answers repeat queries for completed blasts with empty REC_MISS
replies. After finishing the file, it stays active for 10 seconds and restarts
that timer on each valid repeat query for the final blast. An empty file has no
DATA blasts. Its FILE_HDR_ACK completes the transfer, and a repeated identical
FILE_HDR renews the linger period.

## Statistics and tests

Both programs print a separate `STATS` line. Packet attempts include all
datagrams passed to the garbler, including simulated drops and socket errors.
Socket submissions count successful sends to the kernel. Record counts on
the sender include all DATA attempts, with retransmissions also counted
separately. The receiver reports unique records queued for writing. Sender
control retries count extra sends after a timeout. Receiver control retries
count replies to repeated headers and queries for already-completed blasts.

Throughput uses decimal MB (1,000,000 bytes). Sender timing runs from the first
handshake attempt through final confirmation and excludes receiver linger.
Receiver timing ends when it publishes the file, even though its packet
counters include replies sent during linger.

```sh
make test
python3 tests/edges.py
./test.sh
./test.sh --csv blast-results.csv --jobs 6
```

The sweep generates a 12,000,000-byte file and uses 512-byte records and a
1,024-record blast limit. It runs three trials each at 0%, 5%, 10%, 15%, 20%,
and 25% loss on both endpoints. The CSV records each trial's exit codes,
byte comparison, SHA-256 hashes, and separate endpoint statistics, including
failed trials. The script runs one trial at a time by default. Use a single
job for throughput measurements because parallel trials compete for resources.

## Limitations

Each receiver process handles one file. File size is limited to 4,294,967,295
bytes. The receiver times out after 60 seconds of inactivity before completion.
At high loss, an exchange can still exhaust its retries. The 1,472-byte limit
assumes a 1,500-byte IPv4 path MTU without IP options. Paths with smaller MTUs
can still fragment or reject packets. The SHA-256 check runs in the test
harness. The wire format carries no file digest.
