/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp.h
 *
 * mxcp：ECU 侧 XCP 从站协议栈（ASAM MCD-1 XCP），协议层对外接口。
 *
 * 结构：
 *   协议层  本头文件。处理所有命令，不关心底层用什么总线。
 *   传输层  目前有 CAN / CAN FD，见 mxcp_can.h。以后加别的总线只需要实现 mxcp_transport_t。
 *   应用    提供存储器访问、种子密钥、标定页、刷写等回调，见 mxcp_callbacks_t。
 *
 * 约定：
 *   一个 ECU 只有一个 XCP 从站实例，全局唯一。
 *   协议层不分配动态内存，不依赖操作系统。
 *   直接接口不可并发调用或重入。多核、跨任务或 ISR 投递见 mxcp_dispatch.h。
 */
#ifndef MXCP_H
#define MXCP_H

#include "mxcp_def.h"
#include "mxcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 协议栈版本 */
#define MXCP_LIB_VERSION_MAJOR 0
#define MXCP_LIB_VERSION_MINOR 1

/* on_notify 回调的通知码 */
#define MXCP_NOTIFY_CONNECT 0 /* 上位机建立了连接 */
#define MXCP_NOTIFY_DISCONNECT 1 /* 连接断开 */
#define MXCP_NOTIFY_PGM_START 2 /* 进入刷写状态 */
#define MXCP_NOTIFY_PGM_END 3 /* 退出刷写状态 */

/* on_request 回调的请求位，和 SET_REQUEST 的状态位一致 */
#define MXCP_REQUEST_STORE_CAL MXCP_SS_STORE_CAL_REQ
#define MXCP_REQUEST_STORE_DAQ MXCP_SS_STORE_DAQ_REQ
#define MXCP_REQUEST_CLEAR_DAQ MXCP_SS_CLEAR_DAQ_REQ

/*
 * 回调返回这个值表示工作还没做完：协议栈先回 EV_CMD_PENDING 事件，
 * 等应用提交最终结果再发回复。异步作业在回调中保存 mxcp_cmd_token()。
 */
#define MXCP_PENDING 0xFFu

/* 地址：32 位地址加 1 字节地址扩展。地址扩展的含义由应用自己定义 */
typedef struct {
    uint32_t addr;
    uint8_t ext;
} mxcp_addr_t;

/* 事件通道：描述应用里一个可以触发测量的时刻，比如 1 毫秒周期任务 */
typedef struct {
    uint16_t time_cycle;  /* 周期值，0 表示不是周期事件 */
    uint8_t time_unit;    /* 周期单位，取值 MXCP_TIME_UNIT_xxx */
    uint8_t priority;     /* 事件优先级，0 或 1，只用于告诉上位机 */
    uint8_t max_daq_list; /* 这个事件上最多挂几个测量列表，只用于告诉上位机 */
    const char *name;     /* 事件通道名，可以填 NULL */
} mxcp_event_cfg_t;

/* 标识信息：GET_ID 按类型取对应的文本 */
typedef struct {
    uint8_t type; /* 标识类型，取值 MXCP_ID_xxx，0x80 到 0xFF 留给用户 */
    const char *text; /* 以 0 结尾的文本 */
} mxcp_id_cfg_t;

/* 标定段：一个标定段有若干页，每页有自己的起始地址。第 0 页是换页时的基准页 */
typedef struct {
    const char *name;      /* 段名 */
    uint8_t page_count;    /* 页数 */
    uint8_t address_extension; /* 访问这个段用的地址扩展，只用于告诉上位机 */
    uint8_t page_properties; /* MXCP_PAGE_xxx 的组合，只用于告诉上位机 */
    const mxcp_addr_t *page_addr; /* 每一页的起始地址，共 page_count 个 */
    uint32_t length;       /* 段长度，字节 */
} mxcp_segment_cfg_t;

/* 扇区：刷写时擦除的最小单位 */
typedef struct {
    mxcp_addr_t addr; /* 扇区起始地址 */
    uint32_t length;  /* 扇区长度，字节 */
    const char *name; /* 扇区名 */
} mxcp_sector_cfg_t;

/*
 * 应用回调。返回 MXCP_OK（0）表示成功，其他值是 MXCP_ERR_xxx 错误码，
 * 协议栈把它放进错误包回给上位机。不需要的回调填 NULL。
 */
