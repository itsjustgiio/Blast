# How BLAST works

BLAST transfers one file over IPv4 UDP. The sender groups the file into
records and sends one blast at a time. The receiver reports which ranges
are missing. The sender repairs those gaps before moving to the next blast.

## Components

| Source file | Responsibility |
| --- | --- |
| [protocol.h](../protocol.h) | Shared constants, message IDs, and wire formats. |
| [sender.c](../sender.c) | File checks, handshake, blast buffers, network sends, timers, and retransmissions. |
| [receiver.c](../receiver.c) | Packet validation, receive tracking, queued disk writes, file publication, and linger. |
| [tracker.h](../tracker.h) and [tracker.c](../tracker.c) | Record and blast arithmetic, a bitmap of received records, and conversion of holes into missing ranges. |
| [garbler.h](../garbler.h) and [garbler.c](../garbler.c) | Shared UDP send wrapper, random outgoing drops, statistics, and timing helpers. |
| [Makefile](../Makefile) | Builds the programs and tracker tests with POSIX threads. |
| [test_tracker.c](../test_tracker.c), [test.sh](../test.sh), and [tests/](../tests/) | Tracker unit tests, measured loss sweep, and controlled loopback tests. |

## Packet formats

Payload sizes below are in bytes and exclude UDP and IP headers. Multi-byte
integers are encoded in network byte order. Each record range uses two
unsigned 16-bit endpoints and includes both endpoints.

| Message | Wire fields in order | Payload size |
| --- | --- | --- |
| `FILE_HDR` (1) | Type (1), file size (4), record size (2), blast limit (2), filename through its terminating NUL | 11–265 |
| `FILE_HDR_ACK` (2) | Type (1) | 1 |
| `DATA` (3) | Type (1), blast number (4), range count (1), ranges (4 each), then record bytes | 6 + 4 × range count + actual data bytes |
| `IS_BLAST_OVER` (4) | Type (1), blast number (4) | 5 |
| `REC_MISS` (5) | Type (1), blast number (4), missing range count (2), ranges (4 each) | 7–1,471 |

Supported record sizes are 256, 512, and 1,024 bytes. The default is 512.
Blast limits range from 200 to 10,000 records, with 1,024 as the default.
The last blast may be smaller and the final record may be short.
Blast numbering and record numbering within each blast begin at zero.
The receiver uses `(blast_number × blast_limit + record_number) × record_size`
to locate each record in the output.

The sender emits one contiguous range per DATA packet. Its packing limit
permits up to five 256-byte records, two 512-byte records, or one 1,024-byte
record per packet. The receiver parser accepts multiple sorted,
non-overlapping ranges covering up to 16 records. The common outgoing send
wrapper enforces a 1,472-byte UDP payload cap.

## Sender and receiver workflow

1. The sender opens a regular source file and chooses an IPv4 UDP peer. It
   sends `FILE_HDR` and waits for `FILE_HDR_ACK`. The receiver binds a UDP
   port, validates the header, and associates the socket with that sender.
2. The sender fills and sends the current blast. The receiver validates DATA
   before queuing unique records for writing at the correct offsets.
   Duplicates do not cause a second write. Valid current-blast records may
   arrive out of order.
3. The sender asks `IS_BLAST_OVER`. The tracker scans its bitmap and the
   receiver returns up to the first 366 missing ranges. The sender resends
   those records and asks again. An empty `REC_MISS` confirms the blast.
4. After the final blast, the receiver drains the write queue, closes the
   temporary file, and publishes a completed destination without replacing
   an existing file. It then sends an empty `REC_MISS` and lingers for 10
   seconds. A valid repeat query for the final blast restarts that timer.
   Older completed blasts also receive an empty reply. An empty file has
   no DATA blasts. The receiver publishes it before the header ACK, and
   repeated identical headers renew its linger.

## How reading, sending, and writing overlap

The sender has two buffers. One thread reads the next blast from disk
while another sends the current one. The current blast stays in memory
until the receiver confirms it, so the sender can resend records from
the buffer. At the largest settings, the two buffers hold up to
20,480,000 bytes.

The receiver uses a bounded FIFO of 128 record slots. The network thread
enqueues validated records. A disk writer thread dequeues each record and
writes it at the calculated file offset. Mutexes and condition variables
coordinate both buffers. The writer must finish successfully before the
receiver publishes and confirms the final blast.

## Timeouts and packet loss

The sender uses `alarm()` and `SIGALRM` for a two-second control timeout,
with at most 15 sends per exchange. After a timeout it repeats the header
or blast query. DATA repair starts only after a valid missing-range
response. The garbler can discard any outgoing DATA or control packet on
either endpoint. It reports simulated drops as successful at its call
interface, so recovery follows the normal missing-record or timeout path.
The programs export their statistics separately.
