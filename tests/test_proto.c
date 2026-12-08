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

enum {
    SENSOR_FRAME_LEN = EDEV_PROTO_HDR_LEN + 2 + EDEV_PROTO_CRC_LEN,
    COALESCED_FRAME_COUNT = 100,
};

typedef struct {
    uint32_t seqs[COALESCED_FRAME_COUNT];
    size_t count;
} received_sensors_t;

/* 多种喂入方式复用同一种传感器帧，回调里同时核对字段和交付顺序。 */
static void make_sensor_stream(uint8_t *stream, size_t count)
{
    edev_frame_t frame = {.type = EDEV_MSG_SENSOR, .len = 2, .payload = {'H', 'I'}};
    for (size_t i = 0; i < count; ++i) {
        frame.seq = (uint32_t)i + 1;
        ssize_t encoded = edev_proto_encode(&frame, stream + i * SENSOR_FRAME_LEN,
                                           SENSOR_FRAME_LEN);
        assert(encoded == SENSOR_FRAME_LEN);
    }
}

static void record_sensor(const edev_frame_t *frame, void *user_data)
{
    received_sensors_t *received = user_data;
    assert(frame->version == EDEV_PROTO_VERSION);
    assert(frame->type == EDEV_MSG_SENSOR);
    assert(frame->len == 2 && frame->payload[0] == 'H' && frame->payload[1] == 'I');
    assert(received->count < EDEV_ARRAY_SIZE(received->seqs));
    received->seqs[received->count++] = frame->seq;
}

static void assert_clean_stream(const edev_parser_t *parser, const received_sensors_t *received,
                                size_t expected_count)
{
    assert(received->count == expected_count);
    for (size_t i = 0; i < expected_count; ++i) {
        assert(received->seqs[i] == i + 1);
    }
    assert(parser->ok_frames == expected_count);
    assert(parser->crc_errors == 0 && parser->sync_drops == 0);
    assert(parser->pos == 0 && parser->expected == 0);
}

/* 半包：每次只喂 1 字节，必须等到 CRC 的最后一个字节才交付。 */
static void test_parser_byte_by_byte(void)
{
    enum { FRAME_COUNT = 20 };
    uint8_t stream[FRAME_COUNT * SENSOR_FRAME_LEN];
    make_sensor_stream(stream, FRAME_COUNT);

    edev_parser_t parser;
    edev_parser_init(&parser);
    received_sensors_t received = {0};
    for (size_t i = 0; i < sizeof(stream); ++i) {
        edev_parser_feed(&parser, stream + i, 1, record_sensor, &received);
        assert(received.count == (i + 1) / SENSOR_FRAME_LEN);
    }
    assert_clean_stream(&parser, &received, FRAME_COUNT);
}

/* 粘包：一次喂入 100 帧，回调应逐帧按顺序执行。 */
static void test_parser_coalesced(void)
{
    uint8_t stream[COALESCED_FRAME_COUNT * SENSOR_FRAME_LEN];
    make_sensor_stream(stream, COALESCED_FRAME_COUNT);

    edev_parser_t parser;
    edev_parser_init(&parser);
    received_sensors_t received = {0};
    edev_parser_feed(&parser, stream, sizeof(stream), record_sensor, &received);
    assert_clean_stream(&parser, &received, COALESCED_FRAME_COUNT);
}

/* 固定种子生成 1 至 37 字节的切片，每次运行都能复现相同的接收边界。 */
static void test_parser_random_chunks(void)
{
    uint8_t stream[COALESCED_FRAME_COUNT * SENSOR_FRAME_LEN];
    make_sensor_stream(stream, COALESCED_FRAME_COUNT);

    edev_parser_t parser;
    edev_parser_init(&parser);
    received_sensors_t received = {0};
    uint32_t seed = 42;
    for (size_t pos = 0; pos < sizeof(stream);) {
        seed = seed * 1664525U + 1013904223U;
        size_t len = (seed % 37U) + 1U;
        if (len > sizeof(stream) - pos) {
            len = sizeof(stream) - pos;
        }
        edev_parser_feed(&parser, stream + pos, len, record_sensor, &received);
        pos += len;
    }
    assert_clean_stream(&parser, &received, COALESCED_FRAME_COUNT);
}

