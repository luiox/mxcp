/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 多个生产者、一个协议任务。队列由应用静态分配，不能用两条队列同时驱动同一个协议栈。
 */
#ifndef MXCP_DISPATCH_H
#define MXCP_DISPATCH_H

#include "mxcp_can.h"

#if MXCP_ENABLE_DISPATCH
#if MXCP_DISPATCH_CAPACITY < 2 || MXCP_DISPATCH_CAPACITY > 65535
#error "MXCP_DISPATCH_CAPACITY must be in [2, 65535]"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MXCP_DISPATCH_OK = 0,
    MXCP_DISPATCH_INVALID,
    MXCP_DISPATCH_FULL,
    MXCP_DISPATCH_BUSY
} mxcp_dispatch_result_t;

/* enter/leave 必须提供跨核互斥和内存可见性，返回值可用于保存本核中断状态。 */
typedef struct {
    void *context;
    uintptr_t (*enter)(void *context);
    void (*leave)(void *context, uintptr_t saved);
} mxcp_dispatch_lock_t;

typedef struct {
    uint16_t depth;
    uint16_t high_water;
    uint32_t can_full;
    uint32_t event_full;
    uint32_t done_full;
    uint32_t stale_done;
} mxcp_dispatch_stats_t;

/* 为静态分配公开布局。初始化后仅通过下方函数访问队列及其统计。 */
typedef struct {
    uint8_t kind;
    union {
        struct {
            uint32_t id;
            uint8_t len;
            uint8_t is_fd;
            uint8_t is_extended;
            uint8_t data[64];
        } can;
        uint16_t channel;
        struct {
            mxcp_cmd_token_t token;
            uint8_t err;
        } done;
    } payload;
} mxcp_dispatch_item_t;

typedef struct {
    mxcp_dispatch_lock_t lock;
    mxcp_dispatch_stats_t stats;
    uint16_t head;
    uint8_t running;
    mxcp_dispatch_item_t items[MXCP_DISPATCH_CAPACITY];
} mxcp_dispatch_t;

/* 所有调用方静止时初始化。复制锁配置，不接管 context 的生命周期，不初始化协议层。 */
mxcp_dispatch_result_t mxcp_dispatch_init(mxcp_dispatch_t *q, const mxcp_dispatch_lock_t *lock);

/* 下列投递接口可跨核调用。OK 只表示已入队，FULL 表示未接收，不覆盖旧消息。 */
/* 复制完整 CAN 帧，调用者返回后即可复用原缓冲区。 */
mxcp_dispatch_result_t mxcp_post_can(mxcp_dispatch_t *q, const mxcp_can_frame_t *frame);
/* 只复制事件号。读取测量值和时间戳、写回 STIM 都发生在消费时。 */
mxcp_dispatch_result_t mxcp_post_event(mxcp_dispatch_t *q, uint16_t channel);
/* token 从发起作业的回调取得。队列满时生产者须保留结果并重试。 */
mxcp_dispatch_result_t mxcp_post_done(mxcp_dispatch_t *q, mxcp_cmd_token_t token, uint8_t err);

/* 仅协议任务调用。最多取入口时已有的 budget 条消息，再重试 CTO 和 DAQ 发送。重入返回 BUSY。 */
mxcp_dispatch_result_t mxcp_dispatch_run(mxcp_dispatch_t *q, uint16_t budget);
/* 任意核可读取一致的统计快照；计数饱和，不清零。 */
mxcp_dispatch_result_t mxcp_dispatch_stats(mxcp_dispatch_t *q, mxcp_dispatch_stats_t *out);

#ifdef __cplusplus
}
#endif
#endif /* MXCP_ENABLE_DISPATCH */
#endif /* MXCP_DISPATCH_H */
