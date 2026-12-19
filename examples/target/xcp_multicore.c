/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 与 xcp_integration.c 二选一。协议任务先配置 mxcp_can_init()，再初始化共享队列。
 * 板层负责共享内存段、核间锁、任务唤醒和存储作业队列，见 docs/multicore.md。
 */
#include "mxcp/mxcp_dispatch.h"

#if MXCP_ENABLE_DISPATCH

static mxcp_dispatch_t inbox;

/* 存储任务按值接收编号和请求位。仅当作业已入队时返回 MXCP_OK。 */
extern uint8_t Board_QueueStore(mxcp_cmd_token_t token, uint8_t request);

/* 注册到 mxcp_callbacks_t.on_request。提交失败时不能让主站等待。 */
uint8_t MultiXcp_Request(uint8_t request)
{
    mxcp_cmd_token_t token = mxcp_cmd_token();
    uint8_t err;
    if (token == 0u) {
        return MXCP_ERR_GENERIC;
    }
    err = Board_QueueStore(token, request);
    return (err == MXCP_OK) ? MXCP_PENDING : err;
}

/* 只有初始化成功且共享数据对所有核可见后，才开启接收和事件源。 */
mxcp_dispatch_result_t MultiXcp_Init(const mxcp_dispatch_lock_t *lock)
{
    return mxcp_dispatch_init(&inbox, lock);
}

/* 接收任务先按通信矩阵过滤。FULL 时不能释放仍需重试的驱动帧。 */
mxcp_dispatch_result_t MultiXcp_Rx(const mxcp_can_frame_t *frame)
{
    return mxcp_post_can(&inbox, frame);
}

/* 只适用于允许延迟到协议任务采样的事件。 */
mxcp_dispatch_result_t MultiXcp_Event(uint16_t channel)
{
    return mxcp_post_event(&inbox, channel);
}

/* 存储任务保留作业至 OK。FULL 时下次只重投结果，不重复写入。 */
mxcp_dispatch_result_t MultiXcp_StoreDone(mxcp_cmd_token_t token, uint8_t result)
{
    return mxcp_post_done(&inbox, token, result);
}

/* 唯一协议任务周期调用。预算需依据板端实测调整。 */
mxcp_dispatch_result_t MultiXcp_Task(void)
{
    return mxcp_dispatch_run(&inbox, 8u);
}
#endif /* MXCP_ENABLE_DISPATCH */
