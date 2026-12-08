#include "edev_proto.h"
#include <string.h>

/**
 * @brief 按大端（网络字节序）写入 16 位无符号整数
 *        例如 0x1234 -> dst[0]=0x12（高字节在前）, dst[1]=0x34（低字节在后）
 */
static inline void put_be16(uint8_t *dst, uint16_t val)
{
    dst[0] = (uint8_t)((val >> 8) & 0xFFU);
    dst[1] = (uint8_t)(val & 0xFFU);
}

/**
 * @brief 按大端（网络字节序）写入 32 位无符号整数
 *        例如 0x12345678 -> dst[0]=0x12, dst[1]=0x34, dst[2]=0x56, dst[3]=0x78
 */
static inline void put_be32(uint8_t *dst, uint32_t val)
{
    dst[0] = (uint8_t)((val >> 24) & 0xFFU);
    dst[1] = (uint8_t)((val >> 16) & 0xFFU);
    dst[2] = (uint8_t)((val >> 8)  & 0xFFU);
    dst[3] = (uint8_t)(val & 0xFFU);
}

/**
 * @brief 计算 CRC16-CCITT 校验值（多项式 0x1021，初值 0xFFFF，无反转）
 *
 * 原理简述：逐字节、逐 bit 做模 2 除法（异或），任何 1 bit 翻转都会让最终
 * 的 16 位校验码发生雪崩变化，用于检测串口/网络传输中的噪声错码。
 */
uint16_t edev_crc16_ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    if (data == NULL || len == 0) {
        return crc;
    }

    for (size_t i = 0; i < len; i++) {
        /* 将当前字节异或到 crc 的高 8 位 */
        crc ^= (uint16_t)((uint16_t)data[i] << 8);

        /* 逐 bit 左移，若移出的最高位为 1 则与生成多项式 0x1021 异或 */
        for (int b = 0; b < 8; b++) {
            if (crc & 0x8000) {
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }

    return crc;
}

/**
 * @brief 将 edev_frame_t 序列化为紧凑的二进制协议字节流
 *
 * 布局回顾：
 *   out[0..1]                : Magic (0xED, 0x01)
 *   out[2]                   : Version
 *   out[3]                   : Type
 *   out[4..7]                : Seq (大端 4B)
 *   out[8..9]                : Len (大端 2B)
 *   out[10 .. 10+len-1]      : Payload (len 字节)
 *   out[10+len .. 11+len]    : CRC16 (大端 2B，覆盖 out[0 .. 10+len-1])
 */
ssize_t edev_proto_encode(const edev_frame_t *frame, uint8_t *out, size_t out_cap)
{
    /* 1. 入参合法性校验 */
    if (frame == NULL || out == NULL || frame->len > EDEV_PROTO_MAX_PAYLOAD) {
        return EDEV_ERR_INVAL;
    }

    /* 2. 计算整帧总长度，检查输出缓冲区是否装得下 */
    size_t body_end  = EDEV_PROTO_HDR_LEN + (size_t)frame->len; /* 帧头 + 载荷长度 */
    size_t total_len = body_end + EDEV_PROTO_CRC_LEN;           /* 再加上 2 字节 CRC */
    if (out_cap < total_len) {
        return EDEV_ERR_NOMEM;
    }

    /* 3. 依次填入 10 字节固定帧头 */
    out[0] = EDEV_PROTO_MAGIC0;
    out[1] = EDEV_PROTO_MAGIC1;
    /* 如果调用者没手动设置 version（为 0），默认填协议当前版本 0x01 */
    out[2] = (frame->version == 0) ? EDEV_PROTO_VERSION : frame->version;
    out[3] = frame->type;
    put_be32(out + 4, frame->seq);
    put_be16(out + 8, frame->len);

    /* 4. 拷贝业务载荷 Payload（长度为 0 的心跳帧直接跳过 memcpy） */
    if (frame->len > 0) {
        memcpy(out + EDEV_PROTO_HDR_LEN, frame->payload, frame->len);
    }

    /* 5. 对“帧头 + 载荷”整体计算 CRC16，并按大端写入帧尾 2 字节 */
    uint16_t crc = edev_crc16_ccitt(out, body_end);
    put_be16(out + body_end, crc);

    return (ssize_t)total_len;
}
