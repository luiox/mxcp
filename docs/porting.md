# MCU 移植指南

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

任务以 `cctc --iso=99` 编译库源码，再用 `artc` 生成静态库。ADS 工程也可直接添加 `src/*.c`，配置 `include/`、`port/` 和 `MXCP_PORT_AURIX_TC3XX`。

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
- CAN FD 的长度超过 8 字节时自动补到下一个合法的物理帧长度，`pad_to_8` 控制短帧。驱动发送回调返回前须接收帧或复制到自己的发送缓冲区，为响应和事件保留可用发送空间。DAQ 遇到忙时使用协议栈已有的可裁剪队列。
- 应用在 `mxcp_callbacks_t` 中实现内存、校验、授权与 Flash 服务。通过 `read`、`write` 按地址扩展和长度检查项目允许访问的完整区间。`MXCP_DIRECT_MEMORY_ACCESS` 仍保留原库默认值，回调为空时可直接解引用协议地址。依靠回调限制地址范围的板级工程可设 `MXCP_DIRECT_MEMORY_ACCESS=0`。

## 裸机和 RTOS

协议栈每个固件镜像有一个会话实例。裸机中，CAN 中断可把帧复制到队列，由主循环处理。RTOS 中可把 RX、DAQ 事件和异步完成消息投递到协议任务。长耗时 Flash 操作用应用回调安排，完成信息送回协议上下文后调用 `mxcp_cmd_done()`。

| 接口 | 时机 |
| --- | --- |
| `mxcp_can_init()` | 初始化驱动和回调之后，开启 RX 之前 |
| `mxcp_can_rx_frame()` | 协议上下文从驱动队列取出一帧数据后 |
| `mxcp_event()` | 在协议上下文处理已触发的事件通道 |
| `mxcp_main_function()` | 周期调用，用于发送排队的 DAQ |
| `mxcp_cmd_done()` | 对异步命令报告一次完成结果 |

使用项目配置头定义 `mxcp_critical_t`、`MXCP_CRITICAL_ENTER(state)` 和 `MXCP_CRITICAL_LEAVE(state)` 可覆盖自带移植层。退出临界区时恢复原来的中断或调度状态。自带 TC3xx 和 Cortex‑R5 临界区保护当前核上的局部操作。涉及多核或 ISR 与任务并发的部署应由同一协议任务串行化，或由板层保证对协议状态的互斥访问。
