# mxcp

mxcp 是用于 MCU 固件的 ASAM MCD‑1 XCP 从站协议栈。库源码兼容 ISO C99，使用静态存储，可按需裁剪。经典 CAN 是例程的默认传输，CAN FD 可用。协议层通过应用回调访问标定区域、采样时钟和 Flash，可接入裸机主循环或 RTOS 任务。[ASAM MCD‑1 XCP](https://www.asam.net/standards/detail/mcd-1-xcp/)

| 功能 | 当前实现 |
| --- | --- |
| 会话与标定 | 连接、状态、同步、标识、MTA 读写、校验和、标定分页和 Seed & Key |
| 测量与激励 | 动态 DAQ、时间戳、事件分频、STIM 和 DAQ 发送队列 |
| 刷写 | 应用回调负责 Flash 操作，支持主机块模式和异步命令完成通知 |
| CAN | 经典 CAN、CAN FD、可选广播发现、DAQ CAN ID 查询和配置 |
| 多核接入 | 可选静态队列，多个核投递 CAN 帧、事件和异步结果，一个任务执行协议 |

[协议实现与联调](docs/protocol.md) 用 `host_demo` 的实际报文说明连接、标定、动态测量和异步刷写。[移植指南](docs/porting.md) 说明源码接入、工具链配置、驱动约定和板端排查方法。[多核接入与量产验证](docs/multicore.md) 说明跨核锁、采样时刻、队列满时的处理和上板验收条件。

## 从原目录迁移

源码和头文件已合并到 `src/mxcp/`。直接集成时编译 `src/mxcp/*.c`，将头文件搜索路径从 `include/` 改为 `src/`，保留 `port/`。应用仍使用 `#include <mxcp/mxcp_can.h>` 或 `#include <mxcp/mxcp.h>`。通过 xmake 的 `add_deps("mxcp")` 引用库时，路径和配置宏由目标传递。

**内存访问默认值变更：** `MXCP_DIRECT_MEMORY_ACCESS` 从 `1` 改为 `0`。原先依靠空回调直接访问 MCU 地址的工程需要实现 `read_mem`、`write_mem`；确实需要旧行为时才显式设为 `1`。已有回调优先于此开关。

## 主机构建与测试

在仓库目录运行以下命令。`-P .` 明确选中当前仓库。MSVC 通过 `/std:c11` 使用现代 C 前端，Arm GCC 使用严格 C99 模式。

```powershell
xmake f -P . -c -p windows -a x64 --toolchain=msvc -m debug
xmake test -P .
xmake build -P . host_demo
xmake run -P . host_demo
```

`xmake test` 运行六组协议测试（默认、大端、主机块模式、最小配置、模拟临界区和受限配置）及一组多线程压测。`mxcp_limits` 将单次上传限制为 32 字节，关闭 DAQ 发送队列、STIM 暂存和 PID 丢帧位，调度队列容量为 3。`stress_dispatch` 使用 C++17 标准线程，库和目标板示例不依赖 C++。将 `-m debug` 换为 `-m release` 可验证优化构建。

`host_demo` 只使用模拟 CAN 和 Flash。成功时末行是 `0 处不符合预期`。可先对照 [CONNECT 与 GET_STATUS 报文](docs/protocol.md#建立会话与识别报文)，再查看 [DAQ 分配与采样](docs/protocol.md#动态-daq从分配到收到第一帧)。

## 交叉构建

| MCU / 工具链 | 构建方式 | 当前验证 |
| --- | --- | --- |
| 芯驰 E31xx / Arm GNU GCC | `xmake` 的 `cross` 工具链，选择 `cortex_r5` 移植层 | Cortex‑R5 库和集成示例交叉编译 |
| AURIX TC3xx / TASKING | `xmake tasking` | 提供构建入口，待用目标工具链验证此版 |
| AURIX TC3xx / ADS | ADS 自带 TASKING 使用 `xmake tasking`，TriCore GCC 使用 `cross` | 提供构建方式，待用目标工具链验证此版 |
| AURIX TC3xx / HighTec | GCC 或 LLVM 使用 `cross` | 提供临界区实现及构建方式，待用目标工具链验证此版 |
| 其他 Arm MCU / Arm GNU GCC | 使用项目对应的 Arm CPU 和 ABI 参数 | Cortex‑M4 通用移植层交叉编译 |

目标板时序、驱动、Flash 和主站互操作须在板端验证。

## 裁剪与集成

配置默认值集中在 [`src/mxcp/mxcp_cfg.h`](src/mxcp/mxcp_cfg.h)。通过编译宏裁剪 PAG、DAQ、STIM、PGM、校验和、Seed & Key、异步命令等功能。将 `MXCP_USER_CONFIG` 指向项目配置头，让库、板级适配和应用使用相同的配置。`mxcp_min` 展示了精简构建。

目标工程实现 [`examples/common/board.h`](examples/common/board.h) 的板级接口，并根据需要填写 `mxcp_callbacks_t`。直接接口只允许在同一协议上下文串行调用。多核工程可参考 [xcp_multicore.c](examples/target/xcp_multicore.c)，由板层提供跨核锁。A2L 的 CAN ID、事件、时间戳和地址映射应与固件配置一致。

## 许可

[Apache License 2.0](LICENSE)
