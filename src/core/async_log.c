#define _POSIX_C_SOURCE 200809L

#include "edev_log.h"
#include "edev_common.h"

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
};

EDEV_STATIC_ASSERT(LOG_LINE_CAP <= LOG_BUFFER_CAP, "单行日志必须能放入空缓冲区");

typedef struct {
    char   data[LOG_BUFFER_CAP];
    size_t used;
} log_buffer_t;

static struct {
    pthread_mutex_t mutex;
    pthread_cond_t  ready;
    int             fd;
    log_buffer_t    buffers[2];
    log_buffer_t    *front;         /* 业务线程当前追加日志的缓冲区 */
    log_buffer_t    *back;          /* 空闲，或已交给后台处理的缓冲区 */
    bool            back_ready;     /* 后台处理完成之前，业务线程不能复用 back */
    uint64_t        dropped_lines;
} g_log = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .ready = PTHREAD_COND_INITIALIZER,
    .fd = -1,
};

/* 级别独立于缓冲状态，低级别日志无需抢锁。 */
static _Atomic(edev_log_level_t) g_level = EDEV_LOG_INFO;
static const char *const level_names[] = {"DEBUG", "INFO", "WARN", "ERROR"};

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
    g_log.dropped_lines = 0;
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
    if (g_log.fd < 0) {
        pthread_mutex_unlock(&g_log.mutex);
        return;
    }

    if (len > sizeof(g_log.front->data) - g_log.front->used) {
        if (g_log.back_ready) {
            /* 后台仍占用旧缓冲，当前日志整条丢弃，已入队内容保留。 */
            ++g_log.dropped_lines;
            pthread_mutex_unlock(&g_log.mutex);
            return;
        }

        /* 只交换缓冲区指针，日志字节留在原地。 */
        log_buffer_t *available = g_log.back;
        g_log.back = g_log.front;
        g_log.front = available;
        g_log.front->used = 0;
        g_log.back_ready = true;
        pthread_cond_signal(&g_log.ready);
    }

    memcpy(g_log.front->data + g_log.front->used, record, len);
    g_log.front->used += len;
    pthread_mutex_unlock(&g_log.mutex);
}

void edev_log_shutdown(void)
{
    pthread_mutex_lock(&g_log.mutex);
    int fd = g_log.fd;
    g_log.fd = -1;
    pthread_mutex_unlock(&g_log.mutex);

    /* Day 7 的后台线程接入后，关闭前需要先刷完两块缓冲。 */
    if (fd >= 0) {
        close(fd);
    }
}
