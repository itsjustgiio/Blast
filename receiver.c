/* Owner: Gio */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "garbler.h"
#include "tracker.h"

#define RECEIVER_IDLE_SEC 60

#define WRITE_QUEUE_SIZE 128

typedef struct {
    uint64_t offset;
    size_t length;
    uint8_t data[MAX_REC_SIZE];
} queued_record_t;

typedef struct {
    FILE *output;
    queued_record_t records[WRITE_QUEUE_SIZE];
    size_t head;
    size_t count;
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    pthread_t thread;
    int closing;
    int failed;
} record_writer_t;

static void *write_records(void *argument)
{
    record_writer_t *writer = argument;
    for (;;) {
        pthread_mutex_lock(&writer->mutex);
        while (!writer->count && !writer->closing)
            pthread_cond_wait(&writer->changed, &writer->mutex);
        if (!writer->count) {
            pthread_mutex_unlock(&writer->mutex);
            return NULL;
        }
        queued_record_t record = writer->records[writer->head];
        writer->head = (writer->head + 1) % WRITE_QUEUE_SIZE;
        writer->count--;
        pthread_cond_signal(&writer->changed);
        pthread_mutex_unlock(&writer->mutex);

        if (fseeko(writer->output, (off_t)record.offset, SEEK_SET) != 0 ||
            fwrite(record.data, 1, record.length, writer->output) != record.length) {
            perror("write output");
            pthread_mutex_lock(&writer->mutex);
            writer->failed = 1;
            pthread_cond_signal(&writer->changed);
            pthread_mutex_unlock(&writer->mutex);
            return NULL;
        }
    }
}

static int queue_record(record_writer_t *writer, uint64_t offset, const uint8_t *data,
                        size_t length)
{
    pthread_mutex_lock(&writer->mutex);
    while (writer->count == WRITE_QUEUE_SIZE && !writer->failed)
        pthread_cond_wait(&writer->changed, &writer->mutex);
    if (writer->failed) {
        pthread_mutex_unlock(&writer->mutex);
        return -1;
    }
    size_t tail = (writer->head + writer->count) % WRITE_QUEUE_SIZE;
    queued_record_t *record = &writer->records[tail];
    record->offset = offset;
    record->length = length;
    memcpy(record->data, data, length);
    writer->count++;
    pthread_cond_signal(&writer->changed);
    pthread_mutex_unlock(&writer->mutex);
    return 0;
}

static int finish_writes(record_writer_t *writer)
{
    if (!writer->closing) {
        pthread_mutex_lock(&writer->mutex);
        writer->closing = 1;
        pthread_cond_signal(&writer->changed);
        pthread_mutex_unlock(&writer->mutex);
        pthread_join(writer->thread, NULL);
    }
    return writer->failed ? -1 : 0;
}

static int receive_until(int fd, void *packet, size_t capacity, int64_t deadline,
                         struct sockaddr_in *peer)
{
    struct pollfd socket_poll = { .fd = fd, .events = POLLIN };
    for (;;) {
        int64_t remaining = deadline - milliseconds();
        if (remaining <= 0)
            return 0;
        int ready = poll(&socket_poll, 1, (int)remaining);
        if (ready == 0)
            return 0;
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0)
            return -1;

        socklen_t peer_size = sizeof(*peer);
        ssize_t length = recvfrom(fd, packet, capacity, MSG_TRUNC,
                                  peer ? (struct sockaddr *)peer : NULL,
                                  peer ? &peer_size : NULL);
        if (length < 0 && errno == EINTR)
            continue;
        if (length < 0)
            return -1;
        if (length > 0 && (size_t)length <= capacity)
            return (int)length;
    }
}

static int send_reply(int fd, const void *reply, size_t length, transfer_stats_t *stats)
{
    if (garbler_send(fd, reply, length, stats) == (ssize_t)length)
        return 0;
    perror("send reply");
    return -1;
}

static int valid_header(const file_hdr_t *header, size_t length)
{
    if (length <= FILE_HDR_PREFIX_SIZE || length > sizeof(*header) ||
        header->type != MSG_FILE_HDR)
        return 0;

    size_t filename_size = length - FILE_HDR_PREFIX_SIZE;
    if (filename_size < 2 ||
        memchr(header->filename, '\0', filename_size) != header->filename + filename_size - 1)
        return 0;

    unsigned record_size = ntohs(header->rec_size);
    unsigned limit = ntohs(header->blast_limit);
    return (record_size == 256 || record_size == 512 || record_size == 1024) &&
           limit >= MIN_M && limit <= MAX_M;
}

