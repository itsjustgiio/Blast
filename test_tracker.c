/*
 * quick test for tracker.c
 * Run with make test.
 */

#include <stdio.h>
#include <assert.h>
#include <arpa/inet.h>
#include "tracker.h"

int main(void)
{
    /* our test file: 12 MB, 512 byte records, M = 1024 */
    assert(total_records(12000000, 512) == 23438);
    assert(total_blasts(12000000, 512, 1024) == 23);
    assert(recs_in_blast(12000000, 512, 1024, 0) == 1024);
    assert(recs_in_blast(12000000, 512, 1024, 22) == 910);
    assert(recs_in_blast(12000000, 512, 1024, 23) == 0);

    /* blast 3 with 10 records, some show up out of order */
    tracker_t t;
    tracker_start(&t, 3, 10);
    assert(tracker_mark(&t, 9) == 1);
    assert(tracker_mark(&t, 0) == 1);
    assert(tracker_mark(&t, 5) == 1);
    assert(tracker_mark(&t, 1) == 1);
    assert(tracker_mark(&t, 2) == 1);
    assert(tracker_mark(&t, 5) == 0);   /* dupe */
    assert(tracker_mark(&t, 50) == 0);  /* not in this blast */
    assert(!tracker_done(&t));

    /* should be missing 3-4 and 6-8 */
    rec_miss_t miss;
    size_t len = tracker_make_rec_miss(&t, &miss);
    assert(ntohl(miss.blast_num) == 3);
    assert(ntohs(miss.num_ranges) == 2);
    assert(ntohs(miss.ranges[0].start) == 3 && ntohs(miss.ranges[0].end) == 4);
    assert(ntohs(miss.ranges[1].start) == 6 && ntohs(miss.ranges[1].end) == 8);
    assert(len == 7 + 2 * 4);

    /* resent records come in, now nothing's missing */
    tracker_mark(&t, 3); tracker_mark(&t, 4);
    tracker_mark(&t, 6); tracker_mark(&t, 7); tracker_mark(&t, 8);
    assert(tracker_done(&t));
    tracker_make_rec_miss(&t, &miss);
    assert(ntohs(miss.num_ranges) == 0);

    /* The largest blast can need several REC_MISS replies. */
    assert(recs_in_blast(10001 * 256, 256, MAX_M, 0) == MAX_M);
    assert(recs_in_blast(10001 * 256, 256, MAX_M, 1) == 1);
    tracker_start(&t, 4, MAX_M);
    for (uint16_t record = 0; record < MAX_M; record += 2)
        assert(tracker_mark(&t, record) == 1);
    assert(tracker_mark(&t, MAX_M) == 0);
    assert(!tracker_done(&t));
    len = tracker_make_rec_miss(&t, &miss);
    assert(len == 1471);
    assert(ntohs(miss.num_ranges) == MAX_MISS_RANGES);
    assert(ntohs(miss.ranges[0].start) == 1 && ntohs(miss.ranges[0].end) == 1);
    assert(ntohs(miss.ranges[MAX_MISS_RANGES - 1].start) == 731);
    assert(ntohs(miss.ranges[MAX_MISS_RANGES - 1].end) == 731);
    for (uint16_t record = 1; record <= 731; record += 2)
        assert(tracker_mark(&t, record) == 1);
    tracker_make_rec_miss(&t, &miss);
    assert(ntohs(miss.ranges[0].start) == 733);
    for (uint16_t record = 733; record < MAX_M; record += 2)
        assert(tracker_mark(&t, record) == 1);
    assert(tracker_done(&t));
    assert(tracker_make_rec_miss(&t, &miss) == REC_MISS_PREFIX_SIZE);

    printf("all tracker tests passed\n");
    return 0;
}
