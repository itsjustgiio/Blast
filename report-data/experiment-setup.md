# Experiment setup and methodology

## Environment

The sender and receiver ran on the same Ubuntu machine over IPv4 loopback
(`127.0.0.1`). The table lists the setup visible from the workspace. The
CSV does not record system load for each trial.

| Item | Observed environment |
| --- | --- |
| CPU | 13th Gen Intel Core i5-13500H, x86-64, 16 logical CPUs visible |
| System memory | About 6.9 GiB visible to the OS |
| OS and kernel | Ubuntu 26.04.1 LTS, Linux 7.0.0-43-generic |
| Compiler | GCC 15.2.0, Ubuntu package build 15.2.0-16ubuntu1 |
| Compile flags | `-std=c11 -Wall -Wextra -Werror -pthread` for the recorded strict build |
| Test harness | Python 3.14.4, POSIX shell, GNU `cmp`; Python `hashlib` for SHA-256 |
| Network | Local UDP loopback, with application-level loss simulation |

A separate strict build also used `-pedantic` and passed. The experiment was
not run on dedicated hardware. Storage model, background load, CPU
frequency during individual trials, and network-interface conditions were
not recorded.

## How the trials ran

- The input contained **12,000,000 bytes**. The harness generated one
  deterministic pseudorandom input using Python seed `20261211` and reused
  those bytes for all trials. The garblers used separate time/PID seeds.
- Each trial used 512-byte records and a blast limit of 1,024. This produced
  23,438 records in 23 blasts. The final blast contained 910 records and its
  final record was 256 bytes.
- The configured outgoing packet-loss probabilities were 0%, 5%, 10%, 15%,
  20%, and 25%. Each rate was applied independently on both endpoints.
  These are probabilities per outgoing datagram, not a measured fraction
  of traffic lost end to end.
- Three fresh sender/receiver pairs ran per rate, for 18 trials. The command
  was `./test.sh --jobs 18`, so trials could run concurrently on the same
  host. Each pair used a separate loopback port and destination file.
- The harness recorded both process exit codes, endpoint statistics,
  `cmp` results, and SHA-256 hashes. A passing trial required a successful
  exit on both endpoints and matching file contents. No experimental trial
  was rerun. Protocol retries within a trial are part of the measured work.

## How the results were measured

| Metric | Definition |
| --- | --- |
| Sender transfer time | Elapsed time from starting the handshake to transfer confirmation and sender cleanup. Receiver linger is excluded. |
| Receiver transfer time | Elapsed time from accepting the valid file header until the destination is published. Linger is excluded. Its packet counters include replies sent during linger. |
| Throughput | File size divided by each endpoint's transfer duration in decimal MB/s, with 1 MB equal to 1,000,000 bytes. The summary averages the three recorded throughput values directly. |
| Send attempts | Outgoing datagrams handed to the garbler, including intentional drops and any socket failures. |
| Packets sent | In the CSV, `socket_submitted` counts datagrams successfully submitted to the kernel. It does not establish delivery. |
| Packets dropped | Datagrams deliberately discarded by the garbler. Drops outside the application are not measured by this counter. |
| Records retransmitted | Record attempts in sender repair traffic, including record attempts lost to the garbler. A record can be counted more than once. |
| Control retries | Sender counts extra sends after timeouts. Receiver counts replies to repeated headers or queries for completed blasts. The counters represent different events. |

The raw CSV keeps the original results. The summary averages the three
trials at each rate and calculates sample standard deviation for each
metric. The graphs use those same values.
