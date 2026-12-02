#ifndef EDEV_COMMON_H
#define EDEV_COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <sys/types.h>

// 定义常用宏
#if defined(__APPLE__) && defined(__aarch64__)
#define EDEV_CACHELINE_SIZE 128
#else
#define EDEV_CACHELINE_SIZE 64
#endif

#define EDEV_UNUSED(x) ((void)(x))
#define EDEV_ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#define EDEV_IS_POW2(x) (((x) != 0) && (((x) & ((x) - 1)) == 0))
#define EDEV_ALIGN_UP(x, align) (((size_t)(x) + ((size_t)(align) - 1)) & ~((size_t)(align) - 1))
#define EDEV_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)

typedef enum {
    EDEV_OK          = 0,
    EDEV_ERR_INVAL   = -1,  // 参数非法
    EDEV_ERR_NOMEM   = -2,  // 内存不足
    EDEV_ERR_FULL    = -3,  // 队列/缓存已满
    EDEV_ERR_EMPTY   = -4,  // 队列为空
    EDEV_ERR_IO      = -5,  // I/O 读写失败
    EDEV_ERR_CRC     = -6,  // CRC 校验失败
    EDEV_ERR_TIMEOUT = -7,  // 超时
    EDEV_ERR_NOTSUP  = -8,  // 当前平台/设备不支持
} edev_err_t;

/**
 * @brief 将内部错误码转换为可读字符串
 */
static inline const char *edev_strerror(int err)
{
    switch (err) {
    case EDEV_OK:          return "OK";
    case EDEV_ERR_INVAL:   return "INVALID_ARG";
    case EDEV_ERR_NOMEM:   return "NO_MEMORY";
    case EDEV_ERR_FULL:    return "BUFFER_FULL";
    case EDEV_ERR_EMPTY:   return "BUFFER_EMPTY";
    case EDEV_ERR_IO:      return "IO_ERROR";
    case EDEV_ERR_CRC:     return "CRC_ERROR";
    case EDEV_ERR_TIMEOUT: return "TIMEOUT";
    case EDEV_ERR_NOTSUP:  return "NOT_SUPPORTED";
    default:               return "UNKNOWN";
    }
}

#endif /* EDEV_COMMON_H */
