# MCU 移植指南

## 先选择协议栈所在的固件镜像

默认只在一个核的一个镜像中集成 `mxcp`，所有直接接口都由同一个任务执行。其他核即使有独立固件，也无需编译本库。需要其他核的测量值时，经项目现有的核间通信在本核维护快照，避免传递跨镜像的函数指针。单核也可能有多个任务和中断，不能据此假定接口可重入。

E3119 首测按[单镜像板测计划](e3119.md)使用独立的只读配置，不要同时链接通用示例。下文是通用配置方法。

## 不使用 xmake 的工程

协议层、CAN 适配和头文件在同一目录。将 `src/mxcp/*.c` 加入工程，头文件搜索路径添加 `src/` 和 `port/`，不需要同时保留原来的 `include/`。对外入口是 `<mxcp/mxcp_can.h>`；只使用协议层时包含 `<mxcp/mxcp.h>`。不要在应用代码中引用 `mxcp_priv.h` 或访问全局内部状态。通过 `xmake install -P . -o build/install mxcp` 安装时，公共头文件仍位于安装目录的 `include/mxcp/`。

所有编译单元必须使用相同的配置。推荐定义 `MXCP_USER_CONFIG="project_xcp.h"` 并把该文件的父目录加入搜索路径。下面的配置适合先联调经典 CAN 测量，关闭激励和刷写，限制动态资源占用。修改后重新编译库、板级适配和应用。

```c
/* project_xcp.h */
#define MXCP_DIRECT_MEMORY_ACCESS 0
#define MXCP_ENABLE_STIM 0
#define MXCP_ENABLE_PGM 0
#define MXCP_DAQ_MAX_LISTS 4
#define MXCP_DAQ_MAX_ODTS 12
#define MXCP_DAQ_MAX_ENTRIES 32
#define MXCP_DAQ_FRAME_MAX 8
#define MXCP_DAQ_TX_QUEUE 4
```

`MXCP_DAQ_FRAME_MAX` 限制 DTO，不限制命令应答。若要收发 64 字节测量帧，设为 64 并在 CAN 配置中启用 `is_fd`。队列仅帧数据部分占 `MXCP_DAQ_TX_QUEUE × MXCP_DAQ_FRAME_MAX` 字节，此外还有索引、长度和列表号。开启 STIM 暂存后再增加 `MXCP_STIM_QUEUE × MXCP_DAQ_FRAME_MAX` 字节的帧数据。实际静态占用以目标编译器生成的链接映射为准。

## 最小 CAN 接入

下面的示例只提供一个只读测量窗口，不提供标定写入、持久化或 Flash 操作。驱动提供非阻塞的 `board_can_pop` 和 `board_can_send`。接收数据保持到 `mxcp_can_rx_frame()` 返回。发送回调必须在返回之前发送或复制整帧，不能只保存 `frame` 或 `frame->data` 指针。

```c
#include <mxcp/mxcp_can.h>
#include <string.h>

extern uint8_t board_can_send(const mxcp_can_frame_t *frame);
extern uint8_t board_can_pop(mxcp_can_frame_t *frame); /* 取到一帧返回 1，队列空返回 0 */
static uint8_t sample[4];  /* 应用按约定字节序更新 */

static uint8_t read_sample(mxcp_addr_t a, uint8_t *dst, uint32_t len)
{
    const uint32_t base = 0x10000u;
    if (a.ext != 0u || a.addr < base || len > sizeof(sample) ||
        a.addr - base > sizeof(sample) - len) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    memcpy(dst, sample + (a.addr - base), len);
    return MXCP_OK;
}

static const mxcp_callbacks_t callbacks = { .read_mem = read_sample };
static const mxcp_event_cfg_t events[] = {
    {1u, MXCP_TIME_UNIT_1MS, 0u, 1u, "1ms"}
};
static const mxcp_can_cfg_t config = {
    .xcp = { .callbacks = &callbacks, .events = events, .event_count = 1u },
    .master_id = 0x7E1u, .slave_id = 0x7E2u,
    .pad_to_8 = 1u, .pad_byte = 0xCCu, .can_send = board_can_send
};

void xcp_start(void) { mxcp_can_init(&config); }
void xcp_tick_1ms(void)
{
    mxcp_can_frame_t f;
    unsigned i;
    mxcp_can_flush_cto();
    /* 先判断能否接收再出队，避免发送忙时取走下一条命令。 */
    for (i = 0; i < 4 && !mxcp_can_tx_pending() && board_can_pop(&f); ++i) {
        mxcp_can_rx_frame(&f);
    }
    if (!mxcp_can_tx_pending()) {
        mxcp_main_function();
    }
    mxcp_event(0u);
}
```

配置对象、回调表、事件表、页地址和字符串在运行期必须有效。示例仅展示数据路径，不配置资源授权，不能直接用于生产。项目应按需求设置 `protected_resources` 并实现授权回调。完整的标定、刷写与板级接口见 [app_xcp.c](../examples/common/app_xcp.c)、[board.h](../examples/common/board.h) 和 [xcp_integration.c](../examples/target/xcp_integration.c)。

