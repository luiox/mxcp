/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 跨核入口只操作队列，不读协议状态。协议处理和应用回调不持有队列锁。
 */
#include "mxcp_dispatch.h"

#if MXCP_ENABLE_DISPATCH
#include "mxcp_priv.h"

enum { POST_CAN, POST_EVENT, POST_DONE };

mxcp_dispatch_result_t mxcp_dispatch_init(mxcp_dispatch_t *q, const mxcp_dispatch_lock_t *lock)
{
    if ((q == NULL) || (lock == NULL) || (lock->enter == NULL) || (lock->leave == NULL)) {
        return MXCP_DISPATCH_INVALID;
    }
    q->lock = *lock;
    (void)memset(&q->stats, 0, sizeof(q->stats));
    q->head = 0u;
    q->running = 0u;
    return MXCP_DISPATCH_OK;
}

static uint8_t ready(const mxcp_dispatch_t *q)
{
    return (uint8_t)((q != NULL) && (q->lock.enter != NULL) && (q->lock.leave != NULL));
}

static mxcp_dispatch_result_t post(mxcp_dispatch_t *q, const mxcp_dispatch_item_t *item)
{
    uintptr_t saved;
    uint16_t tail;
    /* 普通流量不能占用最后一格，确保满载时仍能提交一次异步结果。 */
    uint16_t limit = (item->kind == POST_DONE) ? MXCP_DISPATCH_CAPACITY : (MXCP_DISPATCH_CAPACITY - 1u);
    if (!ready(q)) {
        return MXCP_DISPATCH_INVALID;
    }
    saved = q->lock.enter(q->lock.context);
    if (q->stats.depth >= limit) {
        switch (item->kind) {
        case POST_CAN:   mxcp_count(&q->stats.can_full); break;
        case POST_EVENT: mxcp_count(&q->stats.event_full); break;
        default:         mxcp_count(&q->stats.done_full); break;
        }
        q->lock.leave(q->lock.context, saved);
        return MXCP_DISPATCH_FULL;
    }
    tail = (uint16_t)(((uint32_t)q->head + q->stats.depth) % MXCP_DISPATCH_CAPACITY);
    q->items[tail] = *item;
    q->stats.depth++;
    if (q->stats.high_water < q->stats.depth) {
        q->stats.high_water = q->stats.depth;
    }
    q->lock.leave(q->lock.context, saved);
    return MXCP_DISPATCH_OK;
}

mxcp_dispatch_result_t mxcp_post_can(mxcp_dispatch_t *q, const mxcp_can_frame_t *frame)
{
    mxcp_dispatch_item_t item = {0};
    if (!mxcp_can_frame_valid(frame)) {
        return MXCP_DISPATCH_INVALID;
    }
    item.kind = POST_CAN;
    item.payload.can.id = frame->id;
    item.payload.can.len = frame->len;
    item.payload.can.is_fd = frame->is_fd;
    item.payload.can.is_extended = frame->is_extended;
    (void)memcpy(item.payload.can.data, frame->data, frame->len);
    return post(q, &item);
}

mxcp_dispatch_result_t mxcp_post_event(mxcp_dispatch_t *q, uint16_t channel)
{
    mxcp_dispatch_item_t item = {0};
    item.kind = POST_EVENT;
    item.payload.channel = channel;
    return post(q, &item);
}

mxcp_dispatch_result_t mxcp_post_done(mxcp_dispatch_t *q, mxcp_cmd_token_t token, uint8_t err)
{
    mxcp_dispatch_item_t item = {0};
    if ((token == 0u) || (err == MXCP_PENDING)) {
        return MXCP_DISPATCH_INVALID;
    }
    item.kind = POST_DONE;
    item.payload.done.token = token;
    item.payload.done.err = err;
    return post(q, &item);
}

/* 返回 1 表示完成通知已过期，其余消息不计入 stale_done。 */
static uint8_t dispatch_one(const mxcp_dispatch_item_t *item)
{
    switch (item->kind) {
    case POST_CAN: {
        mxcp_can_frame_t frame;
        frame.id = item->payload.can.id;
        frame.data = item->payload.can.data;
        frame.len = item->payload.can.len;
        frame.is_fd = item->payload.can.is_fd;
        frame.is_extended = item->payload.can.is_extended;
        mxcp_can_rx_frame(&frame);
        break;
    }
    case POST_EVENT:
        mxcp_event(item->payload.channel);
        break;
    case POST_DONE:
        return (uint8_t)!mxcp_cmd_done_checked(item->payload.done.token, item->payload.done.err);
    }
    return 0u;
}

mxcp_dispatch_result_t mxcp_dispatch_run(mxcp_dispatch_t *q, uint16_t budget)
{
    uintptr_t saved;
    if (!ready(q)) {
        return MXCP_DISPATCH_INVALID;
    }
    saved = q->lock.enter(q->lock.context);
    if (q->running != 0u) {
        q->lock.leave(q->lock.context, saved);
        return MXCP_DISPATCH_BUSY;
    }
    q->running = 1u;
    if (budget > q->stats.depth) {
        budget = q->stats.depth;
    }
    while (budget != 0u) {
        /* 应答尚未发出时不能丢掉下一条 CAN 帧，也不能越过队头。 */
        if ((q->items[q->head].kind == POST_CAN) && (mxcp_can_tx_pending() != 0u)) {
            break;
        }
        /* 从共享槽复制到栈上。释放锁后生产者可以立即复用刚刚出队的槽。 */
        mxcp_dispatch_item_t item = q->items[q->head];
        uint8_t stale;
        q->head = (uint16_t)((q->head + 1u) % MXCP_DISPATCH_CAPACITY);
        q->stats.depth--;
        budget--;
        q->lock.leave(q->lock.context, saved);
        stale = dispatch_one(&item);
        saved = q->lock.enter(q->lock.context);
        if (stale != 0u) {
            mxcp_count(&q->stats.stale_done);
        }
    }
    q->lock.leave(q->lock.context, saved);
    mxcp_main_function();
    saved = q->lock.enter(q->lock.context);
    q->running = 0u;
    q->lock.leave(q->lock.context, saved);
    return MXCP_DISPATCH_OK;
}

mxcp_dispatch_result_t mxcp_dispatch_stats(mxcp_dispatch_t *q, mxcp_dispatch_stats_t *out)
{
    uintptr_t saved;
    if (!ready(q) || (out == NULL)) {
        return MXCP_DISPATCH_INVALID;
    }
    saved = q->lock.enter(q->lock.context);
    *out = q->stats;
    q->lock.leave(q->lock.context, saved);
    return MXCP_DISPATCH_OK;
}
#endif /* MXCP_ENABLE_DISPATCH */
