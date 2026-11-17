/*
 * header.h - packet formats for BLAST, sender and receiver both use this
 *
 * heads up: anything bigger than 1 byte needs htons/htonl before sending
 * and ntohs/ntohl after receiving
 */

#ifndef BLAST_HEADER_H
#define BLAST_HEADER_H

#include <stdint.h>

#define MAX_RECS_PER_PKT 16
#define MAX_REC_SIZE     1024
#define MAX_FILENAME     256
#define MAX_M            1024
#define MAX_MISS_RANGES  (MAX_M / 2)   /* worst case is every other record missing */

enum msg_type {
    MSG_FILE_HDR      = 1,  /* sender -> receiver: here's the file info, let's start */
    MSG_FILE_HDR_ACK  = 2,  /* receiver -> sender: got it, ready */
    MSG_DATA          = 3,  /* sender -> receiver: up to 16 records */
    MSG_IS_BLAST_OVER = 4,  /* sender -> receiver: blast's done, did you get everything? */
    MSG_REC_MISS      = 5   /* receiver -> sender: here's what i'm missing */
};

/* packed = no extra padding so the bytes match on both sides */

typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint32_t file_size;
    uint16_t rec_size;      /* 256, 512 or 1024 */
    uint16_t blast_limit;   /* M */
    char     filename[MAX_FILENAME];
} file_hdr_t;

typedef struct __attribute__((packed)) {
    uint8_t type;
} file_hdr_ack_t;

/*
 * rec nums start over at 0 every blast, so where it goes in the file is
 * (blast_num * M + rec_num) * rec_size
 *
 * data[] has the records in the same order as rec_nums[]. they're all
 * rec_size except the very last one of the file which can be smaller:
 * file_size - (total_records - 1) * rec_size
 */
typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint32_t blast_num;
    uint8_t  count;         /* 1 to 16 */
    uint16_t rec_nums[MAX_RECS_PER_PKT];
} data_hdr_t;

typedef struct __attribute__((packed)) {
    data_hdr_t hdr;
    uint8_t    data[MAX_RECS_PER_PKT * MAX_REC_SIZE];
} data_pkt_t;

typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint32_t blast_num;
} is_blast_over_t;

typedef struct __attribute__((packed)) {
    uint16_t start;   /* both ends included, so 90-95 is 6 records */
    uint16_t end;
} rec_range_t;

/* num_ranges = 0 means nothing's missing and the blast is done */
typedef struct __attribute__((packed)) {
    uint8_t     type;
    uint32_t    blast_num;
    uint16_t    num_ranges;
    rec_range_t ranges[MAX_MISS_RANGES];
} rec_miss_t;

#endif
