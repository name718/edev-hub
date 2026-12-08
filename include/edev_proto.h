#ifndef EDEV_PROTO_H
#define EDEV_PROTO_H

#include "edev_common.h"

/**
 * @brief edev-hub 自定义二进制通信协议帧格式（大端 / 网络字节序）
 *
 * 偏移:   0     1    2     3     4..7    8..9      10..(10+N-1)   (10+N)..(11+N)
 *       +-----+----+-----+-----+-------+---------+--------------+--------------+
 * 字段: |0xED |0x01| Ver |Type | Seq   |  Len    |  Payload     |   CRC16      |
 * 大小: | Magic(2B)| 1B  | 1B  | 4B BE |  2B BE  |  0..4096 B   |   2B BE      |
 *       +-----+----+-----+-----+-------+---------+--------------+--------------+
 *       |<--------- 固定帧头 10 字节 ----------->|              |<- 帧尾 2B ->|
 *       |<------------------- CRC16 计算覆盖范围 ---------------->|
 */

#define EDEV_PROTO_MAGIC0      0xED
#define EDEV_PROTO_MAGIC1      0x01
#define EDEV_PROTO_VERSION     0x01
#define EDEV_PROTO_HDR_LEN     10U   /* 2(Magic) + 1(Ver) + 1(Type) + 4(Seq) + 2(Len) */
#define EDEV_PROTO_CRC_LEN     2U    /* 帧尾 CRC16-CCITT 占 2 字节 */
#define EDEV_PROTO_MAX_PAYLOAD 4096U /* 单帧最大载荷上限，防恶意超长包撑爆内存 */
#define EDEV_PROTO_MAX_FRAME   (EDEV_PROTO_HDR_LEN + EDEV_PROTO_MAX_PAYLOAD + EDEV_PROTO_CRC_LEN)

/**
 * @brief 协议消息类型
 */
typedef enum {
    EDEV_MSG_HEARTBEAT = 0x01,  /* 心跳保活 */
    EDEV_MSG_SENSOR    = 0x02,  /* 传感器采样上报 */
    EDEV_MSG_CMD_REQ   = 0x03,  /* 远程控制指令（如调背光、改采样率） */
    EDEV_MSG_CMD_RESP  = 0x04,  /* 控制指令应答 */
    EDEV_MSG_ALERT     = 0x05,  /* 异常/设备热插拔告警 */
} edev_msg_type_t;

/**
 * @brief 应用层帧结构体（内存中的解析结果 / 待封包输入）
 */
typedef struct {
    uint8_t  version;                         /* 协议版本号（默认 EDEV_PROTO_VERSION） */
    uint8_t  type;                            /* 消息类型（见 edev_msg_type_t） */
    uint32_t seq;                             /* 帧序号 */
    uint16_t len;                             /* payload 有效字节数（0 ~ EDEV_PROTO_MAX_PAYLOAD） */
    uint8_t  payload[EDEV_PROTO_MAX_PAYLOAD]; /* 业务载荷数据 */
} edev_frame_t;

/**
 * @brief 计算 CRC16-CCITT 校验值（多项式 0x1021，初值 0xFFFF，无反转）
 * @param data 输入字节数组首地址
 * @param len  输入字节数
 * @return 16 位 CRC 校验值（标准测试向量 "123456789" -> 0x29B1）
 */
uint16_t edev_crc16_ccitt(const uint8_t *data, size_t len);

/**
 * @brief 将 edev_frame_t 序列化为二进制协议字节流
 * @param frame   待封包的帧结构
 * @param out     输出字节缓冲区
 * @param out_cap 输出缓冲区容量（至少为 EDEV_PROTO_HDR_LEN + frame->len + EDEV_PROTO_CRC_LEN）
 * @return >0 成功，返回封包后的总字节数；
 *         EDEV_ERR_INVAL 参数为空或 frame->len 超限；
 *         EDEV_ERR_NOMEM 输出缓冲区 out_cap 不足
 */
ssize_t edev_proto_encode(const edev_frame_t *frame, uint8_t *out, size_t out_cap);

#endif /* EDEV_PROTO_H */