static int receive_data(record_writer_t *writer, tracker_t *tracker, const uint8_t *packet,
                        size_t length, uint32_t size, uint16_t record_size, uint16_t limit,
                        transfer_stats_t *stats)
{
    data_hdr_t header;
    if (length < sizeof(header))
        return 0;
    memcpy(&header, packet, sizeof(header));
    if (ntohl(header.blast_num) != tracker->blast_num ||
        header.num_ranges == 0 || header.num_ranges > MAX_RECS_PER_PKT)
        return 0;

    rec_range_t ranges[MAX_RECS_PER_PKT];
    size_t range_bytes = header.num_ranges * sizeof(ranges[0]);
    size_t prefix = sizeof(header) + range_bytes;
    if (length < prefix)
        return 0;
    memcpy(ranges, packet + sizeof(header), range_bytes);

    uint64_t base = (uint64_t)tracker->blast_num * limit * record_size;
    unsigned next = 0;
    unsigned count = 0;
    size_t payload = 0;
    for (unsigned i = 0; i < header.num_ranges; i++) {
        unsigned start = ntohs(ranges[i].start);
        unsigned end = ntohs(ranges[i].end);
        if (start < next || end < start || end >= tracker->num_recs)
            return 0;
        ranges[i].start = (uint16_t)start;
        ranges[i].end = (uint16_t)end;
        next = end + 1;
        count += end - start + 1;
        uint64_t after_range = base + (end + 1) * record_size;
        if (after_range > size)
            after_range = size;
        payload += (size_t)(after_range - (base + start * record_size));
    }
    if (count > MAX_RECS_PER_PKT || length != prefix + payload)
        return 0;

    const uint8_t *data = packet + prefix;
    for (unsigned i = 0; i < header.num_ranges; i++) {
        for (unsigned record = ranges[i].start; record <= ranges[i].end; record++) {
            uint64_t offset = base + record * record_size;
            size_t bytes = size - offset < record_size ? (size_t)(size - offset) : record_size;
            if (tracker_mark(tracker, (uint16_t)record)) {
                if (queue_record(writer, offset, data, bytes) < 0)
                    return -1;
                stats->records_received++;
            }
            data += bytes;
        }
    }
    return 0;
}

/* Publish a complete file without overwriting an existing destination. */
static int finish_file(record_writer_t *writer, FILE **output,
                       const char *temporary, const char *destination)
{
    if (finish_writes(writer) < 0)
        return -1;
    int result = fclose(*output);
    *output = NULL;
    if (result != 0 || link(temporary, destination) != 0) {
        perror("finish output");
        return -1;
    }
    return 0;
}

static int transfer(int fd, const file_hdr_t *header, size_t header_length,
                    record_writer_t *writer, FILE **output, const char *temporary,
                    const char *destination, transfer_stats_t *stats, int64_t *finished)
{
    uint32_t size = ntohl(header->file_size);
    uint16_t record_size = ntohs(header->rec_size);
    uint16_t limit = ntohs(header->blast_limit);
    uint32_t blasts = total_blasts(size, record_size, limit);
    uint32_t completed = 0;
    tracker_t tracker;
    tracker_start(&tracker, 0, recs_in_blast(size, record_size, limit, 0));

    if (!blasts) {
        if (finish_file(writer, output, temporary, destination) < 0)
            return -1;
        *finished = milliseconds();
    }
    const file_hdr_ack_t ack = { MSG_FILE_HDR_ACK };
    if (send_reply(fd, &ack, sizeof(ack), stats) < 0)
        return -1;

    int64_t deadline = milliseconds() +
        (blasts ? RECEIVER_IDLE_SEC : BLAST_RECEIVER_LINGER_SEC) * 1000;
    uint8_t packet[MAX_DATA_PKT_SIZE];
    int length;
    while ((length = receive_until(fd, packet, sizeof(packet), deadline, NULL)) > 0) {
        if (completed < blasts)
            deadline = milliseconds() + RECEIVER_IDLE_SEC * 1000;

        if (packet[0] == MSG_FILE_HDR && (size_t)length == header_length &&
            memcmp(packet, header, header_length) == 0) {
            stats->control_retries++;
            if (!blasts)
                deadline = milliseconds() + BLAST_RECEIVER_LINGER_SEC * 1000;
            if (send_reply(fd, &ack, sizeof(ack), stats) < 0)
                return -1;
        } else if (packet[0] == MSG_DATA && completed < blasts) {
            if (receive_data(writer, &tracker, packet, (size_t)length,
                             size, record_size, limit, stats) < 0)
                return -1;
        } else if (packet[0] == MSG_IS_BLAST_OVER && length == sizeof(is_blast_over_t)) {
            is_blast_over_t query;
            memcpy(&query, packet, sizeof(query));
            uint32_t blast = ntohl(query.blast_num);
            if (blast >= blasts || blast > completed)
                continue;

            rec_miss_t reply = { .type = MSG_REC_MISS, .blast_num = query.blast_num };
            size_t reply_length = REC_MISS_PREFIX_SIZE;
            if (blast == completed) {
                reply_length = tracker_make_rec_miss(&tracker, &reply);
                if (tracker_done(&tracker)) {
                    completed++;
                    if (completed < blasts) {
                        tracker_start(&tracker, completed,
                                      recs_in_blast(size, record_size, limit, completed));
                    } else {
                        if (finish_file(writer, output, temporary, destination) < 0)
                            return -1;
                        *finished = milliseconds();
                        deadline = *finished + BLAST_RECEIVER_LINGER_SEC * 1000;
                    }
                }
            } else {
                stats->control_retries++;
                if (completed == blasts && blast == blasts - 1)
                    deadline = milliseconds() + BLAST_RECEIVER_LINGER_SEC * 1000;
            }
            if (send_reply(fd, &reply, reply_length, stats) < 0)
                return -1;
        }
    }
    if (length < 0) {
        perror("receive packet");
        return -1;
    }
    if (completed != blasts) {
        fputs("Timed out waiting for the rest of the file.\n", stderr);
        return -1;
    }
    return 0;
}

