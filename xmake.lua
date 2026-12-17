-- SPDX-License-Identifier: Apache-2.0
-- Copyright 2026 luiox

set_project("mxcp")
set_version("0.1.0")
set_languages("c11")
set_warnings("all", "extra")
add_rules("mode.debug", "mode.release")
-- 源文件是 UTF-8，MSVC 默认按系统代码页读，中文注释在别的代码页下会报警告
if is_plat("windows") then
    add_cflags("/utf-8")
end

-- 配置项。xmake 只接受声明过的选项，读取放在 target 的 on_load 里
option("mxcp_port")
    set_default("")
    set_showmenu(true)
    set_description("临界区移植层，取 aurix_tc3xx 或 cortex_r5，留空用不做保护的默认实现")

-- 生成一个协议栈静态库目标，defines 是改配置用的编译宏。
-- 头文件目录和配置宏都对依赖这个库的目标公开，保证两边看到的配置一致。
-- 配置时加 --mxcp_port=aurix_tc3xx 或 cortex_r5 选临界区的移植层，见 port/mxcp_port.h
function mxcp_library(name, defines)
    target(name)
        set_kind("static")
        set_group("lib")
        add_files("src/**.c")
        add_headerfiles("include/(mxcp/**.h)", "port/(**.h)")
        add_includedirs("include", "port", {public = true})
        if defines and #defines > 0 then
            add_defines(defines, {public = true})
        end
        on_load(function (target)
            local port = get_config("mxcp_port")
            if port and #port > 0 then
                target:add("defines", "MXCP_PORT_" .. port:upper(), {public = true})
            end
        end)
end

-- 默认配置：CAN 优先，测量、激励、标定页、刷写全开
mxcp_library("mxcp", nil)
-- 报文多字节整数用大端
mxcp_library("mxcp_be", {"MXCP_WIRE_BIG_ENDIAN=1"})
-- 主机块模式
mxcp_library("mxcp_block", {"MXCP_ENABLE_MASTER_BLOCK_MODE=1"})
-- 只留存储器访问和种子密钥，其余功能全部去掉
mxcp_library("mxcp_min", {"MXCP_ENABLE_DAQ=0", "MXCP_ENABLE_STIM=0", "MXCP_ENABLE_PAG=0", "MXCP_ENABLE_PGM=0", "MXCP_ENABLE_CHECKSUM=0", "MXCP_ENABLE_USER_CMD=0", "MXCP_ENABLE_CMD_PENDING=0"})
-- 临界区用 tests 目录里模拟中断状态的实现，整个测试再跑一遍。配置头在 tests 目录里，这个目录要对库可见
mxcp_library("mxcp_port", {'MXCP_USER_CONFIG="sim_port.h"'})
target("mxcp_port")
    add_includedirs("tests", {public = true})

includes("tests")
includes("examples")
