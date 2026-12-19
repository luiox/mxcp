-- SPDX-License-Identifier: Apache-2.0
-- Copyright 2026 luiox

set_project("mxcp")
set_version("0.1.0")
set_languages("c99")
set_warnings("all", "extra")
add_rules("mode.debug", "mode.release")
-- 源文件是 UTF-8，MSVC 默认按系统代码页读，中文注释在别的代码页下会报警告
if is_plat("windows") then
    -- cl 没有 /std:c99。启用它提供的现代 C 模式。
    set_languages("c11")
    add_cflags("/utf-8", {tools = {"cl", "clang_cl"}})
else
    add_cflags("-pedantic-errors", {tools = {"gcc", "clang"}, force = true})
end
if is_plat("cross") then
    add_cflags("-ffreestanding", {tools = {"gcc", "clang"}, force = true})
end

-- 配置项。xmake 只接受声明过的选项，读取放在 target 的 on_load 里
option("mxcp_port")
    set_default("")
    set_showmenu(true)
    set_description("临界区移植层，取 aurix_tc3xx 或 cortex_r5，留空用不做保护的默认实现")
option_end()

option("mxcp_dispatch")
    set_default(false)
    set_showmenu(true)
    set_description("编入可选的多生产者调度队列，默认由单一任务直接调用")
option_end()

-- 生成一个协议栈静态库目标，defines 是改配置用的编译宏。
-- 头文件目录和配置宏都对依赖这个库的目标公开，保证两边看到的配置一致。
-- 配置时加 --mxcp_port=aurix_tc3xx 或 cortex_r5 选临界区的移植层，见 port/mxcp_port.h
function mxcp_library(name, defines, dispatch)
    target(name)
        set_kind("static")
        set_group("lib")
        add_files("src/mxcp/*.c")
        if dispatch or (dispatch == nil and has_config("mxcp_dispatch")) then
            add_defines("MXCP_ENABLE_DISPATCH=1", {public = true})
        end
        add_headerfiles("src/(mxcp/mxcp.h)", "src/(mxcp/mxcp_can.h)", "src/(mxcp/mxcp_cfg.h)", "src/(mxcp/mxcp_dispatch.h)",
                        "src/(mxcp/mxcp_def.h)", "src/(mxcp/mxcp_types.h)", "port/(**.h)")
        add_includedirs("src", "port", {public = true})
        if defines and #defines > 0 then
            add_defines(defines, {public = true})
        end
        on_load(function (target)
            local port = get_config("mxcp_port")
            if port and #port > 0 then
                assert(port == "aurix_tc3xx" or port == "cortex_r5", "Unknown mxcp_port: " .. port)
                target:add("defines", "MXCP_PORT_" .. port:upper(), {public = true})
            end
        end)
    target_end()
end

-- 默认配置：CAN 优先，测量、激励、标定页、刷写全开
mxcp_library("mxcp", nil)
-- 报文多字节整数用大端
mxcp_library("mxcp_be", {"MXCP_WIRE_BIG_ENDIAN=1"})
-- 主机块模式
mxcp_library("mxcp_block", {"MXCP_ENABLE_MASTER_BLOCK_MODE=1"})
-- 只留存储器访问和种子密钥，其余功能全部去掉
mxcp_library("mxcp_min", {"MXCP_ENABLE_DAQ=0", "MXCP_ENABLE_STIM=0", "MXCP_ENABLE_PAG=0", "MXCP_ENABLE_PGM=0", "MXCP_ENABLE_CHECKSUM=0", "MXCP_ENABLE_USER_CMD=0", "MXCP_ENABLE_CMD_PENDING=0"})
-- E3119 首轮板测独立构建，不依赖默认库，也不继承可选调度器。
mxcp_library("e3119_xcp", {'MXCP_USER_CONFIG="e3119_config.h"'}, false)
target("e3119_xcp")
    set_group("examples")
    set_default(false)
    add_files("examples/e3119/e3119_xcp.c")
    add_includedirs("examples/e3119", {public = true})
    add_headerfiles("examples/e3119/(e3119_config.h)", "examples/e3119/(e3119_xcp.h)")
target_end()

if not is_plat("cross") then
    -- 单独验证可选调度器，不改变默认库的编译配置。
    mxcp_library("mxcp_queued", {"MXCP_CMD_TIMEOUT_MS=50"}, true)
    -- 小上传缓冲区、无发送队列、无 PID 丢帧位，核对裁剪后的行为和能力应答。
    mxcp_library("mxcp_limits", {"MXCP_MAX_UPLOAD=32", "MXCP_CAN_CTO_QUEUE=0", "MXCP_DAQ_TX_QUEUE=0", "MXCP_DAQ_OVERLOAD_PID=0", "MXCP_STIM_QUEUE=0", "MXCP_ENABLE_DAQ_PID_OFF=0",
                                "MXCP_ENABLE_MASTER_BLOCK_MODE=1", "MXCP_BLOCK_MAX_BS=32", "MXCP_BLOCK_TIMEOUT_MS=10", "MXCP_CMD_TIMEOUT_MS=50", "MXCP_DISPATCH_CAPACITY=3"}, true)
    -- 临界区用 tests 目录里的模拟中断状态实现。
    mxcp_library("mxcp_port", {'MXCP_USER_CONFIG="sim_port.h"'})
    target("mxcp_port")
        add_includedirs("tests", {public = true})
    target_end()
    includes("tests")
end

includes("examples")

task("tasking")
    set_category("plugin")
    set_menu {
        usage = "xmake tasking --bindir=DIR --cpu=CPU",
        description = "Build the TC3xx static library with TASKING or the ADS-bundled TASKING toolchain",
        options = {
            {nil, "bindir", "kv", nil, "Directory containing cctc and artc"},
            {nil, "cpu", "kv", nil, "Target device accepted by cctc --cpu"},
            {nil, "cflags", "kv", "", "Additional compiler flags and MXCP configuration macros"},
            {nil, "outdir", "kv", "build/tasking", "Output directory"}
        }
    }
    on_run(function ()
        import("core.base.option")
        local bindir = option.get("bindir")
        local cpu = option.get("cpu")
        assert(bindir and cpu, "Specify --bindir and --cpu")
        local executable_suffix = is_host("windows") and ".exe" or ""
        local compiler = path.absolute(path.join(bindir, "cctc" .. executable_suffix))
        local archiver = path.absolute(path.join(bindir, "artc" .. executable_suffix))
        assert(os.isfile(compiler) and os.isfile(archiver), "cctc and artc must exist in --bindir")
        local outdir = path.absolute(option.get("outdir"))
        local flags = os.argv(option.get("cflags"))
        os.mkdir(outdir)
        local archive = path.join(outdir, "libmxcp.a")
        local objects = {}
        for _, source in ipairs(os.files("src/mxcp/*.c")) do
            local object = path.join(outdir, path.basename(source) .. ".o")
            local args = {"--iso=99", "--cpu=" .. cpu, "-DMXCP_PORT_AURIX_TC3XX", "-Isrc", "-Iport", "-c", "-o", object, source}
            os.vrunv(compiler, table.join(args, flags))
            table.insert(objects, object)
        end
        os.vrunv(archiver, table.join({"-r", "-n", archive}, objects))
        print(archive)
    end)
task_end()