typedef struct {
    /* 读存储器：从 addr 读 len 字节到 dst。填 NULL 默认拒绝读取，见 MXCP_DIRECT_MEMORY_ACCESS */
    uint8_t (*read_mem)(mxcp_addr_t addr, uint8_t *dst, uint32_t len);
    /* 写存储器：把 src 的 len 字节写到 addr。填 NULL 默认拒绝写入，见 MXCP_DIRECT_MEMORY_ACCESS */
    uint8_t (*write_mem)(mxcp_addr_t addr, const uint8_t *src, uint32_t len);
    /* 当前时间戳，单位由配置里的时间戳单位决定。填 NULL 时时间戳恒为 0 */
    uint32_t (*get_timestamp)(void);
    /* 会话状态变化通知，参数是 MXCP_NOTIFY_xxx */
    void (*on_notify)(uint8_t notify);
    /* SET_REQUEST 请求保存到非易失存储器。request 是 MXCP_REQUEST_xxx 的组合。可以返回 MXCP_PENDING */
    uint8_t (*on_request)(uint8_t request);
    /* 取种子：把种子写到 seed，长度写到 len，不超过 MXCP_SEED_KEY_MAX_LEN */
    uint8_t (*get_seed)(uint8_t resource, uint8_t *seed, uint8_t *len);
    /* 校验密钥：返回 0 表示密钥正确 */
    uint8_t (*unlock)(uint8_t resource, const uint8_t *key, uint8_t len);
    /*
     * 用户自定义命令：把回复数据写到 resp，长度写到 resp_len，不超过 max_len。
     * len 是子命令码后面收到的字节数，总线上补齐的字节也算在里面，应用要自己约定数据长度
     */
    uint8_t (*user_cmd)(uint8_t sub_cmd, const uint8_t *data, uint16_t len, uint8_t *resp, uint16_t *resp_len, uint16_t max_len);
    /* 切换标定页。mode 是 MXCP_CAL_ECU、MXCP_CAL_XCP 的组合。可以返回 MXCP_PENDING */
    uint8_t (*set_cal_page)(uint8_t segment, uint8_t page, uint8_t mode);
    /*
     * 查标定页：回 segment 段当前用的页号，mode 是 MXCP_CAL_ECU 或 MXCP_CAL_ALL。
     * 填 NULL 时上位机用这两种模式查询会回 MXCP_ERR_MODE_NOT_VALID，查 XCP 用的页不需要这个回调
     */
    uint8_t (*get_cal_page)(uint8_t segment, uint8_t mode);
    /* 复制标定页，从源段源页复制到目标段目标页。可以返回 MXCP_PENDING */
    uint8_t (*copy_cal_page)(uint8_t src_segment, uint8_t src_page, uint8_t dst_segment, uint8_t dst_page);
    /* 设置段模式，mode 是 MXCP_SEGMENT_FREEZE */
    uint8_t (*set_segment_mode)(uint8_t segment, uint8_t mode);
    /* 刷写开始。填 NULL 表示不支持刷写。可以返回 MXCP_PENDING */
    uint8_t (*pgm_start)(void);
    /* 擦除：从 addr 开始擦 len 字节。填 NULL 表示不支持擦除。可以返回 MXCP_PENDING */
    uint8_t (*pgm_clear)(mxcp_addr_t addr, uint32_t len);
    /*
     * 编程：把 data 的 len 字节写到 addr。填 NULL 表示不支持编程。可以返回 MXCP_PENDING，
     * 但主机块模式进行中不要返回。地址永远是这一批数据自己的地址，应用可以内部做缓冲。
     */
    uint8_t (*pgm_program)(mxcp_addr_t addr, const uint8_t *data, uint32_t len);
    /* 把缓冲的数据真正写进非易失存储器，上位机发 PROGRAM_PREPARE 时调用。填 NULL 时这个命令直接回成功 */
    uint8_t (*pgm_prepare)(void);
    /* 刷写结束 */
    uint8_t (*pgm_reset)(void);
} mxcp_callbacks_t;

/*
 * 传输层接口，由传输层实现，协议层调用。
 */
typedef struct {
    uint16_t max_cto; /* 命令包最大长度，含命令码 */
    uint16_t max_dto; /* 数据包最大长度，含 PID */
    uint8_t version_major; /* 传输层规范版本 */
    uint8_t version_minor;
    /* 发送回复、错误包、事件包、服务请求包。data[0] 是 PID，len 不超过 max_cto，返回前须复制数据 */
    void (*send_response)(const uint8_t *data, uint16_t len);
    /* 发送一帧测量数据，len 不超过 max_dto。返回 0 表示已发出，1 表示发送忙 */
    uint8_t (*send_daq)(const uint8_t *data, uint16_t len, uint16_t daq_list);
    /*
     * 传输层专用命令 0xF2。cto 是整条命令，len 是长度。把回复数据写到 resp（不含 PID），
     * 长度写到 resp_len，最多写 max_cto - 1 字节。返回错误码，0 表示成功。
     */
    uint8_t (*transport_cmd)(const uint8_t *cto, uint16_t len, uint8_t *resp, uint16_t *resp_len);
} mxcp_transport_t;

