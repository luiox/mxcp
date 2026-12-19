/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_priv.h
 *
 * 协议层内部使用的状态和函数，应用不要包含这个头文件。
 */
#ifndef MXCP_PRIV_H
#define MXCP_PRIV_H

#include "mxcp/mxcp.h"

/*
 * 命令处理函数的返回值：0 表示回复已放进响应缓冲区，1 表示不回复，
 * 其他值是 MXCP_ERR_xxx 错误码。
 */
#define MXCP_PROC_OK 0
#define MXCP_PROC_NO_REPLY 1

/* 传输地址：指向存储器，或者指向协议栈内部的一块只读缓冲区 */
typedef struct {
    uint8_t is_ptr;      /* 1 = 指向内部缓冲区 */
    mxcp_addr_t addr;    /* is_ptr = 0 时有效 */
    const uint8_t *ptr;  /* is_ptr = 1 时有效 */
    uint32_t ptr_len;    /* 内部缓冲区还剩多少字节可读 */
} mxcp_mta_t;

#define MXCP_PID_UNASSIGNED 0xFFu
#define MXCP_STIM_STAGE (MXCP_ENABLE_DAQ && MXCP_ENABLE_STIM && (MXCP_STIM_QUEUE > 0))

static inline void mxcp_count(uint32_t *counter)
{
    if (*counter != UINT32_MAX) {
        (*counter)++;
    }
}

/* ODT 元素：测量时要搬的一个对象 */
typedef struct {
    uint32_t addr;
    uint8_t ext;
    uint8_t size;
    uint8_t bit_offset;
} mxcp_entry_t;

/* ODT：一次事件里一起发送的一组元素 */
typedef struct {
    uint16_t first_entry; /* 第一个元素在元素池里的下标 */
    uint16_t entry_count;
    uint8_t stim; /* 暂存区编号加 1，0 表示这个 ODT 没有暂存的激励数据 */
} mxcp_odt_t;

/* 测量列表 */
typedef struct {
    uint16_t event_channel;
    uint8_t prescaler;
    uint8_t prescaler_cnt;
    uint8_t flags;        /* MXCP_DAQ_xxx */
    uint8_t first_odt;    /* 第一个 ODT 在 ODT 池里的下标 */
    uint8_t odt_count;
    uint8_t first_pid;    /* 第一个 ODT 的绝对编号，也是测量帧的 PID */
    uint8_t overload;     /* 1 = 丢过帧，下一帧的 PID 最高位要置 1 */
} mxcp_list_t;

/* 测量部分的总状态 */
typedef struct {
    uint16_t list_count;  /* ALLOC_DAQ 分配的列表数 */
    uint16_t odt_used;    /* ODT 池已用数量 */
    uint16_t entry_used;  /* 元素池已用数量 */
    uint16_t start_mask;  /* 回复发出去之后要启动的列表 */
    uint8_t ptr_valid;    /* SET_DAQ_PTR 设过的指针是否有效 */
    uint8_t ptr_daq;
    uint8_t ptr_odt;
    uint8_t ptr_entry;
    uint8_t running;      /* 正在运行的列表数 */
    uint8_t pid_used[32]; /* 绝对 ODT 编号占用表，252 到 255 留给 PID */
#if MXCP_DAQ_TX_QUEUE > 0
    uint8_t q_count;      /* 队列里的帧数 */
    uint8_t q_head;       /* 队头下标 */
    uint8_t q_len[MXCP_DAQ_TX_QUEUE];
    uint8_t q_list[MXCP_DAQ_TX_QUEUE]; /* 队列里每一帧属于哪个列表 */
    uint8_t q_frame[MXCP_DAQ_TX_QUEUE][MXCP_DAQ_FRAME_MAX];
#endif
#if MXCP_STIM_STAGE
    uint8_t stim_used[MXCP_STIM_QUEUE];
    uint8_t stim_len[MXCP_STIM_QUEUE];
    uint8_t stim_buf[MXCP_STIM_QUEUE][MXCP_DAQ_FRAME_MAX];
#endif
    mxcp_list_t lists[MXCP_DAQ_MAX_LISTS];
    mxcp_odt_t odts[MXCP_DAQ_MAX_ODTS];
    mxcp_entry_t entries[MXCP_DAQ_MAX_ENTRIES];
} mxcp_daq_t;

#define MXCP_CMD_TIMER (MXCP_ENABLE_CMD_PENDING && (MXCP_CMD_TIMEOUT_MS > 0))
#define MXCP_BLOCK_TIMER (MXCP_ENABLE_MASTER_BLOCK_MODE && (MXCP_BLOCK_TIMEOUT_MS > 0))
#if MXCP_CMD_TIMEOUT_MS < 0 || MXCP_CMD_TIMEOUT_MS > UINT32_MAX || MXCP_BLOCK_TIMEOUT_MS < 0 || MXCP_BLOCK_TIMEOUT_MS > UINT32_MAX
#error "XCP timeouts must be in [0, UINT32_MAX] milliseconds"
#endif

