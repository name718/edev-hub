#define _POSIX_C_SOURCE 200809L

#include "edev_log.h"
#include "edev_common.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum {
    LOG_BUFFER_CAP = 64 * 1024,
    LOG_LINE_CAP = 1024,
    LOG_FLUSH_INTERVAL_SEC = 1,
};

EDEV_STATIC_ASSERT(LOG_LINE_CAP <= LOG_BUFFER_CAP, "单行日志必须能放入空缓冲区");

typedef struct {
    char   data[LOG_BUFFER_CAP];
    size_t used;
} log_buffer_t;

static struct {
    pthread_mutex_t mutex;
    pthread_cond_t  ready;
    pthread_t       worker;
    int             fd;
    log_buffer_t    buffers[2];
    log_buffer_t    *front;         /* 业务线程当前追加日志的缓冲区 */
    log_buffer_t    *back;          /* 空闲，或已交给后台处理的缓冲区 */
    bool            back_ready;     /* 后台处理完成之前，业务线程不能复用 back */
    bool            stopping;       /* 开始关闭后禁止新的日志入队 */
    edev_log_stats_t stats;
} g_log = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .ready = PTHREAD_COND_INITIALIZER,
    .fd = -1,
};

/* 级别独立于缓冲状态，低级别日志无需抢锁。 */
static _Atomic(edev_log_level_t) g_level = EDEV_LOG_INFO;
static const char *const level_names[] = {"DEBUG", "INFO", "WARN", "ERROR"};

/* 调用方持锁，且 back 已空闲。只交换角色，不搬运日志字节。 */
static void handoff_front(void)
{
    log_buffer_t *available = g_log.back;
    g_log.back = g_log.front;
    g_log.front = available;
    g_log.back_ready = true;
}

static int write_batch(int fd, const log_buffer_t *batch, size_t *written)
{
    while (*written < batch->used) {
        ssize_t count = write(fd, batch->data + *written, batch->used - *written);
        if (count > 0) {
            *written += (size_t)count;
        } else if (count == 0) {
            return EIO;
        } else if (errno != EINTR) {
            return errno;
        }
        /* 短写推进偏移，被信号中断则重试当前还没写入的部分。 */
    }
    return 0;
}

/* 使用同一个绝对截止时间，虚假唤醒不重新计时。重试也有间隔，避免磁盘错误时空转。 */
static void wait_for_batch(bool retrying)
{
    struct timespec deadline;
    if (clock_gettime(CLOCK_REALTIME, &deadline) != 0) {
        return;
    }
    deadline.tv_sec += LOG_FLUSH_INTERVAL_SEC;
    while (!g_log.stopping && (retrying || !g_log.back_ready)) {
        if (pthread_cond_timedwait(&g_log.ready, &g_log.mutex, &deadline) != 0) {
            break;
        }
    }
}

static void *log_worker(void *unused)
{
    EDEV_UNUSED(unused);
    pthread_mutex_lock(&g_log.mutex);
    int fd = g_log.fd;
    size_t written = 0;
    int error = 0;
    for (;;) {
        if (!g_log.stopping && (!g_log.back_ready || error != 0)) {
            wait_for_batch(error != 0);
        }

        if (!g_log.back_ready) {
            if (g_log.front->used == 0) {
                if (g_log.stopping) {
                    break;
                }
                continue;
            }
            /* 定时或退出时主动交接，未填满的 front 也要写入。 */
            handoff_front();
        }

        log_buffer_t *batch = g_log.back;
        /* back_ready 保证这批数据归后台独占。写文件时让出锁，前端可继续追加。 */
        pthread_mutex_unlock(&g_log.mutex);
        error = write_batch(fd, batch, &written);
        pthread_mutex_lock(&g_log.mutex);

        if (error != 0) {
            g_log.stats.io_error = error;
            /* 运行时保留批次和偏移，等待重试。关闭时遇到持续错误则结束并保留错误码。 */
            if (g_log.stopping) {
                break;
            }
            continue;
        }

        batch->used = 0;
        g_log.back_ready = false;
        written = 0;
    }
    pthread_mutex_unlock(&g_log.mutex);
    return NULL;
}

int edev_log_init(const char *file_path, edev_log_level_t level)
{
    if (file_path == NULL || file_path[0] == '\0' || (unsigned)level > EDEV_LOG_ERROR) {
        return EDEV_ERR_INVAL;
    }

    pthread_mutex_lock(&g_log.mutex);
    if (g_log.fd >= 0) {
        pthread_mutex_unlock(&g_log.mutex);
        return EDEV_ERR_INVAL;
    }

    int fd = open(file_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) {
        pthread_mutex_unlock(&g_log.mutex);
        return EDEV_ERR_IO;
    }

    g_log.fd = fd;
    g_log.front = &g_log.buffers[0];
    g_log.back = &g_log.buffers[1];
    g_log.front->used = 0;
    g_log.back->used = 0;
    g_log.back_ready = false;
    g_log.stopping = false;
    if (pthread_create(&g_log.worker, NULL, log_worker, NULL) != 0) {
        g_log.fd = -1;
        close(fd);
        pthread_mutex_unlock(&g_log.mutex);
        return EDEV_ERR_IO;
    }
    g_log.stats = (edev_log_stats_t){0};
    atomic_store_explicit(&g_level, level, memory_order_relaxed);
    pthread_mutex_unlock(&g_log.mutex);
    return EDEV_OK;
}