/* 第一个 ED 是噪声，第二个 ED 是真帧头。帧间再插入一个伪帧头。 */
static void test_parser_resync_noise(void)
{
    uint8_t frames[2 * SENSOR_FRAME_LEN];
    make_sensor_stream(frames, 2);
    const uint8_t noise[] = {0x00, EDEV_PROTO_MAGIC0, EDEV_PROTO_MAGIC0, EDEV_PROTO_MAGIC1};
    uint8_t stream[1 + sizeof(frames) + sizeof(noise)];
    stream[0] = EDEV_PROTO_MAGIC0;
    memcpy(stream + 1, frames, SENSOR_FRAME_LEN);
    memcpy(stream + 1 + SENSOR_FRAME_LEN, noise, sizeof(noise));
    memcpy(stream + 1 + SENSOR_FRAME_LEN + sizeof(noise), frames + SENSOR_FRAME_LEN,
           SENSOR_FRAME_LEN);

    edev_parser_t parser;
    edev_parser_init(&parser);
    received_sensors_t received = {0};
    edev_parser_feed(&parser, stream, 2, record_sensor, &received);
    assert(parser.pos == 1 && parser.sync_drops == 1);
    edev_parser_feed(&parser, stream + 2, sizeof(stream) - 2, record_sensor, &received);
    assert(received.count == 2 && received.seqs[0] == 1 && received.seqs[1] == 2);
    assert(parser.ok_frames == 2 && parser.crc_errors == 0);
    assert(parser.sync_drops == 1 + sizeof(noise));
}

/* 版本不支持或长度超限时，收满帧头就能丢弃候选帧。 */
static void test_parser_invalid_headers(void)
{
    uint8_t valid[SENSOR_FRAME_LEN];
    make_sensor_stream(valid, 1);
    uint8_t bad_headers[2 * EDEV_PROTO_HDR_LEN];
    memcpy(bad_headers, valid, EDEV_PROTO_HDR_LEN);
    memcpy(bad_headers + EDEV_PROTO_HDR_LEN, valid, EDEV_PROTO_HDR_LEN);
    bad_headers[2] = EDEV_PROTO_VERSION + 1;
    bad_headers[EDEV_PROTO_HDR_LEN + 8] = 0x10;
    bad_headers[EDEV_PROTO_HDR_LEN + 9] = 0x01; /* 大端 4097，超过 4096 字节上限 */

    edev_parser_t parser;
    edev_parser_init(&parser);
    received_sensors_t received = {0};
    edev_parser_feed(&parser, bad_headers, sizeof(bad_headers), record_sensor, &received);
    assert(received.count == 0 && parser.ok_frames == 0 && parser.crc_errors == 0);
    assert(parser.pos == 0 && parser.expected == 0);
    assert(parser.sync_drops == sizeof(bad_headers));
    edev_parser_feed(&parser, valid, sizeof(valid), record_sensor, &received);
    assert(received.count == 1 && received.seqs[0] == 1 && parser.ok_frames == 1);
}

/* 翻转第三帧载荷的 1 bit，第四帧仍应交付。 */
static void test_parser_crc_error(void)
{
    uint8_t stream[4 * SENSOR_FRAME_LEN];
    make_sensor_stream(stream, 4);
    stream[2 * SENSOR_FRAME_LEN + EDEV_PROTO_HDR_LEN] ^= 1U;

    edev_parser_t parser;
    edev_parser_init(&parser);
    received_sensors_t received = {0};
    edev_parser_feed(&parser, stream, sizeof(stream), record_sensor, &received);
    assert(received.count == 3);
    assert(received.seqs[0] == 1 && received.seqs[1] == 2 && received.seqs[2] == 4);
    assert(parser.ok_frames == 3 && parser.crc_errors == 1);
    assert(parser.sync_drops == SENSOR_FRAME_LEN);
}

