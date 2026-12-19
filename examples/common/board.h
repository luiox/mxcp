/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * board.h
 *
 * 应用这一侧要实现的硬件接口。协议栈不直接碰硬件，CAN 发送、Flash 操作、保存标定数据
 * 都由这里交给工程自己的驱动。函数返回 0 表示成功，其他值是 MXCP_ERR_xxx 错误码，协议栈会回给上位机。
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>

/*
 * 发一帧 CAN。返回 0 表示已发出，1 表示发送忙。
 * 返回忙表示未接收，可重试。返回成功前必须发送或复制整帧。
 */
uint8_t board_can_send(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd, uint8_t is_extended);

/* 刷写：从 addr 开始擦 len 字节 */
uint8_t board_flash_erase(uint32_t addr, uint32_t len);
/* 刷写：把 data 的 len 字节写到 addr，addr 是这一批数据自己的地址 */
uint8_t board_flash_write(uint32_t addr, const uint8_t *data, uint32_t len);
/* 刷写：把驱动里缓冲的数据真正写进 Flash，上位机发 PROGRAM_PREPARE 时调用 */
uint8_t board_flash_prepare(void);
/* 刷写结束，只安排复位，等最后的 CAN 帧发送确认后再实际复位 */
void board_flash_done(void);

/* 上位机请求保存标定数据（SET_REQUEST） */
uint8_t board_cal_store(void);

#endif /* BOARD_H */
