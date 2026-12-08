#define _POSIX_C_SOURCE 200809L

#include "edev_log.h"
#include "edev_common.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static off_t file_size(const char *path)
{
    struct stat info;
    assert(stat(path, &info) == 0);
    return info.st_size;
}

static void truncate_log(const char *path)
{
    FILE *file = fopen(path, "w");
    assert(file != NULL);
    assert(fclose(file) == 0);
}

/* 等待后台写入可见，超时则让测试失败，避免一直等待。 */
static void wait_for_growth(const char *path, off_t previous_size)
{
    const struct timespec interval = {.tv_nsec = 10000000L};
    for (unsigned i = 0; i < 500; ++i) {
        if (file_size(path) > previous_size) {
            return;
        }
        nanosleep(&interval, NULL);
    }
    assert(file_size(path) > previous_size);
}

static void test_timed_flush_and_shutdown(const char *path)
{
    FILE *file = fopen(path, "w");
    assert(file != NULL);
    assert(fputs("existing\n", file) >= 0);
    assert(fclose(file) == 0);
    off_t original_size = file_size(path);

    assert(edev_log_init(path, EDEV_LOG_WARN) == EDEV_OK);
    assert(edev_log_init(path, EDEV_LOG_DEBUG) == EDEV_ERR_INVAL);
    LOG_INFO("filtered");
    LOG_WARN("timed flush");
    /* 只入队一行也应定时写入，验证此时尚未调用 shutdown。 */
    wait_for_growth(path, original_size);

    char message[2048];
    memset(message, 'x', sizeof(message) - 1);
    message[sizeof(message) - 1] = '\0';
    LOG_ERROR("%s", message);
    LOG_WARN("tail\nline");
    edev_log_shutdown();
    edev_log_shutdown();

    edev_log_stats_t stats = edev_log_get_stats();
    assert(stats.dropped_lines == 0 && stats.io_error == 0);
    file = fopen(path, "r");
    assert(file != NULL);
    char line[2048];
    assert(fgets(line, sizeof(line), file) && strcmp(line, "existing\n") == 0);
    assert(fgets(line, sizeof(line), file) && strstr(line, "timed flush\n"));
    assert(fgets(line, sizeof(line), file) && strlen(line) == 1023 && line[1022] == '\n');
    assert(fgets(line, sizeof(line), file) && strstr(line, "tail line\n"));
    assert(fgets(line, sizeof(line), file) == NULL && feof(file));
    assert(fclose(file) == 0);
}

enum {
    PRODUCER_COUNT = 4,
    RECORDS_PER_PRODUCER = 50000,
    RECORD_COUNT = PRODUCER_COUNT * RECORDS_PER_PRODUCER,
};

static void *produce_logs(void *arg)
{
    unsigned first_id = *(const unsigned *)arg * RECORDS_PER_PRODUCER;
    for (unsigned i = 0; i < RECORDS_PER_PRODUCER; ++i) {
        unsigned id = first_id + i;
        edev_log_write(EDEV_LOG_INFO, "producer.c", 7, "record=%06u check=%06u",
                       id, RECORD_COUNT - id);
    }
    return NULL;
}

static void *close_logs(void *arg)
{
    EDEV_UNUSED(arg);
    edev_log_shutdown();
    return NULL;
}

static void test_concurrent_write(const char *path)
{
    truncate_log(path);
    assert(edev_log_init(path, EDEV_LOG_INFO) == EDEV_OK);
    pthread_t producers[PRODUCER_COUNT];
    unsigned indexes[PRODUCER_COUNT];
    for (unsigned i = 0; i < PRODUCER_COUNT; ++i) {
        indexes[i] = i;
        assert(pthread_create(&producers[i], NULL, produce_logs, &indexes[i]) == 0);
    }
    for (unsigned i = 0; i < PRODUCER_COUNT; ++i) {
        assert(pthread_join(producers[i], NULL) == 0);
    }

    pthread_t closer;
    assert(pthread_create(&closer, NULL, close_logs, NULL) == 0);
    edev_log_shutdown();
    assert(pthread_join(closer, NULL) == 0);

    /* 每行核对完整字段和唯一编号，区分满载丢弃与重复、内容交叉或漏写。 */
    unsigned char *seen = calloc(RECORD_COUNT, sizeof(*seen));
    assert(seen != NULL);
    FILE *file = fopen(path, "r");
    assert(file != NULL);
    unsigned count = 0;
    char line[128];
    while (fgets(line, sizeof(line), file)) {
        const char *fields = strstr(line, "] [INFO] [producer.c:7] ");
        assert(fields != NULL);
        unsigned id;
        unsigned check;
        int parsed_len = 0;
        assert(sscanf(fields, "] [INFO] [producer.c:7] record=%u check=%u%n",
                      &id, &check, &parsed_len) == 2);
        assert(strcmp(fields + parsed_len, "\n") == 0);
        assert(id < RECORD_COUNT && check == RECORD_COUNT - id && seen[id] == 0);
        seen[id] = 1;
        ++count;
    }
    assert(feof(file));
    assert(fclose(file) == 0);
    free(seen);

    edev_log_stats_t stats = edev_log_get_stats();
    assert(stats.io_error == 0 && count > 0 && count + stats.dropped_lines == RECORD_COUNT);
    printf("async_log: %u submitted, %u written, %llu dropped\n",
           (unsigned)RECORD_COUNT, count, (unsigned long long)stats.dropped_lines);
}

