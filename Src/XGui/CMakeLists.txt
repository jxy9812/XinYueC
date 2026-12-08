# ==================== XGui（GUI 框架模块）====================
# Library/ 同款模块写法：本目录自 Src/XGui 拆出（2026-10-31，自成静态库
# XinYueGui；2026-11-01 回迁 Src/ 与 XCore 平级——模块边界不变，仍独立
# 目标，Src 主库 glob 已按 .*/Src/XGui/.* 剔除防双列）；文件搜集主库同款
# file(GLOB_RECURSE)——新增/删除源文件后须触发重新配置（改动本文件即可）。
# [2026-11-16 触发重新配置] Graphics/XGraphicsScene.c/.h 新增（§B17/W2-b
# 场景层，对标 Qt 6.8 QGraphicsScene 最小闭环）。QtAlign 侧
# XGraphicsSceneAlignTest.c 的自动收编：编进主程序的本体是
# Test/CMakeLists.txt:44 的 TEST_FILE 递归 glob（无 CONFIGURE_DEPENDS，
# 靠 re-configure 重扫）；Test/CMakeLists.txt:206-209 的 XQ_ALIGN_FILE
# （QtAlign 目录专用、带 CONFIGURE_DEPENDS）监听该目录变动触发
# re-configure，并在 XGUI_ON=0 时从 TEST_FILE 剔除防双列——新增用例
# 文件无需手改 Test 清单（机制经本轮构建+实跑证实）。本文件仅作
# 触发重配置的锚点（Src/XGui 的 GLOB_RECURSE 无 CONFIGURE_DEPENDS）。
# [2026-11-16 触发重新配置·W2-a 追加] Text/XTextCursor.c/.h 新增
# （§B16/W2-a 可编辑光标，对标 Qt 6.8 QTextCursor 有界子集；文档级编辑
# API 落 Widget/XTextDocument.c/.h 尾部追加段）。
# [2026-11-16 触发重新配置·W3-b 追加] Text/XTextDocumentLayout.c/.h 新增
# （§B16/W3-b 打印分页布局器，对标 Qt 6.8 QAbstractTextDocumentLayout +
# QTextDocument::print 的分页子集；行引擎复用 W1 XTextLayout）。
# [2026-11-16 触发重新配置·W3-c 追加] Graphics/XGraphicsView.c/.h 新增
# （§B17/W3-c 场景视图，对标 Qt 6.8 QGraphicsView 最小闭环；QtAlign 侧
# XGraphicsViewAlignTest.c 经 TEST_FILE/XQ_ALIGN_FILE 两个 glob 自动收编，
# 机制同上方 W2-b 注）。
# [2026-11-16 触发重新配置·W3-a 追加] Text/XMarkdownParser.c/.h 新增
# （§B16/W3-a Markdown 解析落文档，对标 Qt 6.8 QTextMarkdownImporter；
# 消费方 XTextEdit_setMarkdown 真解析接线 + Test/QtAlign/
# XMarkdownAlignTest.c 自动收编——机制同上方 W2-b 注）。
# [2026-11-24 触发重新配置·GAP-06] Widget/XStandardItemModel.c/.h 新增
# （XAbstractItemModel::sort 基类/标准模型拆分：基类 sort 虚槽改空实现
# ——Qt 口径 qabstractitemmodel.cpp:2471-2476 "does nothing"——排序本体
# （稳定交换 + GAP-05 逐角色条目跟随 + VerticalSortHint 布局信号）落
# 标准模型 XStandardItemModel（覆写 EXAbstractItemModel_Sort）；配套新增
# Widget/XAbstractItemModel_Protected.h（基类内部工具跨 TU 导出，无新
# 目标）。回归锁 XAbstractItemModel.sortBaseNoopStandardItemSorts；
# 视图/补全/选择/逐角色四个既有用例族的模型换挂标准模型保行为。
#
# 头文件目录在本文件内自采（FIND_INCLUDE_DIR 宏由根
# include(CMake_Config.cmake) 定义，add_subdirectory 前已全局可用；
# add_subdirectory 于根平台依赖块（X11/DBus/fontconfig 的
# add_compile_definitions）之后执行，XINYUE_C_HAS_X11 等定义对本目标生效）。
#
# 依赖方向（已验证）：XGui → XCore/XContainer/Drive 平台（均在主库
# XinYueCS）+ freetype；反向无非 GUI 代码引用 XGui 符号。链接链：
# 消费目标 → XinYueGui → XinYueCS（根 CMakeLists 里
# target_link_libraries(XinYueCS PUBLIC XinYueGui) 声明传递，消费者零改动）。
#
# 嵌入式（F407 等 -DXGUI_ON=0）不建本库：XGui 各 .c 按 XGUI_ON 整体编译
# 为空，独立成库只会多一个空目标；消费目标已按 NOT XINYUE_EMBEDDED 守卫。

# ---- 头文件目录自动采集（本模块自管）----
FIND_INCLUDE_DIR(XGUI_INCLUDE_DIRS ".")

# ---- 头目录导出清单（模块自持，单一真值源）----
# 本模块的导出清单由 XGuiHeaders.cmake 定义，根 CMakeLists.txt 在
# add_subdirectory(Drive) 之前 include 它并落地到根作用域（快照语义要求
# 早于 Drive/Library/* 目标注册）。本文件内再 include 一次，使模块自身
# 的 target_include_directories 与根共用同一份清单，不两处各写一份路径。
include(XGuiHeaders.cmake)

file(GLOB_RECURSE XGUI_FILE "${CMAKE_CURRENT_LIST_DIR}/*.c")