/* 第一帧少一个载荷字节，校验时会多读第二帧的 ED，重同步必须把它保留下来。 */
static void test_parser_missing_byte(void)
{
    uint8_t stream[2 * SENSOR_FRAME_LEN];
    make_sensor_stream(stream, 2);
    memmove(stream + EDEV_PROTO_HDR_LEN, stream + EDEV_PROTO_HDR_LEN + 1,
            sizeof(stream) - EDEV_PROTO_HDR_LEN - 1);

    edev_parser_t parser;
    edev_parser_init(&parser);
    received_sensors_t received = {0};
    edev_parser_feed(&parser, stream, SENSOR_FRAME_LEN, record_sensor, &received);
    assert(received.count == 0 && parser.crc_errors == 1);
    assert(parser.pos == 1 && parser.buf[0] == EDEV_PROTO_MAGIC0);
    edev_parser_feed(&parser, stream + SENSOR_FRAME_LEN, SENSOR_FRAME_LEN - 1,
                     record_sensor, &received);
    assert(received.count == 1 && received.seqs[0] == 2);
    assert(parser.ok_frames == 1 && parser.crc_errors == 1);
    assert(parser.sync_drops == SENSOR_FRAME_LEN - 1);
}

typedef struct {
    const edev_frame_t *expected;
    size_t count;
} payload_limits_t;

static void check_payload_limits(const edev_frame_t *frame, void *user_data)
{
    payload_limits_t *result = user_data;
    assert(result->count < 2);
    const edev_frame_t *expected = &result->expected[result->count++];
    assert(frame->version == expected->version && frame->type == expected->type);
    assert(frame->seq == expected->seq && frame->len == expected->len);
    assert(memcmp(frame->payload, expected->payload, frame->len) == 0);
}

/* 最大载荷内含 ED 01，紧接空载荷帧。单次输入比一个解析缓冲区还长。 */
static void test_parser_payload_limits(void)
{
    const edev_frame_t frames[] = {
        {.version = EDEV_PROTO_VERSION, .type = EDEV_MSG_SENSOR, .seq = 0x12345678U,
         .len = EDEV_PROTO_MAX_PAYLOAD, .payload = {EDEV_PROTO_MAGIC0, EDEV_PROTO_MAGIC1}},
        {.version = EDEV_PROTO_VERSION, .type = EDEV_MSG_HEARTBEAT, .seq = 0x89ABCDEFU},
    };
    enum { EMPTY_FRAME_LEN = EDEV_PROTO_HDR_LEN + EDEV_PROTO_CRC_LEN };
    uint8_t stream[EDEV_PROTO_MAX_FRAME + EMPTY_FRAME_LEN];
    ssize_t encoded = edev_proto_encode(&frames[0], stream, EDEV_PROTO_MAX_FRAME);
    assert(encoded == EDEV_PROTO_MAX_FRAME);
    encoded = edev_proto_encode(&frames[1], stream + EDEV_PROTO_MAX_FRAME, EMPTY_FRAME_LEN);
    assert(encoded == EMPTY_FRAME_LEN);

    edev_parser_t parser;
    edev_parser_init(&parser);
    payload_limits_t result = {.expected = frames};
    edev_parser_feed(&parser, stream, sizeof(stream), check_payload_limits, &result);
    assert(result.count == 2 && parser.ok_frames == 2);
    assert(parser.crc_errors == 0 && parser.sync_drops == 0 && parser.pos == 0);
}

int main(void)
{
    test_crc16();
    test_encode_normal();
    test_encode_empty_payload();
    test_encode_invalid();
    test_parser_byte_by_byte();
    test_parser_coalesced();
    test_parser_random_chunks();
    test_parser_resync_noise();
    test_parser_invalid_headers();
    test_parser_crc_error();
    test_parser_missing_byte();
    test_parser_payload_limits();

    printf("test_proto passed!\n");
    return 0;
}