/* 协议栈状态，全局唯一 */
typedef struct {
    const mxcp_cfg_t *cfg;
#if MXCP_CAN_CTO_QUEUE > 0
    void (*flush_cto)(void); /* CAN 适配层注册。自定义传输层不需要链接 CAN。 */
#endif
#if MXCP_CMD_TIMER || MXCP_BLOCK_TIMER
    uint32_t remaining_ms; /* 等待异步完成和等待块续包互斥。 */
#endif
    uint8_t connected;
    uint8_t store_pending; /* 等待持久化的 MXCP_SS_STORE_xxx_REQ 位 */
    uint8_t protection;     /* 还锁着的资源 */
    uint8_t pending;        /* 1 = 有命令在等应用调用 mxcp_cmd_done() */
#if MXCP_ENABLE_CMD_PENDING
    mxcp_cmd_token_t cmd_token;
#endif
    uint16_t resp_len;
    /* 即使限制单次上传长度，也要容纳其他 CAN FD 命令的完整应答。 */
    uint8_t resp[(MXCP_MAX_UPLOAD < 63) ? 64u : (1u + MXCP_MAX_UPLOAD)];
    mxcp_mta_t mta;
#if MXCP_ENABLE_SEED_KEY
    uint8_t seed_res;   /* 正在取种子的资源，0 表示没有 */
    uint8_t seed_len;   /* 种子总长度 */
    uint8_t seed_pos;   /* 已经发给上位机的种子字节数 */
    uint8_t seed_buf[MXCP_SEED_KEY_MAX_LEN];
    uint8_t key_res;    /* 正在收密钥的资源，0 表示没有 */
    uint8_t key_total;  /* 密钥总长度 */
    uint8_t key_pos;    /* 已经收到的密钥字节数 */
    uint8_t key_buf[MXCP_SEED_KEY_MAX_LEN];
#endif
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    uint8_t block_next; /* 期望的续包命令码，0 表示没有正在接收的块 */
    uint8_t block_remaining;
#endif
#if MXCP_ENABLE_PAG
    uint8_t xcp_page[MXCP_PAG_MAX_SEGMENTS]; /* 每个段当前给 XCP 用的页号 */
    uint8_t seg_mode[MXCP_PAG_MAX_SEGMENTS]; /* 每个段的段模式 */
    uint8_t pag_pending; /* 1 = 有一次切页等应用做完，2 = 有一次段模式修改等应用做完 */
    uint8_t pag_seg;     /* 等结果的那次操作针对的段号 */
    uint8_t pag_value;   /* 等结果的那次操作要写进去的值：页号或段模式 */
#endif
#if MXCP_ENABLE_PGM
    uint8_t pgm_active; /* 1 = 刷写进行中 */
    uint8_t pgm_start_pending; /* 1 = PROGRAM_START 在等应用调用 mxcp_cmd_done() */
    uint16_t pgm_pending_bytes; /* 异步编程成功后才推进 MTA */
#endif
#if MXCP_ENABLE_DAQ
    mxcp_daq_t daq;
    mxcp_daq_stats_t daq_stats;
#endif
} mxcp_state_t;

extern mxcp_state_t mxcp;

#if MXCP_ENABLE_DAQ
MXCP_STATIC_ASSERT(MXCP_DAQ_MAX_LISTS <= 16);    /* start_mask 是 16 位 */
MXCP_STATIC_ASSERT(MXCP_DAQ_MAX_ODTS <= 252);    /* 绝对 ODT 编号最多 252 个 */
MXCP_STATIC_ASSERT(MXCP_DAQ_MAX_ENTRIES <= 65535); /* entry_used 是 16 位 */
MXCP_STATIC_ASSERT(MXCP_DAQ_MAX_ENTRY_SIZE <= 255);
MXCP_STATIC_ASSERT(MXCP_DAQ_TIMESTAMP_SIZE == 0 || MXCP_DAQ_TIMESTAMP_SIZE == 1 || MXCP_DAQ_TIMESTAMP_SIZE == 2 || MXCP_DAQ_TIMESTAMP_SIZE == 4);
MXCP_STATIC_ASSERT(MXCP_STIM_QUEUE <= 255);
MXCP_STATIC_ASSERT(MXCP_DAQ_TX_QUEUE <= 255);
MXCP_STATIC_ASSERT(MXCP_DAQ_FRAME_MAX >= 8 && MXCP_DAQ_FRAME_MAX <= 255);
#endif
MXCP_STATIC_ASSERT(MXCP_PAG_MAX_SEGMENTS <= 255);
MXCP_STATIC_ASSERT(MXCP_MAX_UPLOAD >= 1 && MXCP_MAX_UPLOAD <= 255);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
MXCP_STATIC_ASSERT(MXCP_BLOCK_MAX_BS >= 1 && MXCP_BLOCK_MAX_BS <= 255);
#endif

