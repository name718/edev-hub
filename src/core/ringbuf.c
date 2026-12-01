#include "edev_ringbuf.h"
#include <string.h>

/*
 * 内部辅助函数：求两个 size_t 的较小值
 * （用 static inline 替代宏，避免宏参数被多次求值的副作用）
 */
static inline size_t min_size(size_t a, size_t b)
{
    return (a < b) ? a : b;
}

int edev_ringbuf_init(edev_ringbuf_t *rb, uint8_t *buf, uint32_t cap)
{
    /* 1. 合法性检查：指针不能为空，且容量必须是 2 的幂次（如 8/64/1024） */
    if (rb == NULL || buf == NULL || !EDEV_IS_POW2(cap)) {
        return EDEV_ERR_INVAL;
    }

    /* 2. 保存缓冲区指针、容量和位运算掩码
     *    注意这里是指针赋值 rb->buf = buf，千万不能写成 *rb->buf = *buf！ */
    rb->buf  = buf;
    rb->cap  = cap;
    rb->mask = cap - 1;

    /* 3. 初始化原子游标为 0 */
    atomic_init(&rb->head, 0);
    atomic_init(&rb->tail, 0);

    return EDEV_OK;
}

void edev_ringbuf_reset(edev_ringbuf_t *rb)
{
    if (rb == NULL) {
        return;
    }

    atomic_store_explicit(&rb->head, 0, memory_order_relaxed);
    atomic_store_explicit(&rb->tail, 0, memory_order_relaxed);
}

size_t edev_ringbuf_readable(const edev_ringbuf_t *rb)
{
    if (rb == NULL) {
        return 0;
    }

    /* 读取读写游标：使用无符号减法 tail - head，即使未来游标自然溢出回绕依然正确 */
    size_t tail = atomic_load_explicit(&rb->tail, memory_order_acquire);
    size_t head = atomic_load_explicit(&rb->head, memory_order_acquire);
    return tail - head;
}

size_t edev_ringbuf_writable(const edev_ringbuf_t *rb)
{
    if (rb == NULL) {
        return 0;
    }

    return (size_t)rb->cap - edev_ringbuf_readable(rb);
}

size_t edev_ringbuf_write(edev_ringbuf_t *rb, const void *src, size_t len)
{
    if (rb == NULL || src == NULL || len == 0) {
        return 0;
    }

    /* 1. 读取游标：
     *    - tail 只有生产者自己修改，用 relaxed 即可；
     *    - head 由消费者修改，用 acquire 确保拿到对方最新释放的空间。 */
    size_t tail = atomic_load_explicit(&rb->tail, memory_order_relaxed);
    size_t head = atomic_load_explicit(&rb->head, memory_order_acquire);

    /* 2. 计算实际能写入的字节数 n = min(期望写入长度, 剩余空闲空间) */
    size_t free_space = (size_t)rb->cap - (tail - head);
    size_t n = min_size(len, free_space);
    if (n == 0) {
        return 0;
    }

    /* 3. 计算本次写入的起始数组下标：tail & mask 等价于 tail % cap */
    size_t pos = tail & rb->mask;

    /* 4. 分两段拷贝处理“跨越数组末尾绕回开头”的情况：
     *    - 第一段 first：从 pos 一直写到数组末尾（最多能写 cap - pos 字节）
     *    - 第二段 second：如果还有剩余，绕回到 buf[0] 继续写 */
    const uint8_t *src_bytes = (const uint8_t *)src;
    size_t first  = min_size(n, (size_t)rb->cap - pos);
    size_t second = n - first;

    memcpy(rb->buf + pos, src_bytes, first);
    if (second > 0) {
        memcpy(rb->buf, src_bytes + first, second);
    }

    /* 5. 更新写游标 tail：
     *    用 release 内存序做栅栏，保证上面的 memcpy 数据全部落到内存后，
     *    消费者才能看到新的 tail，防止弱内存序 CPU（如 ARM64）乱序读到脏数据。 */
    atomic_store_explicit(&rb->tail, tail + n, memory_order_release);

    return n;
}

size_t edev_ringbuf_read(edev_ringbuf_t *rb, void *dst, size_t len)
{
    if (rb == NULL || dst == NULL || len == 0) {
        return 0;
    }

    /* 1. 读取游标：
     *    - head 只有消费者自己修改，用 relaxed；
     *    - tail 由生产者修改，用 acquire 与 write() 里的 release 配对，
     *      确保读到的数据一定是生产者已经 memcpy 完成的最新数据。 */
    size_t head = atomic_load_explicit(&rb->head, memory_order_relaxed);
    size_t tail = atomic_load_explicit(&rb->tail, memory_order_acquire);

    /* 2. 计算实际能读取的字节数 n = min(期望读取长度, 当前已存数据量) */
    size_t avail = tail - head;
    size_t n = min_size(len, avail);
    if (n == 0) {
        return 0;
    }

    /* 3. 计算本次读取的起始数组下标：head & mask 等价于 head % cap */
    size_t pos = head & rb->mask;

    /* 4. 对称的两段拷贝：先从 pos 读到数组末尾，剩余部分绕回 buf[0] 读取 */
    uint8_t *dst_bytes = (uint8_t *)dst;
    size_t first  = min_size(n, (size_t)rb->cap - pos);
    size_t second = n - first;

    memcpy(dst_bytes, rb->buf + pos, first);
    if (second > 0) {
        memcpy(dst_bytes + first, rb->buf, second);
    }

    /* 5. 更新读游标 head：
     *    用 release 保证上面的 memcpy 已经把数据读走，
     *    生产者看到新的 head 后才能安全覆盖这段旧空间。 */
    atomic_store_explicit(&rb->head, head + n, memory_order_release);

    return n;
}
