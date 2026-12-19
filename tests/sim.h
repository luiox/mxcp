/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 测试用的模拟环境：一块模拟存储器、应用的各个回调、一条记录发送帧的模拟 CAN 总线。
 *
 * 组命令：CMD_xxx 把字段依次装进命令缓冲区，然后 sim_send() 发出去。
 * 写期望回复：EXP_xxx 把字段装进期望缓冲区，sim_check_reply() 拿它和第一帧回复比较。
 * 多字节字段都按报文字节序写，所以同一份测试在小端和大端两种配置下都能用。
 */
#ifndef SIM_H
#define SIM_H

#include <stdint.h>
#include <string.h>

#include "mxcp/mxcp_can.h"

/* 模拟存储器的地址，都在 32 位范围内 */
#define SIM_RAM_BASE 0x00010000u
#define SIM_RAM_SIZE 512u
#define SIM_FLASH_BASE 0x80000000u
#define SIM_FLASH_SIZE 1024u

#define SIM_SEG_LEN 128u
#define SIM_SEG0_PAGE0 (SIM_RAM_BASE + 0u)
#define SIM_SEG0_PAGE1 (SIM_RAM_BASE + SIM_SEG_LEN)
#define SIM_SEG1_PAGE0 (SIM_RAM_BASE + (2u * SIM_SEG_LEN))

#define SIM_MASTER_ID 0x7E1u
#define SIM_SLAVE_ID 0x7E2u
#define SIM_BROADCAST_ID 0x7DFu

#define SIM_SEED_LEN 16u

typedef struct {
    uint32_t id;
    uint8_t len;
    uint8_t is_fd;        /* 协议栈要求发送的帧类型 */
    uint8_t is_extended;
    uint8_t data[64];
} sim_frame_t;

extern uint8_t sim_ram[SIM_RAM_SIZE];
extern uint8_t sim_flash[SIM_FLASH_SIZE];
extern sim_frame_t sim_tx[64];
extern uint8_t sim_extended; /* 调 sim_config() 之前置 1，就按扩展帧配置 */
extern uint8_t sim_tx_count;
extern uint8_t sim_tx_busy; /* 0 = 不忙，1 到 254 = 接下来这么多帧回忙，255 = 一直忙 */
extern uint8_t sim_irq_enabled; /* 模拟的全局中断使能位，1 = 开着。只在带临界区移植层的变体里有意义 */
extern uint32_t sim_time;
extern uint8_t sim_pending_mode; /* 1 = 支持异步的回调都先回 MXCP_PENDING */
extern uint8_t sim_notify_last;
extern uint8_t sim_notify_count;
extern uint32_t sim_requests;
extern uint8_t sim_ecu_page;
extern uint8_t sim_set_page_count;
extern uint8_t sim_copy_count;
extern uint8_t sim_copy_src_seg;
extern uint8_t sim_copy_src_page;
extern uint8_t sim_copy_dst_seg;
extern uint8_t sim_copy_dst_page;
extern uint8_t sim_seg_mode;
extern uint8_t sim_user_count;
extern uint8_t sim_pgm_start_count;
extern uint8_t sim_pgm_reset_count;
extern uint8_t sim_clear_count;
extern mxcp_addr_t sim_clear_addr;
extern uint32_t sim_clear_len;
extern uint8_t sim_program_count;
extern uint32_t sim_program_bytes;
extern uint8_t sim_prepare_count;
/* 模拟应用的回调表，测试可以改其中一项后重新调 sim_config() */
extern mxcp_callbacks_t sim_callbacks;

extern uint8_t sim_cto[64];
extern uint16_t sim_cto_len;
extern uint8_t sim_exp[64];
extern uint16_t sim_exp_len;

/* 初始化协议栈和模拟环境。is_fd 为 1 时用 CAN FD，否则用经典 CAN */
void sim_init(uint8_t is_fd);
/* 自己指定传输层参数和需要保护的资源，然后初始化 */
void sim_config(uint8_t is_fd, uint8_t pad_to_8, uint8_t daq_id_fixed, uint8_t protected_resources);
/* 当前配置的帧补齐长度，0 表示不补齐 */
uint8_t sim_padding(void);
/* 当前配置下单条命令包、单个数据包的最大长度 */
uint16_t sim_max_cto(void);
uint16_t sim_max_dto(void);
/* 清掉存储器、总线上记录的帧和各种计数，不动协议栈 */
void sim_clear(void);
/* 协议栈支持哪些资源，CONNECT 和 GET_STATUS 回复里应该是这个值 */
uint8_t sim_resources(void);
/* 当前配置下帧补齐后的长度 */
uint8_t sim_padded_len(uint8_t len);
/* 把命令缓冲区发出去，返回第一帧回复，没有回复返回 NULL */
sim_frame_t *sim_send(void);
/* 第一帧回复和期望缓冲区比较，相同返回 1 */
int sim_check_reply(void);
/* 建立连接并检查 CONNECT 回复 */
void sim_connect(void);
/* 发 GET_STATUS，取出会话状态和保护状态，两个参数都可以填 NULL */
void sim_read_status(uint8_t *status, uint8_t *protection);
/* 用种子和密钥解开一个资源 */
void sim_unlock(uint8_t resource);

