/* Owner: Gio */

#ifndef BLAST_GARBLER_H
#define BLAST_GARBLER_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct {
    unsigned loss;
    uint64_t send_attempts;
    uint64_t socket_submitted;
    uint64_t garbler_dropped;
    uint64_t records_transmitted;
    uint64_t records_retransmitted;
    uint64_t records_received;
    uint64_t control_retries;
} transfer_stats_t;

/* Send on a connected UDP socket. A simulated drop reports a successful send. */
ssize_t garbler_send(int socket_fd, const void *packet, size_t length, transfer_stats_t *stats);
int64_t milliseconds(void);
void print_stats(const char *role, const transfer_stats_t *stats, uint32_t bytes, int64_t elapsed_ms);

#endif
