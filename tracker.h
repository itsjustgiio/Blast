/*
 * tracker.h - receiver's checklist of which records showed up this blast
 */

#ifndef BLAST_TRACKER_H
#define BLAST_TRACKER_H

#include <stddef.h>
#include <stdint.h>
#include "protocol.h"

typedef struct {
    uint32_t blast_num;
    uint16_t num_recs;    /* last blast can have less than M */
    uint16_t num_got;
    uint8_t  got[MAX_M];  /* 1 = got it, 0 = still missing */
} tracker_t;

/* blast math, all of it comes from what's in FILE_HDR */
uint32_t total_records(uint32_t file_size, uint16_t rec_size);
uint32_t total_blasts(uint32_t file_size, uint16_t rec_size, uint16_t m);
uint16_t recs_in_blast(uint32_t file_size, uint16_t rec_size, uint16_t m, uint32_t blast_num);

void   tracker_start(tracker_t *t, uint32_t blast_num, uint16_t num_recs);
int    tracker_mark(tracker_t *t, uint16_t rec_num);  /* 1 = new, 0 = dupe or bad */
int    tracker_done(const tracker_t *t);
/* Write up to MAX_MISS_RANGES missing ranges in network byte order.
 * Return the payload size, including the prefix for an empty reply.
 */
size_t tracker_make_rec_miss(const tracker_t *t, rec_miss_t *msg);

#endif
