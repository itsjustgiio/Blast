/* Owner: Gio */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "garbler.h"
#include "tracker.h"

#define CONTROL_ATTEMPTS 15
#define BLAST_BUFFERS 2

static volatile sig_atomic_t alarm_expired;
static sigset_t alarm_mask;
static sigset_t receive_mask;

static void on_alarm(int signal_number)
{
    (void)signal_number;
    alarm_expired = 1;
}

static int setup_alarm(void)
{
    struct sigaction action = { .sa_handler = on_alarm };
    sigemptyset(&action.sa_mask);
    sigemptyset(&alarm_mask);
    sigaddset(&alarm_mask, SIGALRM);
    if (sigaction(SIGALRM, &action, NULL) < 0)
        return -1;

    /* The reader inherits this mask. Only the network thread unblocks SIGALRM. */
    int error = pthread_sigmask(SIG_BLOCK, &alarm_mask, &receive_mask);
    if (error) {
        errno = error;
        return -1;
    }
    sigdelset(&receive_mask, SIGALRM);
    return 0;
}

static int send_packet(int fd, const void *packet, size_t length, transfer_stats_t *stats)
{
    if (garbler_send(fd, packet, length, stats) == (ssize_t)length)
        return 0;
    perror("send");
    return -1;
}

static int receive_reply(int fd, void *reply, size_t capacity)
{
    while (!alarm_expired) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(fd, &readable);
        /* Atomically unblock SIGALRM while waiting, leaving no check/wait race. */
        int ready = pselect(fd + 1, &readable, NULL, NULL, NULL, &receive_mask);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0)
            return -1;
        if (alarm_expired)
            break;

        ssize_t length = recv(fd, reply, capacity, MSG_TRUNC | MSG_DONTWAIT);
        if (length < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (length < 0)
            return -1;
        if (length > 0 && (size_t)length <= capacity)
            return (int)length;
    }
    return 0;
}

static void clear_alarm(void)
{
    const struct timespec immediate = { 0, 0 };
    alarm(0);
    /* A reply can win the readiness race while an alarm is pending. */
    while (sigtimedwait(&alarm_mask, NULL, &immediate) < 0 && errno == EINTR)
        ;
}

static int receive_missing(const rec_miss_t *reply, size_t length,
                           uint32_t blast, uint16_t records)
{
    if (length < REC_MISS_PREFIX_SIZE || reply->type != MSG_REC_MISS ||
        ntohl(reply->blast_num) != blast)
        return -1;
    unsigned ranges = ntohs(reply->num_ranges);
    if (ranges > MAX_MISS_RANGES ||
        length != REC_MISS_PREFIX_SIZE + ranges * sizeof(rec_range_t))
        return -1;

    unsigned next = 0;
    for (unsigned i = 0; i < ranges; i++) {
        unsigned start = ntohs(reply->ranges[i].start);
        unsigned end = ntohs(reply->ranges[i].end);
        if (start < next || end < start || end >= records)
            return -1;
        next = end + 1;
    }
    return (int)ranges;
}

typedef struct {
    uint8_t *data;
    size_t length;
    int ready;
} blast_buffer_t;

typedef struct {
    FILE *input;
    uint32_t size;
    size_t blast_capacity;
    blast_buffer_t buffers[BLAST_BUFFERS];
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    int stop;
    int failed;
} blast_reader_t;

static void *read_blasts(void *argument)
{
    blast_reader_t *reader = argument;
    uint64_t offset = 0;
    unsigned slot = 0;
    while (offset < reader->size) {
        blast_buffer_t *buffer = &reader->buffers[slot];
        pthread_mutex_lock(&reader->mutex);
        while (buffer->ready && !reader->stop)
            pthread_cond_wait(&reader->changed, &reader->mutex);
        int stop = reader->stop;
        pthread_mutex_unlock(&reader->mutex);
        if (stop)
            break;

        size_t bytes = reader->size - offset;
        if (bytes > reader->blast_capacity)
            bytes = reader->blast_capacity;
        size_t received = fread(buffer->data, 1, bytes, reader->input);

        pthread_mutex_lock(&reader->mutex);
        reader->failed = received != bytes;
        buffer->length = received;
        buffer->ready = !reader->failed;
        pthread_cond_signal(&reader->changed);
        pthread_mutex_unlock(&reader->mutex);
        if (received != bytes)
            break;
        offset += received;
        slot = (slot + 1) % BLAST_BUFFERS;
    }
    return NULL;
}

