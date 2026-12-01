# Verification results

The build and results below are for the implementation in commit
`1b804fe`. All 18 file transfers passed. The controlled tests also checked
what happens when packets arrive late, arrive twice, or go missing.

## Build and unit tests

The strict build succeeded under `-std=c11 -Wall -Wextra -Werror` with
`-pthread` supplied by the Makefile. A build with `-pedantic` also succeeded.
The shell syntax check `sh -n test.sh` and `git diff --check` passed.

```text
./test_tracker
all tracker tests passed
```

The tracker test covers the 12 MB record and blast arithmetic, short final
blasts, out-of-order record marks, duplicate and invalid record numbers,
exact missing ranges, completion, and a 10,000-record blast. In the maximum
blast case it verifies that a 366-range response is 1,471 bytes, the next
response starts at the next remaining range, and completion yields a
seven-byte empty reply.

## Integration trials and SHA-256

The updated `test.sh` reported **18/18 passed**. Every sender and receiver
exited successfully. Every trial passed `cmp`, and all 18 received files
had the same SHA-256 as the source.

```text
8e73e9eb4650c75bffb5f505629214947faf716c1ab51130480b6e6c6ed50203
```

The table shows sender time in trial order. It excludes the time the
receiver stays open after transferring the file. All trials ran on the
same machine at the same time.

| Configured loss on each endpoint | Passed | Sender time by trial (s) |
| ---: | ---: | --- |
| 0% | 3/3 | 0.047, 0.051, 0.042 |
| 5% | 3/3 | 20.059, 20.062, 14.058 |
| 10% | 3/3 | 28.057, 52.073, 44.068 |
| 15% | 3/3 | 100.077, 84.075, 56.071 |
| 20% | 3/3 | 110.080, 134.083, 120.081 |
| 25% | 3/3 | 228.101, 160.086, 244.098 |

The final CSV cross-check also found 23,438 unique received records in
every trial, 23,438 initial sender record attempts after subtracting repair
attempts, and endpoint send-attempt counters equal to socket submissions plus
garbler drops. See [raw-results.csv](raw-results.csv) for the complete rows.

## Controlled edge tests

| Case | Observed result |
| --- | --- |
| Empty file | Passed byte comparison. SHA-256 was the expected empty-file digest listed below. |
| Empty-file linger | A repeated header was acknowledged beyond the initial 10-second window. |
| 256-byte records and a 10,000-record blast | Passed byte comparison. The largest observed DATA payload was 1,290 bytes. |
| 1,024-byte records with a partial final record | Passed byte comparison. The largest observed DATA payload was 1,034 bytes. |
| Maximum missing ranges | Alternating missing records in a 10,000-record blast required 14 partial `REC_MISS` replies. The largest reply was 1,471 bytes. The reconstructed output matched. |
| Dropped setup and final responses | Dropping the first setup reply and six final replies still produced a successful transfer with matching bytes. The controlled run also duplicated and reordered DATA and injected a truncated packet. |
| Malformed inputs and exact ranges | The receiver rejected invalid headers and malformed DATA. It accepted an intentionally valid two-range DATA packet and reported the exact gap. The sender ignored malformed ACKs and malformed, stale, and oversized `REC_MISS` replies. |
| Timeout exhaustion | With 100% simulated outgoing loss, the sender reported failure after 30.00 seconds, with 15 attempts and 14 retries. |
| Forced write failure | The receiver failed while writing or flushing the file and withheld both the destination and final acknowledgment. |
| Outgoing packet sizes | Captured program datagrams in the controlled relay tests fit the 1,472-byte cap. The largest measured `REC_MISS` was 1,471 bytes. This verified payload sizes on loopback. |

Additional SHA-256 digests printed during the successful edge tests:

| Test output | SHA-256 |
| --- | --- |
| Empty file | `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855` |
| 256-byte records, 10,000-record blast | `04a72d9b4e44c9c09823cc26ff0eb17328389338b093156d9c46800a1fe6b27a` |
| 1,024-byte records, partial final record | `2324b327e33c23f39a353d30b2914ddf9d64c47b6499c7771a5c263ce51dd200` |
| Dropped setup and final replies, duplicate and reordered DATA | `cee121b0a1fefc44a38031b594f84d983a32096e5d50dee416735866493746f8` |
