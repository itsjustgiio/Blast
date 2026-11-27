/*
 * protocol.h - packet formats for BLAST, sender and receiver both use this
 *
 * Integers wider than one byte use network byte order on the wire.
 * Validate message lengths and field bounds before using received values.
 */

#ifndef BLAST_PROTOCOL_H
#define BLAST_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define MAX_RECS_PER_PKT 16
#define MAX_REC_SIZE     1024
#define MAX_FILENAME     256
#define MIN_M             200
#define MAX_M           10000
#define DEFAULT_M        1024
#define DEFAULT_REC_SIZE  512
#define MAX_UDP_PAYLOAD  1472
#define MAX_MISS_RANGES   366

#define BLAST_SENDER_TIMEOUT_SEC   2
#define BLAST_RECEIVER_LINGER_SEC 10

enum msg_type {
    MSG_FILE_HDR      = 1,  /* sender -> receiver: here's the file info, let's start */
    MSG_FILE_HDR_ACK  = 2,  /* receiver -> sender: got it, ready */
    MSG_DATA          = 3,  /* sender -> receiver: up to 16 records */
    MSG_IS_BLAST_OVER = 4,  /* sender -> receiver: blast's done, did you get everything? */
    MSG_REC_MISS      = 5   /* receiver -> sender: here's what i'm missing */
};

/*
 * FILE_HDR starts a transfer. Accept record sizes 256, 512, or 1024 and
 * blast limits from MIN_M through MAX_M. Send the fixed fields followed by
 * the filename through its terminating NUL, up to MAX_FILENAME bytes.
 * FILE_HDR_ACK acknowledges a valid header. ACK a repeat of the same
 * header from the active sender without restarting the transfer.
 * An empty file completes at FILE_HDR_ACK and has no data blasts.
 */

typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint32_t file_size;
    uint16_t rec_size;      /* 256, 512 or 1024 */
    uint16_t blast_limit;   /* M */
    char     filename[MAX_FILENAME];
} file_hdr_t;

#define FILE_HDR_PREFIX_SIZE offsetof(file_hdr_t, filename)

typedef struct __attribute__((packed)) {
    uint8_t type;
} file_hdr_ack_t;

typedef struct __attribute__((packed)) {
    uint16_t start;   /* Both endpoints are included. */
    uint16_t end;
} rec_range_t;

/*
 * DATA contains this prefix, num_ranges consecutive rec_range_t entries,
 * then exactly the bytes of the records described by those ranges.
 * Ranges are sorted and non-overlapping. Together they cover 1 through
 * MAX_RECS_PER_PKT records. The payload follows increasing record order.
 *
 * Blast and record numbers start at zero. Record numbers restart in
 * each blast. The file offset is (blast_num * M + rec_num) * rec_size,
 * using wide arithmetic. A record uses rec_size bytes unless fewer
 * bytes remain at the end of the file.
 *
 * The sender can use fewer records per packet to avoid IP fragmentation.
 */
typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint32_t blast_num;
    uint8_t  num_ranges;
} data_hdr_t;

#define MAX_DATA_PKT_SIZE (sizeof(data_hdr_t) + \
                           MAX_RECS_PER_PKT * (sizeof(rec_range_t) + MAX_REC_SIZE))

/*
 * After sending data, the sender sends IS_BLAST_OVER and waits for a
 * REC_MISS for that blast. On timeout, repeat IS_BLAST_OVER. If ranges
 * come back, resend those records and ask again. Advance on zero ranges.
 * The receiver answers repeat queries for completed blasts with zero
 * ranges and keeps answering the final blast for the linger period.
 * A repeated final query resets that period. For a nonempty missing
 * list, report at most the first MAX_MISS_RANGES ranges per query.
 * For an empty file, use the same linger period to answer repeat headers.
 */
typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint32_t blast_num;
} is_blast_over_t;

/* Send the prefix and only the sorted, non-overlapping ranges in use. */
typedef struct __attribute__((packed)) {
    uint8_t     type;
    uint32_t    blast_num;
    uint16_t    num_ranges;
    rec_range_t ranges[MAX_MISS_RANGES];
} rec_miss_t;

#define REC_MISS_PREFIX_SIZE offsetof(rec_miss_t, ranges)

_Static_assert(sizeof(rec_miss_t) <= MAX_UDP_PAYLOAD, "REC_MISS exceeds UDP payload limit");

#endif