/* The sender emits one contiguous range per DATA packet. */
static int send_records(int fd, const blast_buffer_t *buffer, uint16_t record_size,
                        uint32_t blast, unsigned start, unsigned end,
                        int retransmission, transfer_stats_t *stats)
{
    uint8_t packet[MAX_UDP_PAYLOAD];
    const size_t prefix = sizeof(data_hdr_t) + sizeof(rec_range_t);
    const unsigned records_per_packet = (sizeof(packet) - prefix) / record_size;
    size_t offset = start * record_size;

    while (start <= end) {
        unsigned count = end - start + 1;
        if (count > records_per_packet)
            count = records_per_packet;
        size_t bytes = count * record_size;
        if (bytes > buffer->length - offset)
            bytes = buffer->length - offset;
        data_hdr_t header = { MSG_DATA, htonl(blast), 1 };
        rec_range_t range = { htons(start), htons(start + count - 1) };
        memcpy(packet, &header, sizeof(header));
        memcpy(packet + sizeof(header), &range, sizeof(range));
        memcpy(packet + prefix, buffer->data + offset, bytes);
        stats->records_transmitted += count;
        if (retransmission)
            stats->records_retransmitted += count;
        if (send_packet(fd, packet, prefix + bytes, stats) != 0)
            return -1;
        start += count;
        offset += bytes;
    }
    return 0;
}

static int wait_for_control(int fd, uint32_t blast, uint16_t records, rec_miss_t *reply)
{
    int received;
    while ((received = receive_reply(fd, reply, sizeof(*reply))) > 0) {
        if (!records) {
            if (received == (int)sizeof(file_hdr_ack_t) && reply->type == MSG_FILE_HDR_ACK)
                return 0;
        } else {
            int ranges = receive_missing(reply, (size_t)received, blast, records);
            if (ranges >= 0)
                return ranges;
        }
    }
    return received < 0 ? -1 : -2;
}

static int exchange(int fd, const void *request, size_t length, uint32_t blast,
                    uint16_t records, rec_miss_t *reply, transfer_stats_t *stats)
{
    for (int attempt = 0; attempt < CONTROL_ATTEMPTS; attempt++) {
        if (attempt)
            stats->control_retries++;
        if (send_packet(fd, request, length, stats) != 0)
            return -1;
        alarm_expired = 0;
        alarm(BLAST_SENDER_TIMEOUT_SEC);
        int result = wait_for_control(fd, blast, records, reply);
        int receive_error = errno;
        clear_alarm();

        if (result >= 0)
            return result;
        if (result == -1) {
            errno = receive_error;
            perror("receive reply");
            return -1;
        }
    }
    fputs("Timed out waiting for the receiver.\n", stderr);
    return -1;
}

static int transmit_blast(int fd, const blast_buffer_t *buffer, uint32_t blast,
                          uint16_t records, uint16_t record_size, transfer_stats_t *stats)
{
    if (send_records(fd, buffer, record_size, blast, 0, records - 1, 0, stats) < 0)
        return -1;

    is_blast_over_t query = { MSG_IS_BLAST_OVER, htonl(blast) };
    rec_miss_t reply;
    int ranges;
    while ((ranges = exchange(fd, &query, sizeof(query), blast, records, &reply, stats)) > 0) {
        for (int i = 0; i < ranges; i++) {
            if (send_records(fd, buffer, record_size, blast, ntohs(reply.ranges[i].start),
                             ntohs(reply.ranges[i].end), 1, stats) < 0)
                return -1;
        }
    }
    return ranges;
}

static int transmit_file(int fd, blast_reader_t *reader, uint16_t record_size,
                         uint16_t limit, transfer_stats_t *stats)
{
    uint32_t blasts = total_blasts(reader->size, record_size, limit);
    for (uint32_t blast = 0; blast < blasts; blast++) {
        blast_buffer_t *buffer = &reader->buffers[blast % BLAST_BUFFERS];
        pthread_mutex_lock(&reader->mutex);
        while (!buffer->ready && !reader->failed)
            pthread_cond_wait(&reader->changed, &reader->mutex);
        int ready = buffer->ready;
        pthread_mutex_unlock(&reader->mutex);
        if (!ready) {
            fputs("Failed to read the source file.\n", stderr);
            return -1;
        }

        uint16_t records = recs_in_blast(reader->size, record_size, limit, blast);
        if (transmit_blast(fd, buffer, blast, records, record_size, stats) < 0)
            return -1;

        pthread_mutex_lock(&reader->mutex);
        buffer->ready = 0;
        pthread_cond_signal(&reader->changed);
        pthread_mutex_unlock(&reader->mutex);
    }
    return 0;
}

