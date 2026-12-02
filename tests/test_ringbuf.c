#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include "edev_ringbuf.h"

#define BENCH_COUNT 2000000U          /* 双线程压测总消息数：200 万条 */
#define MSG_MAGIC_KEY 0x5A5A5A5A5A5A5A5AULL

typedef struct {
    uint64_t seq;       /* 递增序号: 0, 1, 2, ... */
    uint64_t magic;     /* 校验值: seq ^ MSG_MAGIC_KEY */
} test_msg_t;           /* 每条刚好 16 字节 */

/* 循环写入直到把 len 字节全部写完（队列满时礼让 CPU） */
static void write_exact(edev_ringbuf_t *rb, const void *src, size_t len)
{
    const uint8_t *p = (const uint8_t *)src;
    size_t done = 0;

    while (done < len) {
        size_t n = edev_ringbuf_write(rb, p + done, len - done);
        if (n == 0) {
            sched_yield(); /* 队列满，让出 CPU 给消费线程取走数据 */
        } else {
            done += n;
        }
    }
}

/* 循环读取直到把 len 字节全部读完（队列空时礼让 CPU） */
static void read_exact(edev_ringbuf_t *rb, void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t done = 0;

    while (done < len) {
        size_t n = edev_ringbuf_read(rb, p + done, len - done);
        if (n == 0) {
            sched_yield(); /* 队列空，让出 CPU 给生产线程写入数据 */
        } else {
            done += n;
        }
    }
}

/* 测试 1：初始化参数合法性检查 */
static void test_init(void)
{
    edev_ringbuf_t rb;
    uint8_t mem[8];

    /* 非法参数必须被拦截 */
    assert(edev_ringbuf_init(NULL, mem, 8) == EDEV_ERR_INVAL);
    assert(edev_ringbuf_init(&rb, NULL, 8) == EDEV_ERR_INVAL);
    assert(edev_ringbuf_init(&rb, mem, 0) == EDEV_ERR_INVAL);
    assert(edev_ringbuf_init(&rb, mem, 6) == EDEV_ERR_INVAL); /* 6 不是 2 的幂次 */

    /* 正常初始化 */
    assert(edev_ringbuf_init(&rb, mem, 8) == EDEV_OK);
    assert(edev_ringbuf_readable(&rb) == 0);
    assert(edev_ringbuf_writable(&rb) == 8);
}

/* 测试 2：空队列读、写满截断、完整读出 */
static void test_empty_and_full(void)
{
    edev_ringbuf_t rb;
    uint8_t mem[8];
    char out[16] = {0};

    assert(edev_ringbuf_init(&rb, mem, 8) == EDEV_OK);

    /* 空队列读返回 0 */
    assert(edev_ringbuf_read(&rb, out, 4) == 0);

    /* 往 8 字节队列塞 10 字节，最多只能写进 8 字节 */
    assert(edev_ringbuf_write(&rb, "0123456789", 10) == 8);
    assert(edev_ringbuf_readable(&rb) == 8);
    assert(edev_ringbuf_writable(&rb) == 0);

    /* 队列已满，再写返回 0 */
    assert(edev_ringbuf_write(&rb, "X", 1) == 0);

    /* 全部读出并逐字节校验 */
    assert(edev_ringbuf_read(&rb, out, 8) == 8);
    assert(memcmp(out, "01234567", 8) == 0);
    assert(edev_ringbuf_readable(&rb) == 0);
    assert(edev_ringbuf_writable(&rb) == 8);
}

