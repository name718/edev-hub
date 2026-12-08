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

/**
 * @brief 收到一帧通过 CRC 校验的数据时调用
 * @note frame 仅在回调期间有效。需要在回调结束后使用时，请复制所需字段和载荷。
 */
typedef void (*edev_frame_cb_t)(const edev_frame_t *frame, void *user_data);

/** @brief 字节流解析状态。每条独立字节流使用一个实例。 */
typedef struct {
    int      state;                       /* 当前阶段：找帧头、读帧头或读帧体 */
    uint8_t  buf[EDEV_PROTO_MAX_FRAME];    /* 本次尚未处理完的字节 */
    size_t   pos;                         /* 缓冲区已存的字节数 */
    size_t   expected;                    /* 帧头检查通过后的整帧长度，未知时为 0 */
    uint64_t ok_frames;                   /* 通过 CRC 校验的帧数 */
    uint64_t crc_errors;                  /* 完整候选帧的 CRC 校验失败次数 */
    uint64_t sync_drops;                  /* 寻找有效帧时实际跳过的字节数 */
} edev_parser_t;

/** @brief 初始化解析器并清零统计，开始处理一条新字节流。 */
void edev_parser_init(edev_parser_t *p);

/**
 * @brief 按接收顺序喂入字节，保留半包并对每个有效帧同步调用回调
 * @param p 已初始化的解析器
 * @param data 本次收到的字节
 * @param len 本次收到的字节数，传入 0 时不改变解析状态
 * @param cb 收帧回调，传入 NULL 时仍解析和统计
 * @param user_data 回调收到的自定义上下文
 * @note 回调中请勿重新调用同一个解析器的 init 或 feed。
 */
void edev_parser_feed(edev_parser_t *p, const uint8_t *data, size_t len,
                      edev_frame_cb_t cb, void *user_data);

#endif /* EDEV_PROTO_H */