#define CMD_BEGIN() (sim_cto_len = 0u)
#define CMD_U8(v) sim_cto[sim_cto_len++] = (uint8_t)(v)
#define CMD_U16(v) \
    do { \
        mxcp_put_u16(&sim_cto[sim_cto_len], (uint16_t)(v)); \
        sim_cto_len = (uint16_t)(sim_cto_len + 2u); \
    } while (0)
#define CMD_U32(v) \
    do { \
        mxcp_put_u32(&sim_cto[sim_cto_len], (uint32_t)(v)); \
        sim_cto_len = (uint16_t)(sim_cto_len + 4u); \
    } while (0)
#define CMD_BYTES(p, n) \
    do { \
        memcpy(&sim_cto[sim_cto_len], (p), (size_t)(n)); \
        sim_cto_len = (uint16_t)(sim_cto_len + (uint16_t)(n)); \
    } while (0)

#define EXP_BEGIN() (sim_exp_len = 0u)
#define EXP_U8(v) sim_exp[sim_exp_len++] = (uint8_t)(v)
#define EXP_U16(v) \
    do { \
        mxcp_put_u16(&sim_exp[sim_exp_len], (uint16_t)(v)); \
        sim_exp_len = (uint16_t)(sim_exp_len + 2u); \
    } while (0)
#define EXP_U32(v) \
    do { \
        mxcp_put_u32(&sim_exp[sim_exp_len], (uint32_t)(v)); \
        sim_exp_len = (uint16_t)(sim_exp_len + 4u); \
    } while (0)
#define EXP_BYTES(p, n) \
    do { \
        memcpy(&sim_exp[sim_exp_len], (p), (size_t)(n)); \
        sim_exp_len = (uint16_t)(sim_exp_len + (uint16_t)(n)); \
    } while (0)

/* 发命令，要求回复和期望缓冲区一致 */
#define EXPECT_REPLY() \
    do { \
        (void)sim_send(); \
        CHECK(sim_check_reply()); \
    } while (0)
/* 发命令，要求没有回复 */
#define EXPECT_SILENT() \
    do { \
        (void)sim_send(); \
        CHECK_EQ(sim_tx_count, 0u); \
    } while (0)
/* 发命令，要求只回一个 [FF] */
#define EXPECT_OK() \
    do { \
        EXP_BEGIN(); \
        EXP_U8(MXCP_PID_RES); \
        EXPECT_REPLY(); \
    } while (0)
/* 发命令，要求回错误包 [FE][e] */
#define EXPECT_ERR(e) \
    do { \
        EXP_BEGIN(); \
        EXP_U8(MXCP_PID_ERR); \
        EXP_U8(e); \
        EXPECT_REPLY(); \
    } while (0)
/*
 * 检查协议栈主动发出的帧，比如应用调用 mxcp_cmd_done() 之后的回复、mxcp_send_event() 发的事件。
 * 只比较总线上的第一帧，不再发命令。
 */
#define EXPECT_ASYNC_REPLY() CHECK(sim_check_reply())
#define EXPECT_ASYNC_OK() \
    do { \
        EXP_BEGIN(); \
        EXP_U8(MXCP_PID_RES); \
        CHECK(sim_check_reply()); \
    } while (0)
#define EXPECT_ASYNC_ERR(e) \
    do { \
        EXP_BEGIN(); \
        EXP_U8(MXCP_PID_ERR); \
        EXP_U8(e); \
        CHECK(sim_check_reply()); \
    } while (0)
/* 检查总线上第 index 帧：CAN ID 和内容要和期望缓冲区一致，后面只允许补齐字节 */
#define EXPECT_FRAME(index, id) CHECK(sim_check_frame((index), (id)))

#if MXCP_ENABLE_DAQ
/* 测量配置的辅助函数，每一步都检查回复 */
/* FREE_DAQ 后分配 count 个列表，每个列表 odt_count 个 ODT，每个 ODT entries 个元素 */
void sim_alloc_lists(uint16_t count, uint8_t odt_count, uint8_t entries);
/* SET_DAQ_LIST_MODE，优先级固定填 0 */
void sim_set_daq_mode(uint16_t daq, uint8_t mode, uint16_t event, uint8_t prescaler);
/* SET_DAQ_PTR */
void sim_set_daq_ptr(uint16_t daq, uint8_t odt, uint8_t idx);
/* WRITE_DAQ，地址扩展填 0 */
void sim_write_daq(uint8_t size, uint32_t addr);
/* START_STOP_DAQ_LIST 启动，first_pid 是回复里应有的第一个编号 */
void sim_daq_start(uint16_t daq, uint8_t first_pid);
/* START_STOP_DAQ_LIST 停止 */
void sim_daq_stop(uint16_t daq);
#endif
int sim_check_frame(uint8_t index, uint32_t id);

#endif /* SIM_H */
