/* Owner: Gio */

#define _POSIX_C_SOURCE 200809L

#include "garbler.h"
#include "protocol.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>

ssize_t garbler_send(int socket_fd, const void *packet, size_t length, transfer_stats_t *stats)
{
    stats->send_attempts++;
    if (length > MAX_UDP_PAYLOAD) {
        errno = EMSGSIZE;
        return -1;
    }
    if (stats->loss && (double)rand() / (RAND_MAX + 1.0) * 100 < stats->loss) {
        stats->garbler_dropped++;
        return (ssize_t)length;
    }

    ssize_t sent;
    do {
        sent = send(socket_fd, packet, length, 0);
    } while (sent < 0 && errno == EINTR);
    if (sent == (ssize_t)length)
        stats->socket_submitted++;
    return sent;
}

int64_t milliseconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void print_stats(const char *role, const transfer_stats_t *stats, uint32_t bytes, int64_t elapsed_ms)
{
    if (elapsed_ms < 1)
        elapsed_ms = 1;
    printf("STATS role=%s send_attempts=%" PRIu64 " socket_submitted=%" PRIu64
           " garbler_dropped=%" PRIu64 " records_transmitted=%" PRIu64
           " records_retransmitted=%" PRIu64 " records_received=%" PRIu64
           " control_retries=%" PRIu64 " transfer_seconds=%.3f throughput_mb_s=%.6f\n",
           role, stats->send_attempts, stats->socket_submitted, stats->garbler_dropped,
           stats->records_transmitted, stats->records_retransmitted, stats->records_received,
           stats->control_retries, elapsed_ms / 1000.0, bytes / (1000.0 * elapsed_ms));
}