/* 测试 3：跨越数组末尾绕回开头（验证两段 memcpy） */
static void test_wrap_around(void)
{
    edev_ringbuf_t rb;
    uint8_t mem[8];
    char out[16] = {0};

    assert(edev_ringbuf_init(&rb, mem, 8) == EDEV_OK);

    /* 1. 写入 "ABCDE" (5B): head=0, tail=5 */
    assert(edev_ringbuf_write(&rb, "ABCDE", 5) == 5);

    /* 2. 读出 3B ("ABC"): head=3, tail=5，还剩 "DE" */
    assert(edev_ringbuf_read(&rb, out, 3) == 3);
    assert(memcmp(out, "ABC", 3) == 0);
    assert(edev_ringbuf_readable(&rb) == 2);
    assert(edev_ringbuf_writable(&rb) == 6);

    /* 3. 再写 "12345" (5B): 数组末尾放 "123"，绕回开头放 "45"，head=3, tail=10 */
    assert(edev_ringbuf_write(&rb, "12345", 5) == 5);
    assert(edev_ringbuf_readable(&rb) == 7);
    assert(edev_ringbuf_writable(&rb) == 1);

    /* 4. 一次读出 7B: 应完整拼出 "DE12345" */
    assert(edev_ringbuf_read(&rb, out, 7) == 7);
    assert(memcmp(out, "DE12345", 7) == 0);
    assert(edev_ringbuf_readable(&rb) == 0);
    assert(edev_ringbuf_writable(&rb) == 8);
}

/* 测试 4：清空重置 */
static void test_reset(void)
{
    edev_ringbuf_t rb;
    uint8_t mem[8];

    assert(edev_ringbuf_init(&rb, mem, 8) == EDEV_OK);
    assert(edev_ringbuf_write(&rb, "TEST", 4) == 4);
    assert(edev_ringbuf_readable(&rb) == 4);

    edev_ringbuf_reset(&rb);
    assert(edev_ringbuf_readable(&rb) == 0);
    assert(edev_ringbuf_writable(&rb) == 8);
}

/* 生产者线程：连续向环形队列写入 BENCH_COUNT 条带序号与校验值的消息 */
static void *producer_thread(void *arg)
{
    edev_ringbuf_t *rb = (edev_ringbuf_t *)arg;

    for (uint64_t i = 0; i < BENCH_COUNT; i++) {
        test_msg_t msg = {
            .seq   = i,
            .magic = i ^ MSG_MAGIC_KEY,
        };
        write_exact(rb, &msg, sizeof(msg));
    }

    return NULL;
}

/* 消费者线程：并发读取并逐条核对序号连续性与校验值，验证 0 丢包、0 错序 */
static void *consumer_thread(void *arg)
{
    edev_ringbuf_t *rb = (edev_ringbuf_t *)arg;

    for (uint64_t i = 0; i < BENCH_COUNT; i++) {
        test_msg_t msg;
        read_exact(rb, &msg, sizeof(msg));

        /* 只要出现任意 1 字节错位或乱序，这里会立刻触发断言失败 */
        assert(msg.seq == i);
        assert(msg.magic == (i ^ MSG_MAGIC_KEY));
    }

    return NULL;
}

/* 测试 5：双线程 SPSC 并发正确性验证与吞吐量压测 */
static void test_spsc_concurrent(void)
{
    /* 64KB 缓冲区放静态区，避免占用过多线程栈空间 */
    static uint8_t mem[65536];
    edev_ringbuf_t rb;
    pthread_t prod, cons;
    struct timespec t0, t1;

    assert(edev_ringbuf_init(&rb, mem, sizeof(mem)) == EDEV_OK);

    /* 使用 CLOCK_MONOTONIC 单调时钟计时，不受系统时间校时跳变影响 */
    clock_gettime(CLOCK_MONOTONIC, &t0);

    assert(pthread_create(&prod, NULL, producer_thread, &rb) == 0);
    assert(pthread_create(&cons, NULL, consumer_thread, &rb) == 0);

    pthread_join(prod, NULL);
    pthread_join(cons, NULL);

    clock_gettime(CLOCK_MONOTONIC, &t1);

    /* 验证所有数据均已消费完毕 */
    assert(edev_ringbuf_readable(&rb) == 0);

    double sec = (double)(t1.tv_sec - t0.tv_sec)
               + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    double total_mb = (double)((uint64_t)BENCH_COUNT * sizeof(test_msg_t))
                    / (1024.0 * 1024.0);

    printf("SPSC %u msgs (%.1f MB): %.3f s -> %.2f M msg/s, %.1f MB/s\n",
           BENCH_COUNT, total_mb, sec, (BENCH_COUNT / 1e6) / sec, total_mb / sec);
}

int main(void)
{
    test_init();
    test_empty_and_full();
    test_wrap_around();
    test_reset();
    test_spsc_concurrent();

    printf("test_ringbuf passed!\n");
    return 0;
}
