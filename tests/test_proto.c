#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "edev_proto.h"

/* 测试 1：CRC16-CCITT 标准测试向量与 1-bit 翻转敏感度 */
static void test_crc16(void)
{
    /* 国际标准测试向量：ASCII "123456789" 的 CRC16-CCITT (初值 0xFFFF) 必须为 0x29B1 */
    const uint8_t vec[] = "123456789";
    uint16_t crc = edev_crc16_ccitt(vec, 9);
    assert(crc == 0x29B1);

    /* 空输入返回初值 0xFFFF */
    assert(edev_crc16_ccitt(NULL, 0) == 0xFFFF);
    assert(edev_crc16_ccitt(vec, 0) == 0xFFFF);

    /* 验证雪崩效应：翻转任意 1 bit，CRC 必须变化 */
    uint8_t corrupted[9];
    memcpy(corrupted, vec, 9);
    corrupted[4] ^= 0x01;
    assert(edev_crc16_ccitt(corrupted, 9) != crc);
}

/* 测试 2：正常封包并逐字节核对大端字节序与 CRC16 */
static void test_encode_normal(void)
{
    edev_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.version    = 0; /* 填 0 测试自动补默认版本 EDEV_PROTO_VERSION */
    frame.type       = EDEV_MSG_SENSOR;
    frame.seq        = 0x12345678U;
    frame.len        = 2;
    frame.payload[0] = 'H';
    frame.payload[1] = 'I';

    uint8_t out[64];
    ssize_t n = edev_proto_encode(&frame, out, sizeof(out));

    /* 总长度应为：10(头) + 2(载荷) + 2(CRC) = 14 字节 */
    assert(n == 14);

    /* 逐字节核对帧头（大端字节序） */
    assert(out[0] == EDEV_PROTO_MAGIC0);   /* 0xED */
    assert(out[1] == EDEV_PROTO_MAGIC1);   /* 0x01 */
    assert(out[2] == EDEV_PROTO_VERSION);  /* 0x01 */
    assert(out[3] == EDEV_MSG_SENSOR);     /* 0x02 */
    assert(out[4] == 0x12);                /* Seq 高字节在前 */
    assert(out[5] == 0x34);
    assert(out[6] == 0x56);
    assert(out[7] == 0x78);                /* Seq 低字节在后 */
    assert(out[8] == 0x00);                /* Len = 2 大端 */
    assert(out[9] == 0x02);

    /* 核对载荷 */
    assert(out[10] == 'H');
    assert(out[11] == 'I');

    /* 核对帧尾 2 字节大端 CRC16 */
    uint16_t expected_crc = edev_crc16_ccitt(out, 12);
    uint16_t actual_crc   = (uint16_t)(((uint16_t)out[12] << 8) | out[13]);
    assert(actual_crc == expected_crc);
}

/* 测试 3：空载荷帧（如心跳帧） */
static void test_encode_empty_payload(void)
{
    edev_frame_t hb;
    memset(&hb, 0, sizeof(hb));
    hb.version = EDEV_PROTO_VERSION;
    hb.type    = EDEV_MSG_HEARTBEAT;
    hb.seq     = 1;
    hb.len     = 0;

    uint8_t out[32];
    ssize_t n = edev_proto_encode(&hb, out, sizeof(out));
    assert(n == (ssize_t)(EDEV_PROTO_HDR_LEN + EDEV_PROTO_CRC_LEN)); /* 12 字节 */
    assert(out[8] == 0x00 && out[9] == 0x00);
}

/* 测试 4：非法入参与输出缓冲区不足拦截 */
static void test_encode_invalid(void)
{
    edev_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    uint8_t out[32];

    /* 空指针 */
    assert(edev_proto_encode(NULL, out, sizeof(out)) == EDEV_ERR_INVAL);
    assert(edev_proto_encode(&frame, NULL, sizeof(out)) == EDEV_ERR_INVAL);

    /* 载荷长度超出单帧上限 */
    frame.len = EDEV_PROTO_MAX_PAYLOAD + 1;
    assert(edev_proto_encode(&frame, out, sizeof(out)) == EDEV_ERR_INVAL);

    /* 输出缓冲区放不下整帧（10 + 4 + 2 = 16B，只给 15B） */
    frame.len = 4;
    assert(edev_proto_encode(&frame, out, 15) == EDEV_ERR_NOMEM);
}

int main(void)
{
    test_crc16();
    test_encode_normal();
    test_encode_empty_payload();
    test_encode_invalid();

    printf("test_proto passed!\n");
    return 0;
}