static int transfer(int fd, FILE *input, const char *name, uint32_t size,
                    uint16_t record_size, uint16_t limit, transfer_stats_t *stats)
{
    file_hdr_t header = { MSG_FILE_HDR, htonl(size), htons(record_size), htons(limit), "" };
    size_t filename_bytes = strlen(name) + 1;
    memcpy(header.filename, name, filename_bytes);
    rec_miss_t reply;
    if (exchange(fd, &header, FILE_HDR_PREFIX_SIZE + filename_bytes, 0, 0, &reply, stats) < 0)
        return -1;
    if (size == 0)
        return 0;

    blast_reader_t reader = {
        .input = input, .size = size, .blast_capacity = (size_t)limit * record_size,
        .mutex = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER,
    };
    uint8_t *storage = malloc(BLAST_BUFFERS * reader.blast_capacity);
    if (!storage) {
        perror("allocate blast buffers");
        return -1;
    }
    for (unsigned slot = 0; slot < BLAST_BUFFERS; slot++)
        reader.buffers[slot].data = storage + slot * reader.blast_capacity;

    pthread_t thread;
    int error = pthread_create(&thread, NULL, read_blasts, &reader);
    int result = -1;
    if (error) {
        fprintf(stderr, "start reader: %s\n", strerror(error));
    } else {
        result = transmit_file(fd, &reader, record_size, limit, stats);
        pthread_mutex_lock(&reader.mutex);
        reader.stop = 1;
        pthread_cond_signal(&reader.changed);
        pthread_mutex_unlock(&reader.mutex);
        pthread_join(thread, NULL);
    }
    pthread_cond_destroy(&reader.changed);
    pthread_mutex_destroy(&reader.mutex);
    free(storage);
    return result;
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

int main(int argc, char **argv)
{
    if (argc < 4 || argc > 7) {
        fprintf(stderr, "Usage: %s IPv4 PORT FILE [RECORD_SIZE [BLAST_LIMIT [LOSS_PERCENT]]]\n", argv[0]);
        return EXIT_FAILURE;
    }
    struct sockaddr_in peer = { .sin_family = AF_INET, .sin_port = htons(number(argv[2], 1, 65535)) };
    if (inet_pton(AF_INET, argv[1], &peer.sin_addr) != 1) {
        fputs("Expected an IPv4 address.\n", stderr);
        return EXIT_FAILURE;
    }
    unsigned record_size = argc > 4 ? number(argv[4], 256, MAX_REC_SIZE) : DEFAULT_REC_SIZE;
    if (record_size != 256 && record_size != 512 && record_size != 1024) {
        fputs("Record size must be 256, 512, or 1024.\n", stderr);
        return EXIT_FAILURE;
    }
    unsigned limit = argc > 5 ? number(argv[5], MIN_M, MAX_M) : DEFAULT_M;
    transfer_stats_t stats = { .loss = argc > 6 ? number(argv[6], 0, 100) : 0 };
    const char *name = strrchr(argv[3], '/');
    name = name ? name + 1 : argv[3];
    if (!*name || strlen(name) >= MAX_FILENAME) {
        fputs("Invalid source filename length.\n", stderr);
        return EXIT_FAILURE;
    }

    FILE *input = fopen(argv[3], "rb");
    if (!input) {
        perror("open input");
        return EXIT_FAILURE;
    }
    struct stat file;
    if (fstat(fileno(input), &file) < 0 || !S_ISREG(file.st_mode) ||
        file.st_size < 0 || (uint64_t)file.st_size > UINT32_MAX) {
        fputs("Expected a regular file of at most 4294967295 bytes.\n", stderr);
        fclose(input);
        return EXIT_FAILURE;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&peer, sizeof(peer)) < 0) {
        perror("connect UDP");
        if (fd >= 0)
            close(fd);
        fclose(input);
        return EXIT_FAILURE;
    }
    if (fd >= FD_SETSIZE || setup_alarm() < 0) {
        if (fd >= FD_SETSIZE)
            errno = EMFILE;
        perror("initialize sender timeout");
        close(fd);
        fclose(input);
        return EXIT_FAILURE;
    }
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    int64_t started = milliseconds();
    int result = transfer(fd, input, name, (uint32_t)file.st_size, record_size, limit, &stats);
    print_stats("sender", &stats, result == 0 ? (uint32_t)file.st_size : 0,
                milliseconds() - started);
    close(fd);
    fclose(input);
    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
