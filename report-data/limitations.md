# Limitations

## Implementation

- One receiver process handles one file from one IPv4 peer. The input must
  be a regular file of at most 4,294,967,295 bytes, the limit of the 32-bit
  wire size field. The sender assumes the input remains unchanged while its
  reader thread consumes it.
- A control exchange can exhaust its 15 attempts. The incomplete receiver
  uses a 60-second inactivity timeout. Repair rounds have no overall
  protocol-wide deadline while control responses keep arriving.
- The final destination can exist even if all final responses are lost and
  the sender eventually reports failure. The receiver publishes it after
  completing writes, before attempting the final confirmation.
- The output is published using a hard link in the destination filesystem.
  The file is closed before confirmation. The program does not call
  `fsync()`, so the test checks completed writes and visibility in the
  filesystem, without establishing crash durability.
- The 1,472-byte UDP payload cap assumes room for a standard 20-byte IPv4
  header and an 8-byte UDP header on a 1,500-byte path. Smaller path MTUs
  or IP options can change whether packets fit. The application does not
  negotiate a path MTU or adapt the packet size to it.
- The wire format carries no end-to-end file digest. SHA-256 and `cmp`
  were external verification tools. The implementation has no resume
  feature or congestion-control algorithm.

## Testing environment

- All measured traffic ran on localhost with 18 trials launched in parallel
  on one host. CPU, filesystem, socket queues, and scheduling were shared.
  These times show how BLAST ran on this machine over loopback.
- The garbler simulates an independent outgoing drop decision per packet.
  Its counters do not reveal queue loss elsewhere in the host. At 0%
  configured loss, the garbler dropped zero packets, yet the sender still
  retransmitted records. The tests did not identify the cause of those
  missing records.
- Three trials per rate show variability in this run. Error bars represent
  sample standard deviation. The two-second control timeout, random
  control packet drops, and concurrent scheduling contribute to the
  observed timing variation. The tests did not isolate those factors.
- The matrix used one 12 MB payload, one record size, one blast limit,
  and one host. The controlled tests exercised the other record sizes
  and a maximum-sized blast separately. File sizes near the wire limit,
  physical Ethernet fragmentation, cross-machine transfers, and
  long-delay networks were not verified.