static unsigned number(const char *text, unsigned min, unsigned max)
{
    char *end;
    errno = 0;
    unsigned long value = strtoul(text, &end, 10);
    if (errno || end == text || *end || value < min || value > max) {
        fprintf(stderr, "Expected a number from %u to %u, got '%s'.\n", min, max, text);
        exit(EXIT_FAILURE);
    }
    return (unsigned)value;
}

static int receive_file(int fd, const char *destination, transfer_stats_t *stats,
                        uint32_t *bytes, int64_t *started, int64_t *finished)
{
    file_hdr_t header;
    struct sockaddr_in peer;
    int64_t deadline = milliseconds() + RECEIVER_IDLE_SEC * 1000;
    int length;
    do {
        length = receive_until(fd, &header, sizeof(header), deadline, &peer);
        if (length <= 0) {
            if (length < 0)
                perror("receive header");
            else
                fputs("Timed out waiting for a file header.\n", stderr);
            return -1;
        }
    } while (!valid_header(&header, (size_t)length));
    *started = milliseconds();
    *bytes = ntohl(header.file_size);
    if (connect(fd, (struct sockaddr *)&peer, sizeof(peer)) < 0) {
        perror("connect UDP");
        return -1;
    }

    const char suffix[] = ".part.XXXXXX";
    size_t destination_length = strlen(destination);
    char *temporary = malloc(destination_length + sizeof(suffix));
    if (!temporary) {
        perror("allocate output path");
        return -1;
    }
    memcpy(temporary, destination, destination_length);
    memcpy(temporary + destination_length, suffix, sizeof(suffix));

    int output_fd = mkstemp(temporary);
    int result = -1;
    if (output_fd < 0) {
        perror("create temporary output");
    } else {
        FILE *output = fdopen(output_fd, "wb");
        if (output) {
            record_writer_t writer = {
                .output = output, .mutex = PTHREAD_MUTEX_INITIALIZER,
                .changed = PTHREAD_COND_INITIALIZER,
            };
            int error = pthread_create(&writer.thread, NULL, write_records, &writer);
            if (error) {
                fprintf(stderr, "start writer: %s\n", strerror(error));
            } else {
                result = transfer(fd, &header, (size_t)length, &writer, &output,
                                  temporary, destination, stats, finished);
                if (finish_writes(&writer) < 0)
                    result = -1;
            }
            pthread_cond_destroy(&writer.changed);
            pthread_mutex_destroy(&writer.mutex);
            if (output)
                fclose(output);
        } else {
            perror("open temporary output");
            close(output_fd);
        }
        unlink(temporary);
    }
    free(temporary);
    return result;
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "Usage: %s PORT OUTPUT [LOSS_PERCENT]\n", argv[0]);
        return EXIT_FAILURE;
    }
    struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(number(argv[1], 1, 65535)),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    transfer_stats_t stats = { .loss = argc > 3 ? number(argv[3], 0, 100) : 0 };
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        perror("bind UDP");
        if (fd >= 0)
            close(fd);
        return EXIT_FAILURE;
    }
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    uint32_t bytes = 0;
    int64_t started = milliseconds();
    int64_t finished = 0;
    int result = receive_file(fd, argv[2], &stats, &bytes, &started, &finished);
    print_stats("receiver", &stats, finished ? bytes : 0,
                (finished ? finished : milliseconds()) - started);
    close(fd);
    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