if(NOT XINYUE_EMBEDDED)
    add_library(XinYueGui STATIC ${XGUI_FILE})
    set_target_properties(XinYueGui PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # 模块自身目录（XGuiConfig.h 等裸名 include）+ 上级 Src 根（CXinYueConfig.h
    # 的 #include "XGui/XGuiConfig.h" 相对路径口径；XGui 居 Src/ 后 /.. 恰为
    # Src 根，"XGui/..." 前缀包含同口径覆盖）。
    target_include_directories(XinYueGui PUBLIC
        ${XGUI_HEADER_EXPORT_DIRS}
        ${CMAKE_CURRENT_LIST_DIR}/..
        ${XGUI_INCLUDE_DIRS})

    # zlib（拆分补线 2026-11-01）：XImageCodecPng/Svg 与 XGuiRemoteCodec 的
    # TU 直接 #include "zlib.h"——拆库前这些 TU 在主库 XinYueCS 里，经主库
    # PRIVATE zlib 链接的使用需求拿头路径；独立成库后必须自带该使用需求。
    # PUBLIC：装出/消费端链接行本就显式列 zlib（重复列出无害）。
    target_link_libraries(XinYueGui PUBLIC zlib)

    # ---- XGuiRemote 编解码 NEON 加速（perf9 路4，2026-10-05） ----
    # [2026-11-01 随模块化拆分自根迁入] set_source_files_properties 是目录
    # 作用域的：本文件由 XinYueGui（本目录创建）编译，属性必须落在目标定义
    # 目录——留在根 CMakeLists 会指向失效的 Src/XGui 路径且对本目标不生效
    # （搬库时的坑，迁此收口）。仅对 XGuiRemoteCodec.c 追加 -mfpu=neon
    # （ARM 交叉目标默认开；-DXGUI_REMOTE_NEON=0 显式关回，option 在根）。
    # ABI 恒 softfp 不变；仅 ARM32 加此参（aarch64 NEON 为标配且 gcc 拒绝
    # -mfpu，RK3568 实测）。
    if(XGUI_REMOTE_NEON AND CMAKE_C_COMPILER_ID STREQUAL "GNU"
            AND CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
        set_source_files_properties(
            "${CMAKE_CURRENT_LIST_DIR}/Remote/XGuiRemoteCodec.c"
            PROPERTIES COMPILE_OPTIONS "-mfpu=neon")
    endif()
endif()

# [历史 2026-10-31 → 2026-11-01 移除抬升 → 2026-11-01 改为「模块自持导出
# 清单 + 根提前落地」] 原将模块头目录抬回父作用域（INCLUDE_XGUI_AFTER_LIST），
# 设计假设"目录属性生成期解析，根随后 include_directories 对先注册的 Library
# 目标同样生效"——实测为误：目录级 INCLUDE_DIRECTORIES 是 add_subdirectory
# 时刻的快照，先注册者拿不到后落的根清单（Src 曾因快照语义 C1083 实证）。
# 现 XGui 头目录的传递主体仍走链接图（XinYueCS PUBLIC XGuiLayer → 本库
# PUBLIC 头目录），"XGui/XGuiConfig.h" 反向包含链走上级 Src 根（XCore 模块
# 抬升），本模块不再向父作用域抬升整份头目录清单。
#
# 但「不抬升」不能覆盖全局强制包含链上的一处硬依赖：裸名 "XGuiConfig.h"
# （XImageCodec_config.h:44）的解析点在本模块目录内，而走该链的
# Drive/Library/* 目标（zlib TU 等）既不链接 XinYueGui、又先于本模块注册，
# 拿不到本模块的 PUBLIC 头目录 —— 表现为 Library/zlib 三个 TU 编译期
# "fatal error: XGuiConfig.h: 没有那个文件或目录"（纯净上游树 768e3de3
# 实测复现，与本地改动无关）。
# 收口口径：**模块自持导出清单**（XGuiHeaders.cmake，单一真值源），根在
# add_subdirectory(Drive) 之前 include 并落地（早于 Drive/Library/* 注册，
# 满足快照语义）。落地的只有模块根目录（XGuiConfig.h / XAlignment.h 两
# 个顶层头），叶子目录仍由本模块 PUBLIC 接口传给消费目标，不全局扩散。
# 详见 Src/XGui/XGuiHeaders.cmake 头注。
# [2026-11-23 触发重新配置·对齐施工] 新增 XPlatformMenu/Bar、XGraphicsWidget/ProxyWidget、XWindowContainer、XAbstractUndoItem（如落盘）——重扫 GLOB_RECURSE。
# [2026-11-23 触发重新配置] XAbstractUndoItem.c 新增（命令式撤销项）
# [2026-11-24 触发重新配置·工厂族] Widget/XItemEditorFactory.c/.h 新增
# （QItemEditorFactory 家族：XItemEditorCreatorBase 抽象基类 +
#  XItemEditorCreator 函数指针具体子类 + XItemEditorFactory 虚槽工厂 +
#  XDefaultItemEditorFactory 缺省映射；XItemDelegate 真消费）
# [2026-11-24 触发重新配置·停靠 GAP-08] Widget/XDockAreaLayout.c/.h 新增
# （停靠区布局内核：QDockAreaLayout 的 C 等价物——XDockAreaItem 树
# （普通叶/组叶/嵌套 CELL）+ xdl_fit 单实现（含探针只读模式）+
# xdl_separatorRectAt/xdl_findDockPath/xdl_split/xdl_removeDock/
# xdl_appendDock/xdl_reconcile；内部头仅 XMainWindow.c 与 QtAlign 回归
# 白盒驱动包含。回归锁 XMainWindowAlignTest.
# isSeparatorTabbedAreaEmptyNestedSeparatorHit。）
