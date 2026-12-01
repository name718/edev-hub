#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "edev_ringbuf.h"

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

int main(void)
{
    test_init();
    test_empty_and_full();
    test_wrap_around();
    test_reset();

    printf("test_ringbuf passed!\n");
    return 0;
}
