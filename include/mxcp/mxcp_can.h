/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_can.h
 *
 * XCP on CAN / CAN FD 传输层。
 *
 * 命令帧从 master_id 收，回复、事件、服务请求从 slave_id 发。测量帧默认也从 slave_id 发，
 * 上位机可以用传输层命令 SET_DAQ_ID 给单个测量列表换发送 ID。
 * 激励数据和命令用同一个 ID，本层收到后先交给协议栈匹配激励 ODT，匹配不上再当命令处理。
 */
#ifndef MXCP_CAN_H
#define MXCP_CAN_H

#include "mxcp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 要发送的一帧 CAN 报文 */
typedef struct {
    uint32_t id;            /* CAN ID，不带扩展帧标志位 */
    const uint8_t *data;    /* 数据，函数返回后不再有效 */
    uint8_t len;            /* 数据长度 */
    uint8_t is_fd;          /* 1 = CAN FD 帧 */
    uint8_t is_extended;    /* 1 = 扩展帧 */
} mxcp_can_frame_t;

typedef struct {
    /* 协议层配置。transport 这个成员由本层填写，应用填的其他成员原样交给协议层 */
    mxcp_cfg_t xcp;
    uint32_t master_id;   /* 上位机命令帧的 CAN ID */
    uint32_t slave_id;    /* 回复、事件和测量帧默认用的 CAN ID */
    uint8_t is_fd;        /* 1 = CAN FD（最大 64 字节），0 = 经典 CAN（最大 8 字节） */
    uint8_t is_extended;  /* 1 = 扩展帧 ID，0 = 标准帧 ID */
    uint8_t pad_to_8;     /* 1 = 发送时不足 8 字节的帧补到 8 字节，CAN FD 补到下一个合法长度 */
    uint8_t pad_byte;     /* 补齐用的字节 */
    uint8_t daq_id_fixed; /* 1 = 测量帧固定用 slave_id，SET_DAQ_ID 回 ERR_WRITE_PROTECTED */
    /*
     * 发送一帧。回复和事件帧不检查返回值，驱动要保证它们能发出去。
     * 返回 0 表示已发出，1 表示发送忙。测量帧忙时协议栈会先进队列。
     */
    uint8_t (*can_send)(const mxcp_can_frame_t *frame);
} mxcp_can_cfg_t;

/* 初始化传输层和协议层。cfg 要一直有效 */
void mxcp_can_init(const mxcp_can_cfg_t *cfg);

/* 收到一帧 CAN 报文时调用。ID 不是 master_id 的帧被忽略 */
void mxcp_can_rx(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd);

#ifdef __cplusplus
}
#endif

#endif /* MXCP_CAN_H */