/* 回复缓冲区操作，在 mxcp_core.c 里 */
void mxcp_resp_begin(void);
void mxcp_resp_u8(uint8_t v);
void mxcp_resp_u16(uint16_t v);
void mxcp_resp_u32(uint32_t v);
void mxcp_resp_bytes(const uint8_t *data, uint16_t len);
uint16_t mxcp_resp_room(void);
void mxcp_resp_send(void);
void mxcp_send_err(uint8_t err);
void mxcp_reset_session(void);

/* 存储器访问和传输地址，在 mxcp_mem.c 里 */
uint8_t mxcp_mem_read(mxcp_addr_t addr, uint8_t *dst, uint32_t len);
uint8_t mxcp_mem_write(mxcp_addr_t addr, const uint8_t *src, uint32_t len);
void mxcp_mta_set(mxcp_addr_t addr);
void mxcp_mta_set_ptr(const uint8_t *ptr, uint32_t len);
void mxcp_mta_skip(uint32_t len);
/* 从传输地址读 len 字节，读完后传输地址后移 len */
uint8_t mxcp_mta_read(uint8_t *dst, uint32_t len);
/* 往传输地址写 len 字节，写完后传输地址后移 len */
uint8_t mxcp_mta_write(const uint8_t *src, uint32_t len);
int mxcp_mem_cmd(const uint8_t *cto, uint16_t len);
void mxcp_mem_reset(void);
/* DOWNLOAD 和 PROGRAM 共用分包规则，只有整块成功才回复。 */
uint8_t mxcp_chunk_size(const uint8_t *cto, uint16_t len, uint16_t *size);
int mxcp_chunk_result(uint8_t err, uint16_t size);

/* 会话状态通知，在 mxcp_core.c 里，参数是 MXCP_NOTIFY_xxx */
void mxcp_notify(uint8_t code);

/*
 * 校验上下文，在 mxcp_crc.c 里实现。init 一次，update 若干次，最后 value 取结果。
 * type 是 MXCP_CKSUM_xxx。tests/test_checksum.c 会用到，所以放在这里。
 */
typedef struct {
    uint8_t type;
    uint8_t tail_len;  /* 攒着没凑够 4 字节的尾巴长度 */
    uint8_t tail[4];
    uint32_t bytes;    /* 字节和 */
    uint32_t words;    /* 16 位字和 */
    uint32_t dwords;   /* 32 位双字和 */
    uint16_t crc;      /* CRC_16 或 CRC_16_CITT 的中间值 */
    uint32_t crc32;    /* CRC_32 的中间值 */
} mxcp_cksum_t;

void mxcp_cksum_init(mxcp_cksum_t *c, uint8_t type);
void mxcp_cksum_update(mxcp_cksum_t *c, const uint8_t *data, uint32_t len);
uint32_t mxcp_cksum_value(const mxcp_cksum_t *c);

/* 资源保护，在 mxcp_core.c 里。资源被锁时返回 MXCP_ERR_ACCESS_LOCKED，否则返回 0 */
uint8_t mxcp_check_resource(uint8_t resource);
int mxcp_seed_cmd(const uint8_t *cto, uint16_t len);
void mxcp_seed_reset(void);

/* 列表配置只由协议任务修改，DAQ 与 STIM 共用同一份 ODT 定义。 */
uint16_t mxcp_odt_size(const mxcp_odt_t *odt);
#if MXCP_STIM_STAGE
void mxcp_stim_release(mxcp_odt_t *odt);
void mxcp_stim_commit(mxcp_odt_t *odt, uint8_t *buf);
#endif
int mxcp_daq_cmd(const uint8_t *cto, uint16_t len);
void mxcp_daq_reset(void);
/* 清空动态测量配置，测量在运行时不做任何事 */
void mxcp_daq_clear_config(void);
/* 把发送队列里的测量帧发出去，由 mxcp_main_function() 调用 */
void mxcp_daq_flush(void);
void mxcp_daq_stop_all(void);
uint8_t mxcp_daq_is_running(void);
/* 启动命令的回复发出去之后调用，这时才把列表置为运行 */
void mxcp_daq_start_deferred(void);

/* 标定页，在 mxcp_pag.c 里 */
int mxcp_pag_cmd(const uint8_t *cto, uint16_t len);
/* 会话结束时调用：XCP 用的页都回到第 0 页 */
void mxcp_pag_reset(void);
/* 应用通知异步命令做完时调用：成功才把页号或段模式记下来 */
void mxcp_pag_finish(uint8_t err);

/* 刷写，在 mxcp_pgm.c 里 */
int mxcp_pgm_cmd(const uint8_t *cto, uint16_t len);
/* 退出刷写状态，刷写进行中时调用应用的 pgm_reset 并发通知 */
void mxcp_pgm_reset(void);
/* 应用通知异步命令做完时调用：PROGRAM_START 成功才进入刷写状态 */
void mxcp_pgm_finish(uint8_t err);

#endif /* MXCP_PRIV_H */
