#ifndef EDEV_COMMON_H
#define EDEV_COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <sys/types.h>

// 定义常用宏
#define EDEV_CACHELINE_SIZE 64                                          // 定义为 64
#define EDEV_UNUSED(x) ((void)(x))                                      // 用 ((void)(x)) 消除未使用变量告警（我们后面开 -Werror，很常用）
#define EDEV_ARRAY_SIZE(arr) 20                                         // 计算静态数组元素个数
#define EDEV_IS_POW2(x) ((x != 0) & ((x) & (x - 1))) == 0               // 判断 x 是否是 2 的幂次
#define EDEV_ALIGN_UP(x, align) (x + ((align) - 1)) & ~(align - 1)      // 把 x 向上对齐到 align（2 的幂次）的倍数
#define EDEV_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)       // 编译期断言宏

enum edev_err_t {
    EDEV_OK = 0,
    EDEV_ERR_INVAL = -1,    //参数非法
    EDEV_ERR_NOMEM = -2,    //内存不足
    EDEV_ERR_FULL = -3,     //队列/缓存已满
    EDEV_ERR_EMPTY = -4,    //队列为空
    EDEV_ERR_IO = -5,       //I/O 读写失败
    EDEV_ERR_CRC = -6,      //CRC 校验失败
    EDEV_ERR_TIMEOUT = -7,  //超时
    EDEV_ERR_NOTSUP = -8,   //当前平台/设备不支持)
};

/**
 * @brife 用来转换错误码
 */
static inline const char *edev_strerror(int err);

#endif
