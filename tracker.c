#include <string.h>
#include <arpa/inet.h>
#include "tracker.h"

uint32_t total_records(uint32_t file_size, uint16_t rec_size)
{
    /* rounds up so the short last record still counts */
    return (uint32_t)(((uint64_t)file_size + rec_size - 1) / rec_size);
}

uint32_t total_blasts(uint32_t file_size, uint16_t rec_size, uint16_t m)
{
    uint64_t recs = total_records(file_size, rec_size);
    return (uint32_t)((recs + m - 1) / m);
}

uint16_t recs_in_blast(uint32_t file_size, uint16_t rec_size, uint16_t m, uint32_t blast_num)
{
    uint64_t total = total_records(file_size, rec_size);
    uint64_t first = (uint64_t)blast_num * m;

    if (first >= total)
        return 0;
    if (total - first < m)
        return (uint16_t)(total - first);
    return m;
}

void tracker_start(tracker_t *t, uint32_t blast_num, uint16_t num_recs)
{
    if (num_recs > MAX_M)
        num_recs = MAX_M;

    t->blast_num = blast_num;
    t->num_recs = num_recs;
    t->num_got = 0;
    memset(t->got, 0, sizeof(t->got));
}

int tracker_mark(tracker_t *t, uint16_t rec_num)
{
    if (rec_num >= t->num_recs || t->got[rec_num])
        return 0;

    t->got[rec_num] = 1;
    t->num_got++;
    return 1;
}

int tracker_done(const tracker_t *t)
{
    return t->num_got == t->num_recs;
}

/* walks the checklist and turns every run of missing records into a range */
size_t tracker_make_rec_miss(const tracker_t *t, rec_miss_t *msg)
{
    uint16_t n = 0;
    uint16_t i = 0;

    while (i < t->num_recs && n < MAX_MISS_RANGES) {
        if (t->got[i]) {
            i++;
            continue;
        }
        uint16_t start = i;
        while (i < t->num_recs && !t->got[i])
            i++;
        msg->ranges[n].start = htons(start);
        msg->ranges[n].end = htons(i - 1);
        n++;
    }

    msg->type = MSG_REC_MISS;
    msg->blast_num = htonl(t->blast_num);
    msg->num_ranges = htons(n);

    /* only send the ranges we actually used, not the whole array */
    return REC_MISS_PREFIX_SIZE + n * sizeof(rec_range_t);
}