static void test_disk_error_retry(const char *path)
{
    truncate_log(path);
    struct rlimit original;
    assert(getrlimit(RLIMIT_FSIZE, &original) == 0);
    struct sigaction ignore = {.sa_handler = SIG_IGN};
    struct sigaction previous;
    assert(sigemptyset(&ignore.sa_mask) == 0);
    assert(sigaction(SIGXFSZ, &ignore, &previous) == 0);

    /* 用文件大小上限制造短写和 EFBIG，不依赖真实磁盘写满。 */
    const struct rlimit partial = {.rlim_cur = 32, .rlim_max = original.rlim_max};
    assert(setrlimit(RLIMIT_FSIZE, &partial) == 0);
    assert(edev_log_init(path, EDEV_LOG_INFO) == EDEV_OK);
    const char expected[] = " [INFO] [retry.c:9] retry from the first unwritten byte\n";
    edev_log_write(EDEV_LOG_INFO, "retry.c", 9, "retry from the first unwritten byte");
    const struct timespec interval = {.tv_nsec = 10000000L};
    for (unsigned i = 0; i < 500 && edev_log_get_stats().io_error == 0; ++i) {
        nanosleep(&interval, NULL);
    }
    assert(edev_log_get_stats().io_error == EFBIG && file_size(path) == 32);

    assert(setrlimit(RLIMIT_FSIZE, &original) == 0);
    wait_for_growth(path, 32);
    edev_log_shutdown();
    FILE *file = fopen(path, "r");
    assert(file != NULL);
    char line[256];
    size_t timestamp_len = sizeof("[0000-00-00 00:00:00.000]") - 1;
    assert(fgets(line, sizeof(line), file) && strlen(line) == timestamp_len + strlen(expected));
    assert(strcmp(line + timestamp_len, expected) == 0);
    assert(fgets(line, sizeof(line), file) == NULL && feof(file));
    assert(fclose(file) == 0);

    /* 持续错误遇到关闭时应返回，并保留 I/O 错误供调用方查询。 */
    truncate_log(path);
    const struct rlimit full = {.rlim_cur = 0, .rlim_max = original.rlim_max};
    assert(setrlimit(RLIMIT_FSIZE, &full) == 0);
    assert(edev_log_init(path, EDEV_LOG_INFO) == EDEV_OK);
    assert(edev_log_get_stats().io_error == 0);
    for (unsigned i = 0; i < 256; ++i) {
        LOG_INFO("%01024u", i);
    }
    edev_log_shutdown();
    edev_log_stats_t stats = edev_log_get_stats();
    assert(stats.io_error == EFBIG && stats.dropped_lines > 0 && file_size(path) == 0);
    assert(setrlimit(RLIMIT_FSIZE, &original) == 0);
    assert(sigaction(SIGXFSZ, &previous, NULL) == 0);
}

static double elapsed_since(struct timespec start)
{
    struct timespec end;
    assert(clock_gettime(CLOCK_MONOTONIC, &end) == 0);
    return (double)(end.tv_sec - start.tv_sec) + (double)(end.tv_nsec - start.tv_nsec) / 1e9;
}

/* 比较相同行格式与最终 fsync，基准组每行 fprintf + fflush。 */
static void bench_log(const char *path)
{
    enum { BENCH_COUNT = 20000 };
    struct timespec start;
    assert(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
    assert(edev_log_init(path, EDEV_LOG_INFO) == EDEV_OK);
    for (unsigned i = 0; i < BENCH_COUNT; ++i) {
        edev_log_write(EDEV_LOG_INFO, "bench.c", 1, "record=%06u", i);
    }
    edev_log_shutdown();
    double async_sec = elapsed_since(start);
    edev_log_stats_t stats = edev_log_get_stats();
    assert(stats.io_error == 0);
    off_t async_bytes = file_size(path);

    assert(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
    FILE *file = fopen(path, "w");
    assert(file != NULL);
    for (unsigned i = 0; i < BENCH_COUNT; ++i) {
        struct timespec now;
        struct tm local;
        char timestamp[20];
        assert(clock_gettime(CLOCK_REALTIME, &now) == 0);
        assert(localtime_r(&now.tv_sec, &local) != NULL);
        assert(strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &local) != 0);
        assert(fprintf(file, "[%s.%03ld] [INFO] [bench.c:1] record=%06u\n",
                       timestamp, now.tv_nsec / 1000000L, i) > 0);
        assert(fflush(file) == 0);
    }
    assert(fsync(fileno(file)) == 0);
    assert(fclose(file) == 0);
    double sync_sec = elapsed_since(start);

    printf("async_log bench: %u submitted, %llu dropped, async %.6fs, sync %.6fs\n",
           (unsigned)BENCH_COUNT, (unsigned long long)stats.dropped_lines, async_sec, sync_sec);
    /* 只有两组记录都完整写入时才比较倍速。 */
    if (stats.dropped_lines == 0) {
        assert(async_bytes == file_size(path));
        printf("async_log bench: %.2fx sync/async time ratio at equal bytes written\n",
               sync_sec / async_sec);
    }
}

int main(int argc, char **argv)
{
    /* 测试和基准统一用固定时区，排除系统时区文件查询对逐行计时的影响。 */
    assert(setenv("TZ", "UTC0", 1) == 0);
    tzset();
    char path[] = "/tmp/edev-async-log-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && close(fd) == 0);

    if (argc == 2 && strcmp(argv[1], "--bench") == 0) {
        bench_log(path);
    } else {
        assert(argc == 1);
        test_timed_flush_and_shutdown(path);
        test_concurrent_write(path);
        test_disk_error_retry(path);
        puts("test_async_log passed!");
    }

    assert(unlink(path) == 0);
    return 0;
}
