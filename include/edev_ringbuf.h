#ifndef EDEV_RINGBUF_H
#define EDEV_RINGBUF_H

#include <stdatomic.h>
#include "edev_common.h"

/**
 * @brief SPSC（单生产者单消费者）无锁字节环形队列
 *
 * 设计要点：
 * 1. cap 必须为 2 的幂次，mask = cap - 1，通过 (idx & mask) 代替取模；
 * 2. head / tail 为单调递增无符号游标，不手动归零：
 *      - 已存数据字节数 = tail - head
 *      - 剩余可写字节数 = cap - (tail - head)
 * 3. SPSC 场景下：生产者只写 tail，消费者只写 head，无需互斥锁。
 */
typedef struct {
    uint8_t *buf;       // 外部传入的数据缓冲区指针
    uint32_t cap;       // 缓冲区总容量（必须为 2 的幂次）
    uint32_t mask;      // 位运算掩码（cap - 1）
    _Alignas(EDEV_CACHELINE_SIZE) atomic_size_t head; // 读游标（仅消费者更新）
    _Alignas(EDEV_CACHELINE_SIZE)atomic_size_t tail; // 写游标（仅生产者更新）
} edev_ringbuf_t;

/**
 * @brief 初始化环形队列
 * @param rb  环形队列结构体指针
 * @param buf 外部提供的数据缓冲区（长度至少为 cap 字节）
 * @param cap 缓冲区容量，必须为 2 的幂次
 * @return EDEV_OK 成功；EDEV_ERR_INVAL 参数为空或 cap 不是 2 的幂次
 */
int edev_ringbuf_init(edev_ringbuf_t *rb, uint8_t *buf, uint32_t cap);

/**
 * @brief 清空队列（将 head 和 tail 重置为 0）
 * @note  仅在无并发读写时调用
 */
void edev_ringbuf_reset(edev_ringbuf_t *rb);

/**
 * @brief 查询当前队列中可读的字节数
 */
size_t edev_ringbuf_readable(const edev_ringbuf_t *rb);

/**
 * @brief 查询当前队列中剩余可写的字节数
 */
size_t edev_ringbuf_writable(const edev_ringbuf_t *rb);

/**
 * @brief 向队列写入最多 len 字节数据（满时只写能放下的部分）
 * @param rb  环形队列指针
 * @param src 待写入数据首地址
 * @param len 期望写入的字节数
 * @return 实际写入的字节数（0 ~ len）
 */
size_t edev_ringbuf_write(edev_ringbuf_t *rb, const void *src, size_t len);

/**
 * @brief 从队列读取最多 len 字节数据（空或数据不足时只读已有部分）
 * @param rb  环形队列指针
 * @param dst 接收数据的缓冲区首地址
 * @param len 期望读取的字节数
 * @return 实际读取的字节数（0 ~ len）
 */
size_t edev_ringbuf_read(edev_ringbuf_t *rb, void *dst, size_t len);

#endif /* EDEV_RINGBUF_H */
