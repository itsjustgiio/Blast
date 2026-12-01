# BLAST results and notes

These are the results from the 18 BLAST transfer trials and the notes on how
the project works. The implementation is in commit `1b804fe`. The report
package's Git commit is dated December 1, 2026.

| File | What's inside |
| --- | --- |
| [Raw results](raw-results.csv) | All 18 trials with timings, packet counts, exit codes, and hashes. |
| [Summary results](summary-results.csv) | Averages and sample standard deviations at each loss rate. |
| [Experiment setup](experiment-setup.md) | What ran, what machine it ran on, and how each metric was measured. |
| [Implementation](implementation.md) | The packet formats and how the sender, receiver, tracker, and garbler work. |
| [Verification](verification.md) | Build results, transfer checks, SHA-256 hashes, and edge tests. |
| [Limitations](limitations.md) | What the tests cover and what still needs testing. |

## Graphs

Each point is the average of three runs. The bars show one sample standard
deviation above and below the average. The loss rate was set on both the
sender and the receiver. Throughput uses a log scale so the low values stay
readable. The dropped-packet graph uses different vertical scales for the
sender and receiver.

| Throughput | Transfer time |
| --- | --- |
| [![Sender throughput in MB/s by loss rate](graphs/throughput.png)](graphs/throughput.png) | [![Sender transfer time in seconds by loss rate](graphs/transfer-time.png)](graphs/transfer-time.png) |
| **Retransmitted records** | **Dropped packets** |
| [![Sender retransmissions by loss rate](graphs/retransmissions.png)](graphs/retransmissions.png) | [![Sender and receiver packet drops by loss rate](graphs/packets-dropped.png)](graphs/packets-dropped.png) |
| **Control retries** | |
| [![Sender retries and receiver repeat replies by loss rate](graphs/control-retries.png)](graphs/control-retries.png) | |