void edev_log_set_level(edev_log_level_t level)
{
    if ((unsigned)level <= EDEV_LOG_ERROR) {
        atomic_store_explicit(&g_level, level, memory_order_relaxed);
    }
}

edev_log_level_t edev_log_get_level(void)
{
    return atomic_load_explicit(&g_level, memory_order_relaxed);
}

edev_log_stats_t edev_log_get_stats(void)
{
    pthread_mutex_lock(&g_log.mutex);
    edev_log_stats_t stats = g_log.stats;
    pthread_mutex_unlock(&g_log.mutex);
    return stats;
}

static size_t format_line(char *out, edev_log_level_t level, const char *file, int line,
                          const char *fmt, va_list args)
{
    struct timespec now;
    struct tm local;
    char timestamp[sizeof("0000-00-00 00:00:00")];
    long millis = 0;
    if (clock_gettime(CLOCK_REALTIME, &now) == 0 && localtime_r(&now.tv_sec, &local) != NULL &&
        strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &local) != 0) {
        millis = now.tv_nsec / 1000000L;
    } else {
        memcpy(timestamp, "0000-00-00 00:00:00", sizeof(timestamp));
    }

    /* 留出换行位置。返回值可能是截断前的长度，实际字符数最多是容量减一。 */
    size_t capacity = LOG_LINE_CAP - 1;
    int prefix = snprintf(out, capacity, "[%s.%03ld] [%s] [%s:%d] ",
                          timestamp, millis, level_names[level], file == NULL ? "?" : file, line);
    if (prefix < 0) {
        return 0;
    }
    size_t used = (size_t)prefix < capacity ? (size_t)prefix : capacity - 1;
    size_t remaining = capacity - used;
    int message = vsnprintf(out + used, remaining, fmt, args);
    if (message < 0) {
        return 0;
    }
    used += (size_t)message < remaining ? (size_t)message : remaining - 1;

    /* 将消息中的换行折成空格，保证每条记录只占一行。 */
    for (size_t i = 0; i < used; ++i) {
        if (out[i] == '\n' || out[i] == '\r') {
            out[i] = ' ';
        }
    }
    out[used++] = '\n';
    out[used] = '\0';
    return used;
}

void edev_log_write(edev_log_level_t level, const char *file, int line, const char *fmt, ...)
{
    if ((unsigned)level > EDEV_LOG_ERROR || level < edev_log_get_level() || fmt == NULL) {
        return;
    }

    /* 各线程先在自己的栈上格式化，持锁期间只操作共享缓冲。 */
    char record[LOG_LINE_CAP];
    va_list args;
    va_start(args, fmt);
    size_t len = format_line(record, level, file, line, fmt, args);
    va_end(args);
    if (len == 0) {
        return;
    }

    pthread_mutex_lock(&g_log.mutex);
    if (g_log.fd < 0 || g_log.stopping) {
        pthread_mutex_unlock(&g_log.mutex);
        return;
    }

    if (len > sizeof(g_log.front->data) - g_log.front->used) {
        if (g_log.back_ready) {
            /* 后台仍占用旧缓冲，当前日志整条丢弃，已入队内容保留。 */
            ++g_log.stats.dropped_lines;
            pthread_mutex_unlock(&g_log.mutex);
            return;
        }

        handoff_front();
        pthread_cond_signal(&g_log.ready);
    }

    memcpy(g_log.front->data + g_log.front->used, record, len);
    g_log.front->used += len;
    pthread_mutex_unlock(&g_log.mutex);
}

void edev_log_shutdown(void)
{
    pthread_mutex_lock(&g_log.mutex);
    if (g_log.stopping) {
        /* 并发关闭时，只有发起关闭的线程负责 join 和关闭文件。 */
        while (g_log.stopping) {
            pthread_cond_wait(&g_log.ready, &g_log.mutex);
        }
        pthread_mutex_unlock(&g_log.mutex);
        return;
    }
    int fd = g_log.fd;
    if (fd < 0) {
        pthread_mutex_unlock(&g_log.mutex);
        return;
    }

    pthread_t worker = g_log.worker;
    g_log.stopping = true;
    pthread_cond_broadcast(&g_log.ready);
    pthread_mutex_unlock(&g_log.mutex);

    /* 等后台排空缓冲并退出，再同步和关闭文件。等待期间不占用日志锁。 */
    pthread_join(worker, NULL);
    int result;
    do {
        result = fsync(fd);
    } while (result < 0 && errno == EINTR);
    int error = result < 0 ? errno : 0;
    if (close(fd) < 0 && error == 0) {
        error = errno;
    }

    pthread_mutex_lock(&g_log.mutex);
    if (error != 0) {
        g_log.stats.io_error = error;
    }
    g_log.fd = -1;
    g_log.stopping = false;
    pthread_cond_broadcast(&g_log.ready);
    pthread_mutex_unlock(&g_log.mutex);
}