## Arm GCC 和 E31xx

设置 `ARM_GNU_SDK` 为含 `bin/arm-none-eabi-gcc` 的工具链目录。E31xx 使用 Cortex‑R5F。下面的命令以 Thumb 和软浮点 ABI 为例，接入已有固件时应使用与该固件一致的指令集、FPU 和 ABI 参数。[芯驰 E31 系列](https://www.semidrive.com/product/E31)

```powershell
xmake f -P . -c -p cross -a arm --toolchain=cross --sdk="$env:ARM_GNU_SDK" --cross=arm-none-eabi- '--cflags=-mcpu=cortex-r5 -mthumb -mfloat-abi=soft' --mxcp_port=cortex_r5 -m release
xmake build -P . -g lib
xmake build -P . xcp_integration
```

Cortex‑R5 临界区需要可修改 CPSR 屏蔽位的运行权限。在普通 RTOS 任务中可改用 RTOS 临界区。其他 Arm 核使用自身的临界区实现，例如 Cortex‑M4 由 SDK 或 RTOS 管理中断屏蔽。单执行上下文可令 `mxcp_port` 留空，并据目标设置 `--cflags`。固件工程提供启动代码、链接脚本及 C 库例程。

## AURIX TC3xx

### TASKING 和 ADS

将 `TRICORE_TASKING_BIN` 指向包含 `cctc` 和 `artc` 的目录。AURIX Development Studio 自带 TASKING 的安装可使用其 `ctc/bin`。`--cpu` 应与实际固件器件一致，`--cflags` 可覆盖项目的默认优化、EABI 和 `MXCP_*` 配置。[TASKING TriCore 用户指南](https://www.tasking.com/support/tricore/ctc_user_guide_v6.3r1.pdf) · [Infineon ADS 的 TASKING 工具链](https://community.infineon.com/t5/Knowledge-Base-Articles/How-to-Create-LST-files-with-TAKSING-Compiler/ta-p/451946)

```powershell
xmake tasking -P . --bindir="$env:TRICORE_TASKING_BIN" --cpu=tc39x --outdir=build/tc39x-tasking
```

任务以 `cctc --iso=99` 编译库源码，再用 `artc` 生成静态库。ADS 工程也可直接添加 `src/mxcp/*.c`，配置 `src/`、`port/` 和 `MXCP_PORT_AURIX_TC3XX`。

### ADS TriCore GCC 和 HighTec

GCC 的 `--cross` 应使用实际工具名的前缀。以下示例使用 `tricore-elf-`。如果 HighTec 安装中的工具叫 `tricore-gcc`，对应前缀为 `tricore-`。`TRICORE_CFLAGS` 取自目标固件工程。

```powershell
xmake f -P . -c -p cross -a tricore --toolchain=cross --sdk="$env:TRICORE_GCC_SDK" --cross=tricore-elf- "--cflags=$env:TRICORE_CFLAGS" --mxcp_port=aurix_tc3xx -m release
xmake build -P . -g lib
xmake build -P . xcp_integration
```

HighTec LLVM 可通过 xmake 的 `--cc` 和 `--ar` 指定目标工具。SDK 需提供该目标的标准 C 头文件。`TRICORE_CFLAGS` 使用 HighTec 项目的芯片、目标和 EABI 选项。库的临界区直接调用 TriCore 编译器内建或汇编，与旧版 `machine/intrinsics.h` 解耦。[HighTec LLVM 移植说明](https://docs.hightec-rt.com/llvm-migration-notes/chapter/chapter-toolchain.html) · [HighTec 在 ADS 中配置 LLVM](https://docs.hightec-rt.com/ads-with-hightec-toolchains/chapter/external-llvm.html)

```powershell
xmake f -P . -c -p cross -a tricore --toolchain=cross --sdk="$env:TRICORE_LLVM_SDK" "--cc=clang@$env:TRICORE_LLVM_SDK/bin/clang.exe" "--ar=ar@$env:TRICORE_LLVM_SDK/bin/llvm-ar.exe" "--cflags=$env:TRICORE_CFLAGS" --mxcp_port=aurix_tc3xx -m release
xmake build -P . -g lib
```

## 板级接口

- TC3xx 通过 MCMCAN 的 iLLD 或 MCAL 接收指定 CAN ID。E31xx 通过芯驰 SSDK 或 MCAL 配置 CAN 控制器。适配层解析 ID、IDE、FDF 和 DLC，把实际数据字节数交给 `mxcp_can_rx_frame()`。保留的 `mxcp_can_rx()` 使用配置中的 `is_extended`，已有调用可继续用于 IDE 一致的链路。
- 命令 ID 使用 `master_id`，回复和默认 DAQ ID 使用 `slave_id`，两者必需独立。经典 CAN 使用 `is_fd=0`。如需发现，分别设置 `broadcast_enabled`、`broadcast_id` 和硬件过滤器。广播 ID 与主从 ID 可独立选择 IDE，配置扩展广播 ID 时在编码中置 `MXCP_CAN_EXTENDED_ID`。
- CAN FD 的长度超过 8 字节时自动补到下一个合法的物理帧长度，`pad_to_8` 控制短帧。驱动发送回调返回前须接收帧或复制到自己的发送缓冲区，忙时必须明确返回未接收。CTO 和 DAQ 使用独立的[可裁剪重试队列](protocol.md#can-发现与路由)。

`MXCP_DIRECT_MEMORY_ACCESS=0` 时，缺失 `read_mem` 或 `write_mem` 的方向返回 `MXCP_ERR_ACCESS_DENIED`。这是相对旧默认值的行为变化。显式开启直访时，缺失回调且地址扩展为 0 的访问会直接使用协议地址，库不检查 MCU 地址是否映射、可写或对齐。优先使用限定区域的回调。

## 裸机和 RTOS

协议栈只有一个会话实例。直接接入时，下表各接口由同一主循环或协议任务串行调用，不允许从中断或回调重入。中断可将帧复制到驱动队列。

仅当多个执行上下文确实需要向同一份协议栈投递时，设置 `MXCP_ENABLE_DISPATCH=1`（xmake 使用 `--mxcp_dispatch=y`），包含 `<mxcp/mxcp_dispatch.h>`，按[多核接入指南](multicore.md)配置共享队列。协议任务调用 `mxcp_dispatch_run()`，其他上下文只投递消息。不要再从其他任务调用下表中的直接接口。

| 接口 | 时机 |
| --- | --- |
| `mxcp_can_init()` | 初始化驱动和回调之后，开启 RX 之前 |
| `mxcp_can_rx_frame()` | 先确认 `mxcp_can_tx_pending() == 0`，再从驱动队列取帧交给协议任务 |
| `mxcp_event()` | 在协议上下文处理已触发的事件通道 |
| `mxcp_advance_time(elapsed_ms)` | 按需启用[等待超时](protocol.md#可选的等待超时)，每周期在新帧和完成通知之前调用一次 |
| `mxcp_main_function()` | 周期调用，先重试 CTO，再重试 DAQ |
| `mxcp_cmd_done_checked(token, err)` | 按发起回调保存的命令编号报告最终结果 |

使用项目配置头定义 `mxcp_critical_t`、`MXCP_CRITICAL_ENTER(state)` 和 `MXCP_CRITICAL_LEAVE(state)` 可覆盖自带移植层。退出临界区时恢复原来的中断或调度状态。自带 TC3xx 和 Cortex‑R5 临界区保护当前核上的局部操作。这些宏不覆盖整个会话，也不能替代调度队列的跨核锁。

## 联调排查

先运行主机示例建立报文基线，再对比目标板的总线记录。A2L 中的命令和应答 ID、地址扩展、字节序、事件编号、时间戳单位和可用资源必须与固件一致。

| 现象 | 先检查 |
| --- | --- |
| `CONNECT` 没有应答 | `can_send` 是否有效，主从 ID 是否不同且在 IDE 允许范围内，FDF 是否匹配，传入的是字节数还是 DLC。还要检查 `event_count` 与事件表、`segment_count` 与段表是否配套，段数不能超过 `MXCP_PAG_MAX_SEGMENTS`。 |
| `FE 22`，长度超范围 | `UPLOAD` 正应答还占一个 PID，长度不能超过 `MAX_CTO - 1` 或 `MXCP_MAX_UPLOAD`。不要用 `MAX_DTO` 推算。 |
| `FE 24` 或 `FE 25` | 前者先检查内存回调、地址扩展和完整访问范围，后者检查 `GET_STATUS` 的资源锁。 |
| `FE 2A`，无法启动 DAQ | 检查事件下标、元素分配和每个 ODT 的总长度，首个 ODT 需要预留时间戳空间。 |
| 已启动但没有测量帧 | 检查是否真正调用 `mxcp_event()`、事件号和分频是否正确、DAQ CAN ID 是否被过滤、驱动忙时是否周期调用 `mxcp_main_function()`。 |
| 收到 `FD 05` 后不再应答 | 检查作业编号、`mxcp_cmd_done_checked()` 返回值和调度统计中的 `done_full`、`stale_done`，确认协议任务仍在运行。 |

自定义传输层调用 `mxcp_init()` 时，`transport` 必须有效，`max_cto` 至少为 8，不超过 255 且应能放入内部应答区。应答区大小是 `max(64, MXCP_MAX_UPLOAD + 1)`。`transport_cmd` 最多写 `max_cto - 1` 字节；`user_cmd` 使用收到的 `max_len`。协议层能拒绝超长的返回值，不能补救回调已经发生的越界写入。