/* 协议栈配置，mxcp_init() 之后必须一直有效 */
typedef struct {
    const mxcp_transport_t *transport;
    const mxcp_callbacks_t *callbacks; /* 可以为 NULL */
    const mxcp_event_cfg_t *events; /* 事件通道表 */
    uint16_t event_count;
    const mxcp_id_cfg_t *ids; /* 标识信息表 */
    uint16_t id_count;
    const mxcp_segment_cfg_t *segments; /* 标定段表 */
    uint8_t segment_count;
    const mxcp_sector_cfg_t *sectors; /* 扇区表 */
    uint8_t sector_count;
    uint8_t protected_resources; /* MXCP_RES_xxx 的组合，这些资源需要种子和密钥 */
} mxcp_cfg_t;

/* 初始化并清空会话。cfg 和所引用的表须持续有效。NULL 或无效配置使协议层停用。
 * max_cto 范围为 8 至 min(255, max(64, MXCP_MAX_UPLOAD + 1))，包含 PID。 */
void mxcp_init(const mxcp_cfg_t *cfg);

/*
 * 软件换页：addr 落在某个标定段的第 0 页范围里时，把它换成这个段当前给 XCP 用的页上的对应地址，
 * 结果写到 out。应用可以在自己的存储器访问回调里先调用它。关闭标定页功能时原样返回。
 */
void mxcp_pag_translate(mxcp_addr_t addr, mxcp_addr_t *out);

/* 收到一条完整的命令包，cto[0] 是命令码。处理完立即发回复 */
void mxcp_rx(const uint8_t *cto, uint16_t len);

/*
 * 收到一帧上位机发来的数据包。如果它匹配某个正在运行的激励 ODT，就收下并返回 1
 * （开了暂存区时先暂存，等激励事件触发才写进存储器），否则什么也不做并返回 0，
 * 调用者应该把它当命令交给 mxcp_rx()。
 */
uint8_t mxcp_stim_rx(const uint8_t *dto, uint16_t len);

/* 协议任务周期调用，先重试 CAN 应答、事件和服务请求，再重试排队的测量帧 */
void mxcp_main_function(void);

typedef enum {
    MXCP_TIMEOUT_NONE = 0,
    MXCP_TIMEOUT_COMMAND,
    MXCP_TIMEOUT_BLOCK
} mxcp_timeout_t;

/* 仅协议任务调用一次，elapsed_ms 为距上次推进的毫秒数，不是绝对时钟。
 * 到期时返回等待类型并结束协议等待。不能中止硬件操作或回滚已写入的数据。 */
mxcp_timeout_t mxcp_advance_time(uint32_t elapsed_ms);

/* 在协议上下文触发采样，event_channel 是事件通道表的下标。 */
void mxcp_event(uint16_t event_channel);

/*
 * 启用 MXCP_ENABLE_CMD_PENDING 且回调返回 MXCP_PENDING 后，对当前命令报告一次结果。
 * err 为 0 表示成功。SYNCH、断开或重新初始化后，应用必须丢弃原操作的完成通知。
 * 不要在中断里调用，也不要和 mxcp_rx() 同时调用。
 */
void mxcp_cmd_done(uint8_t err);

/* 在支持异步的回调中取得本次命令编号，随作业一起保存。非命令期间和关闭异步时返回 0。 */
typedef uint64_t mxcp_cmd_token_t;
mxcp_cmd_token_t mxcp_cmd_token(void);

/* 仅协议上下文调用。编号匹配且正在等待时提交最终结果并返回 1，过期或重复通知返回 0。 */
uint8_t mxcp_cmd_done_checked(mxcp_cmd_token_t token, uint8_t err);

/* 主动发事件包。code 是 MXCP_EV_xxx，info 可以为 NULL。有效数据超过 max_cto - 2 时不发送。 */
void mxcp_send_event(uint8_t code, const uint8_t *info, uint8_t len);

/* 主动发服务请求包。num 是 MXCP_SERV_xxx，data 可以为 NULL */
void mxcp_send_service_request(uint8_t num, const uint8_t *data, uint8_t len);

/* 应用主动终止会话，发 EV_SESSION_TERMINATED 事件 */
void mxcp_disconnect(void);

/* 1 表示已连接 */
uint8_t mxcp_is_connected(void);

/* 1 表示有命令在等待异步完成通知 */
uint8_t mxcp_is_cmd_pending(void);

/* 协议上下文读取。计数饱和于 UINT32_MAX，断开和 FREE_DAQ 不清零，重新初始化清零。 */
typedef struct {
    uint32_t daq_read_errors;   /* 读取失败并补零的元素 */
    uint32_t daq_tx_dropped;    /* 驱动忙且无法排队的 DTO */
    uint32_t stim_overwritten;  /* 同一 ODT 未提交就被新帧覆盖 */
    uint32_t stim_dropped;      /* 暂存区不足 */
    uint32_t stim_write_errors; /* 写回失败的元素 */
} mxcp_daq_stats_t;

mxcp_daq_stats_t mxcp_daq_stats(void);

/* 1 表示至少有一个测量列表在运行 */
uint8_t mxcp_is_daq_running(void);

#ifdef __cplusplus
}
#endif

#endif /* MXCP_H */
