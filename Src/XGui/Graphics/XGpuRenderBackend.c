/******************************************************************************
 * @file       XGpuRenderBackend.c
 * @brief      XGui GPU 渲染后端通用层（可插拔驱动工厂 + 字形图集管理）。
 * @details    对齐 Qt QRhi 后端模式：本文件只做与图形 API 无关的通用
 *             逻辑——公共 API 形状、全局会话管理（请求探测/窗口会话/
 *             降级与上屏标志）、字形图集的装箱/键查找/统计，并把绘制
 *             原语转调给 `XGpuRenderDriver_procs` 返回的驱动操作表。
 *             具体图形 API（OpenGL/Vulkan）在各自的驱动实现文件中，
 *             系统头文件只允许出现在驱动实现内。驱动不可用时由
 *             XPainter 转回软件光栅，保证行为不变。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XSystem.h"

#include "XAlgorithm.h"
#include "XGpuRenderBackend.h"
#include "XGpuRenderDriver.h"

#if XPLATFORMINTEGRATION_ON && XGPU_ON

#include "XImage.h"
#include "XMemory.h"
#include "XDateTime.h"
#include "XThread.h"
#include "XVector.h"
#include "XMap.h"
#include "XPair.h"
#include "XWindow.h" /* XWindow_winId：条目陈旧校验（同层 XBackingStore.h 先例）。 */
#include "XPrintf.h"
#include <limits.h>

/* ==================== 帧级诊断埋点（XGPU_PROF=1 启用） ==================== */
/* 直通重构量化工具：按 5s 窗口聚合 readback/drawImage/present 次数与
   均耗，并按原语类（fillRect/solidQuad/glyphQuad）聚合「backend 包装
   层」CPU 侧差分耗时（验证/证伪逐原语提交成本假设；批内合并的
   glUniform/glDrawArrays 发生在驱动侧帧末冲批，不计入此类），另一次性
   打印实际驱动类型。远端 RX 6800 XT 与本机同口径。 */

/** @brief XGPU_PROF 环境开关（进程内缓存）。 */
/* 诊断闸文件级缓存（2026-11-23，同 XPainter.c 口径）：这些闸在
   drawSolidQuad/drawImage/fillRect 等后端包装内**每原语**调用，
   原实现是函数调用 + 函数内静态判定；改为文件级 int 后热路径只剩
   load+test，慢路径（首读）out-of-line。 */
static int g_xgpuProfOn = -1;   /* XGPU_PROF */
static int g_xgpuSyncOn = -1;   /* XGUI_GPU_SYNC（后端侧 "0"=关） */

static bool xgpuProfReadSlow(void)
{
    const char* value = XSystem_environment("XGPU_PROF");
    return value && *value;
}

static __inline bool xgpu_prof_requested(void)
{
    if (g_xgpuProfOn < 0)
        g_xgpuProfOn = xgpuProfReadSlow() ? 1 : 0;
    return g_xgpuProfOn != 0;
}

/**
 * @brief XGUI_GPU_SYNC 环境开关（与 XPainter 侧同口径："0"=关）。
 * @note  此前后端三处钩子只查非空，"0" 被判为开——与 painter 侧
 *        painterGpuSyncRequested 的 "0"=关 语义相反（2026-09-24 复核
 *        确认高危：设 0 反而每原语整帧上传+读回）。统一为 "0"=关。
 */
static bool xgpuSyncReadSlow(void)
{
    const char* value = XSystem_environment("XGUI_GPU_SYNC");
    return value && *value && !(value[0] == '0' && value[1] == 0);
}

static __inline bool xgpu_sync_requested(void)
{
    int on = g_xgpuSyncOn;
    if (on < 0)
    {
        on = xgpuSyncReadSlow() ? 1 : 0;
        g_xgpuSyncOn = on;
    }
    return on != 0;
}

/** @brief 逐段计数器（µs 累计 + 次数）。 */
static struct XGpuProf
{
    uint64_t m_readbackUs;   /**< readback 累计耗时。 */
    uint32_t m_readbackCount; /**< readback 次数（批量后应≈帧数）。 */
    uint64_t m_drawImageUs;  /**< drawImage 累计耗时。 */
    uint32_t m_drawImageCount; /**< drawImage 次数（含原语与批量提交）。 */
    uint32_t m_fillRectCount; /**< fillRect 原语次数（逐行填充诊断）。 */
    uint32_t m_solidQuadCount; /**< solidQuad 原语次数（虚线段诊断）。 */
    uint64_t m_fillRectUs;   /**< fillRect 包装层累计耗时（验证/证伪
                                  「逐原语提交成本」假设：backend 校验层
                                  +proc 间接的 CPU 侧开销，含批入口）。 */
    uint64_t m_solidQuadUs;  /**< solidQuad 包装层累计耗时（同上口径）。 */
    uint64_t m_glyphQuadUs;  /**< glyphQuad（图集绘制路径）包装层累计
                                  耗时（同上口径；图集上传/回退路径
                                  不计入，避免口径混叠）。 */
    uint32_t m_glyphQuadCount; /**< glyphQuad 次数（图集绘制路径）。 */
    uint64_t m_presentUs;    /**< presentToWindow 累计耗时。 */
    uint32_t m_presentCount; /**< present 次数。 */
    uint32_t m_frameCount;   /**< beginFrame 次数。 */
    uint64_t m_windowStartUs; /**< 窗口起点（5s 聚合）。 */
    bool m_driverPrinted;    /**< 驱动类型已打印。 */
} g_xgpuProf;

/** @brief 当前 µs 时钟（单调毫秒源换算；时长/去伪测量走
 *         XDateTime_currentMSecsSinceEpoch，不受对时/跳变影响）。 */
static uint64_t xgpu_prof_now_us(void)
{
    return (uint64_t)XDateTime_currentMSecsSinceEpoch() * 1000u;
}

/** @brief 输出当前聚合窗口并清零（5s 定时与进程退出共用）。 */
static void xgpu_prof_emit(uint64_t now)
{
    double secs = (double)(now - g_xgpuProf.m_windowStartUs) / 1e6;
    XPrintf(
            "[xgpu-prof] %.1fs frames=%u readback=%u (%.3fms/次) "
            "drawImage=%u (%.3fms/次) fillRect=%u (%.4fms/次) "
            "solidQuad=%u (%.4fms/次) glyphQuad=%u (%.4fms/次) "
            "present=%u (%.3fms/次)\n",
            secs, g_xgpuProf.m_frameCount,
            g_xgpuProf.m_readbackCount,
            g_xgpuProf.m_readbackCount
                ? (double)g_xgpuProf.m_readbackUs /
                      (double)g_xgpuProf.m_readbackCount / 1000.0
                : 0.0,
            g_xgpuProf.m_drawImageCount,
            g_xgpuProf.m_drawImageCount
                ? (double)g_xgpuProf.m_drawImageUs /
                      (double)g_xgpuProf.m_drawImageCount / 1000.0
                : 0.0,
            g_xgpuProf.m_fillRectCount,
            g_xgpuProf.m_fillRectCount
                ? (double)g_xgpuProf.m_fillRectUs /
                      (double)g_xgpuProf.m_fillRectCount / 1000.0
                : 0.0,
            g_xgpuProf.m_solidQuadCount,
            g_xgpuProf.m_solidQuadCount
                ? (double)g_xgpuProf.m_solidQuadUs /
                      (double)g_xgpuProf.m_solidQuadCount / 1000.0
                : 0.0,
            g_xgpuProf.m_glyphQuadCount,
            g_xgpuProf.m_glyphQuadCount
                ? (double)g_xgpuProf.m_glyphQuadUs /
                      (double)g_xgpuProf.m_glyphQuadCount / 1000.0
                : 0.0,
            g_xgpuProf.m_presentCount,
            g_xgpuProf.m_presentCount
                ? (double)g_xgpuProf.m_presentUs /
                      (double)g_xgpuProf.m_presentCount / 1000.0
                : 0.0);
    g_xgpuProf.m_readbackUs = 0;
    g_xgpuProf.m_readbackCount = 0;
    g_xgpuProf.m_drawImageUs = 0;
    g_xgpuProf.m_drawImageCount = 0;
    g_xgpuProf.m_fillRectCount = 0;
    g_xgpuProf.m_solidQuadCount = 0;
    g_xgpuProf.m_fillRectUs = 0;
    g_xgpuProf.m_solidQuadUs = 0;
    g_xgpuProf.m_glyphQuadUs = 0;
    g_xgpuProf.m_glyphQuadCount = 0;
    g_xgpuProf.m_presentUs = 0;
    g_xgpuProf.m_presentCount = 0;
    g_xgpuProf.m_frameCount = 0;
    g_xgpuProf.m_windowStartUs = now;
}

/**
 * @brief 进程退出补打未满 5s 的最后一个窗口。
 * @details 门禁的短基准（--benchmark 5）可能在首个 beginFrame 起算的
 *          5s 窗口到点前结束（首个 begin 有 ~0.2s 启动偏移），此时整段
 *          统计从未打印 ⇒ 门禁把 present/readback 读成 0（实测 GL
 *          present=0 的假红，2026-11-22）。退出时补打有数据的窗口，
 *          判据与定时窗口同源（同一 emit）。
 */
static void xgpu_prof_atexit(void)
{
    if (!g_xgpuProf.m_driverPrinted) return;
    if (g_xgpuProf.m_frameCount == 0 && g_xgpuProf.m_readbackCount == 0 &&
        g_xgpuProf.m_drawImageCount == 0 && g_xgpuProf.m_fillRectCount == 0 &&
        g_xgpuProf.m_solidQuadCount == 0 &&
        g_xgpuProf.m_glyphQuadCount == 0 && g_xgpuProf.m_presentCount == 0)
        return;
    xgpu_prof_emit(xgpu_prof_now_us());
}

/** @brief beginFrame 时驱动类型一次性打印与 5s 窗口聚合输出。
 *  @note  本节位于会话结构定义之前，windowMode 由调用方传入。 */
static void xgpu_prof_frame_tick(const XGpuRenderBackend* self,
                                 bool windowMode)
{
    if (!xgpu_prof_requested()) return;
    if (!g_xgpuProf.m_driverPrinted)
    {
        /* 对齐 XGpuRenderDriverType 枚举序（OpenGL=0, Vulkan=1）。 */
        static const char* const names[] = { "opengl", "vulkan" };
        int type = (int)XGpuRenderBackend_driverType(self);
        XPrintf("[xgpu-prof] driver=%s window=%d\n",
                (type >= 0 && type <= 1) ? names[type] : "?",
                (int)windowMode);
        g_xgpuProf.m_driverPrinted = true;
        g_xgpuProf.m_windowStartUs = xgpu_prof_now_us();
        atexit(xgpu_prof_atexit);
    }
    ++g_xgpuProf.m_frameCount;
    {
        uint64_t now = xgpu_prof_now_us();
        if (now - g_xgpuProf.m_windowStartUs >= 5000000u)
            xgpu_prof_emit(now);
    }
}

/* ==================== 字形图集（阶段 3） ==================== */

/** @brief 图集条目上限（超出即整体重置，防止条目数组无界增长）。 */
#define XGPU_GLYPH_ATLAS_MAX_ENTRIES 8192

/** @brief 字形图集条目：键 + 尺寸 + 图集内位置（行式 shelf 装箱）。
 *  @note  内存压缩：宽高与图集内坐标值域 1..512（xgpu_glyph_atlas_alloc
 *         先按 XGPU_RENDER_GLYPH_ATLAS_SIZE=512 拒绝超界/非正值再存储），
 *         int→uint16_t，条目 24→16 字节（上限 8192 条时省 64KB）。 */
typedef struct XGpuGlyphAtlasEntry
{
    uint64_t m_key;
    uint16_t m_width;   /**< 覆盖图宽（≤图集边长 512）。 */
    uint16_t m_height;  /**< 覆盖图高。 */
    uint16_t m_x;       /**< 图集内 X（纹素）。 */
    uint16_t m_y;       /**< 图集内 Y。 */
} XGpuGlyphAtlasEntry;

/* ==================== 图集键哈希索引（阶段 3.1，P-glyph-hash-index） ==================== */

/** @brief 图集键哈希索引容量（2 的幂；条目上限 8192 的 2 倍，负载因子
 *         ≤0.5 保证开放寻址探测期望 O(1)）。会话惰性分配。 */
#define XGPU_GLYPH_HASH_SLOTS 16384u

/** @brief 哈希索引槽：键+宽高联合比对 + 条目下标。
 *  @note  m_widthHeight==0 即空槽（真实条目宽高恒 ≥1，0 不可为真值）；
 *         条目只增不单删（图集整体重置时全表清零），无墓碑。索引存
 *         下标而非指针——XVector push_back 扩容搬移元素后下标仍稳定，
 *         指针会悬空。表在首个条目插入时惰性建立，此后每个 push 都
 *         登记 ⇒ 表存在即覆盖全部条目，无「半程登记」陈旧缺口。 */
typedef struct XGpuGlyphHashSlot
{
    uint64_t m_key;
    uint32_t m_widthHeight; /**< (width<<16)|height；0=空槽。 */
    uint32_t m_index;       /**< m_glyphEntries 下标。 */
} XGpuGlyphHashSlot;

/** @brief XGPU_GLYPH_INDEX 环境开关（严格 "0"=关回退线性扫，诊断 A/B
 *         用；其余值/未设=启用哈希索引）。 */
static bool xgpu_glyph_index_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_GLYPH_INDEX");
        requested = !(value && value[0] == '0' && value[1] == '\0');
    }
    return requested != 0;
}

/** @brief 键哈希（64→32 位；键与宽高各自独立常量乘后混入，雪崩收尾
 *         ——对齐 painter 备忘索引的「独立通道不 XOR 混叠」教训）。 */
static uint32_t xgpu_glyph_hash_of(uint64_t key, uint32_t widthHeight)
{
    uint64_t h = key * 0x9E3779B97F4A7C15ULL;
    h ^= (uint64_t)widthHeight * 0xC2B2AE3D27D4EB4FULL;
    h ^= h >> 29;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 32;
    return (uint32_t)h;
}

/* ==================== 通用会话 ==================== */

/** @note 内存压缩：按对齐重排（指针/容器 → int 组 → uint8/bool 尾组），
 *         m_driverType 收窄为 uint8_t（XGpuRenderDriverType 仅 OpenGL=0/
 *         Vulkan=1），结构体 160→144 字节。 */
struct XGpuRenderBackend
{
    const XGpuRenderDriverProcs* m_driver; /**< 驱动操作表（借用，注册表单例）。 */
    XGpuRenderDriverSession* m_session;    /**< 驱动会话（由驱动创建/销毁）。 */
    XImage* m_syncTarget;                  /**< SYNC 读回/上传目标（借用，XGUI_GPU_SYNC 调试模式）。 */

    XVector m_glyphEntries;                /**< 图集条目容器（拥有；元素为
                                                XGpuGlyphAtlasEntry，容量与
                                                扩容由 XVector 管理）。 */
    XGpuGlyphHashSlot* m_glyphHash;        /**< 图集键哈希索引（惰性分配；
                                                键→条目下标 O(1) 查询；
                                                reset 全清；NULL=线性回退）。 */
    int m_width;                     /**< 渲染缓冲宽度（像素，随窗口尺寸，不收窄）。 */
    int m_height;                    /**< 渲染缓冲高度（像素）。 */
    int m_glyphCursorX;              /**< shelf 装箱当前行游标。 */
    int m_glyphCursorY;
    int m_glyphRowHeight;
    unsigned m_glyphUploads;         /**< 累计上传次数（含重置后重传）。 */
    unsigned m_glyphHits;            /**< 累计命中次数。 */
    uint8_t m_driverType;            /**< 实际驱动类型（XGpuRenderDriverType，
                                          有序回退后的真值；0..1）。 */
    bool m_windowMode;               /**< 是否窗口直通会话。 */
    bool m_valid;                    /**< 驱动会话创建成功。 */
    int m_renderTargetDepth;         /**< 渲染目标栈深度（成功 push/pop 计数；
                                          追加在结构体末尾，供调用方做配对
                                          校验与收尾兜底）。 */
    /* [逐窗会话 2026-11-25] 会话归属/双轨状态：**继续追加在结构体末尾**
       （既有追加纪律：末尾追加不扰动前方字段布局；create 走 XCalloc
       零初始化，新字段缺省即 NULL/false）。 */
    XWindow* m_window;               /**< 归属窗口键镜像（acquire 期捕获；
                                          离屏会话 NULL）。 */
    bool m_frameDegraded;            /**< 本会话（对应窗）最近一帧是否软件
                                          降级（P1 双轨的会话写轨落点）。 */
    bool m_framePresented;           /**< 本会话（对应窗）最近一帧上屏方式
                                          （true=GPU present；false=BitBlt）。 */
};

/* ==================== 驱动注册表（对齐 Qt 后端工厂） ==================== */

struct XGpuRenderDriverSession;
const XGpuRenderDriverProcs* XGpuRenderDriver_gl_procs(void);
/* 脏区读回直连入口（定义于 XGpuRenderDriver_gl.c）：XGpuRenderDriverProcs
 * 结构体在共享接口头 XGpuRenderDriver.h 中（通用层不可扩展），readbackRect
 * 过渡期以外部链接函数跨编译单元直调；仅当活动驱动表为本 GL 表（下方
 * 包装做指针身份比对）时允许调用，其余驱动走整帧 readback 回退。 */
bool XGpuRenderDriver_gl_readbackRect(XGpuRenderDriverSession* self,
                                      XImage* target, int x, int y,
                                      int width, int height);
#if defined(XINYUE_C_HAS_VULKAN)
const XGpuRenderDriverProcs* XGpuRenderDriver_vulkan_procs(void);
#endif /* XINYUE_C_HAS_VULKAN */

/**
 * @brief      取指定类型的驱动操作表（聚合各驱动实现）。
 * @details    Vulkan 骨架未编译（XINYUE_C_HAS_VULKAN 未定义）或驱动
 *             初始化失败时返回 NULL，调用方按 vulkan -> gl -> software
 *             有序回退。
 * @param      type 驱动类型。
 * @return     驱动操作表（借用）；类型未实现返回 NULL。
 */
const XGpuRenderDriverProcs* XGpuRenderDriver_procs(XGpuRenderDriverType type)
{
#if defined(XINYUE_C_HAS_VULKAN)
    if (type == XGpuRenderDriver_Vulkan)
        return XGpuRenderDriver_vulkan_procs();
#endif /* XINYUE_C_HAS_VULKAN */
    if (type == XGpuRenderDriver_OpenGL)
        return XGpuRenderDriver_gl_procs();
    return NULL;
}

/* ==================== 命令级同步读回（XGUI_GPU_SYNC 调试模式） ==================== */

/**
 * @brief      XGUI_GPU_SYNC=1 时在每命令后把渲染目标读回宿主图像。
 * @details    GPU 帧模型（帧末可见）与既有"绘制后立即断言像素"的回归
 *             用例不兼容；该钩子（挂接在全部原语 API 的必经漏斗上）让
 *             GPU 环境回归可行。默认关闭；开启时每命令一次 GPU->CPU
 *             读回，性能大幅下降，仅用于回归与调试。
 */
/* 同步读回目标由各会话实例持有（m_syncTarget），不再用全局单例——
   多 painter/多尺寸画布下全局注册会交叉污染（实测曾被 12x2 图像
   污染，导致 16x16 会话的 upload 尺寸不符失败）。 */

/**
 * @brief      XGUI_GPU_SYNC=1 时在每个原语前把宿主图像上传为渲染目标。
 * @details    与命令后的读回配对成"每命令双向同步"：帧中的 CPU 直写
 *             （XImage_setPixel 等）对后续 GPU 绘制可见，GPU 绘制对
 *             帧中读取可见。缺一侧都会破坏另一侧（读回会覆盖帧中
 *             直写；直写会被后续原语的 FBO 内容掩盖）。
 */
static __inline void xgpu_sync_upload_if_requested(XGpuRenderBackend* self)
{
    if (self && xgpu_sync_requested() && self->m_syncTarget &&
        self->m_driver->uploadTargetImage)
        self->m_driver->uploadTargetImage(self->m_session,
                                          self->m_syncTarget);
}

/**
 * @brief      XGUI_GPU_SYNC=1 时把渲染目标读回宿主图像（命令级同步）。
 * @details    GPU 帧模型（帧末可见）与既有"绘制后立即断言像素"的回归
 *             用例不兼容；该钩子挂在全部原语 API 的必经漏斗上，让 GPU
 *             环境回归可行。默认关闭；开启时每命令一次 GPU->CPU 读回，
 *             性能大幅下降，仅用于回归与调试。
 */
static __inline void xgpu_sync_readback_if_requested(XGpuRenderBackend* self)
{
    if (self && xgpu_sync_requested() && self->m_syncTarget)
        self->m_driver->readback(self->m_session, self->m_syncTarget);
}

/**
 * @brief      注册/清除同步读回目标（XPainter 绑定图像时调用）。
 * @param      target 目标图像（借用）；NULL 清除。
 * @return     无。
 */
void XGpuRenderBackend_setSyncTarget(XGpuRenderBackend* self, XImage* target)
{
    if (!self) return;
    self->m_syncTarget = target;
}

bool XGpuRenderBackend_uploadFrame(XGpuRenderBackend* self, XImage* target)
{
    if (!XGpuRenderBackend_isValid(self) || !xgpu_sync_requested() || !target)
        return true; /* 无同步需求：视为成功（调用方无需回退）。 */
    if (!self->m_driver->uploadTargetImage)
        return true; /* 驱动未实现上传：同步模式降级（帧中直写不可见）。 */
    return self->m_driver->uploadTargetImage(self->m_session, target);
}

/* ==================== 全局会话管理（逐窗条目表，2026-11-25） ==================== */
/* 会话按窗归属：每窗一份 GPU 上下文，进程级持有 XMap 条目表（键=
   XWindow* 指针比较）+ XVector 活跃栈（借用；弹层嵌套 flush push/pop，
   配平由 acquireForWindow/endWindowFrame 承担）。替换旧进程级单例
   （g_xgpuWindowSession/g_xgpuActiveSession/g_xgpuWindowProbeFailed
   /g_xgpuWindowFailCount/g_xgpuWindowFailNs——失败缓存与预算随本表
   逐窗化）。 */

/** @brief 按窗条目：会话归属 + 该窗独立失败预算/簿记（P5：失败也建条目，
 *         否则逐窗预算累积不起来，坏窗每次 flush 内联重探复活重试风暴）。 */
typedef struct XGpuWindowSessionEntry
{
    XGpuRenderBackend* backend; /**< 该窗 GPU 会话（拥有；NULL=失败/暂无）。 */
    uintptr_t winId;            /**< acquire 期捕获窗口 id（P2 陈旧校验：
                                     XWindow_destroy 清 0（XWindow.c:1060），
                                     任何销毁路径后旧条目自动失效）。 */
    bool probeFailed;           /**< 该窗创建失败缓存（逐窗，镜像旧全局量）。 */
    int failCount;              /**< 该窗累计失败次数（上限
                                     XGPU_WINDOW_RETRY_MAX_FAILURES）。 */
    uint64_t failNs;            /**< 该窗最近失败时刻（冷却计时）。 */
    bool reupdateDone;          /**< 会话首帧补绘已做（XWidget.c 静态量逐窗
                                     下放；消费接线随控件层实现步）。 */
    int64_t lastPresentMs;      /**< 最近 present 时刻（限频时钟逐窗下放；
                                     消费接线随控件层实现步）。 */
    int degradedFramePending;   /**< 降级帧挂起计数（XWidget.c 静态量下放；
                                     置位/消费随控件层实现步接线）。 */
    bool zombie;                /**< P3：已 release 但仍被活跃栈/帧表借用
                                     ——摘映射以「查询跳过」可观测（只读
                                     消费者拿不到它），销毁推迟到 shutdown
                                     或同地址 acquire 且 winId 不符；
                                     pop 永不销毁条目（嵌套 flush 同窗
                                     双引用防 UAF）。 */
} XGpuWindowSessionEntry;

static XMap g_xgpuWindowSessions;       /**< 键=XWindow*（指针比较），值=条目。 */
static bool g_xgpuSessionsInited = false;
static XVector g_xgpuActiveStack;       /**< 活跃会话栈（借用，元素=XGpuRenderBackend*）。 */
static bool g_xgpuActiveStackInited = false;
/* 粘性最近值兼容壳存储（P1 双轨：独立静态，不绑活跃栈——帧外调用返回
   最近值而非「栈空恒 false」）。迁移注记：g_xgpuFrameDegraded 在
   acquire 成功/收口清空是迁移期口径——begin 门（XPainter.c:9794）在
   painter 层实现步改读栈顶会话字段前仍消费它，须保留逐帧语义。 */
static bool g_xgpuFrameDegraded = false;                /**< 粘性：最近一次软件降级值。 */
static bool g_xgpuLastFramePresented = false;           /**< 粘性：最近一帧 GPU present 与否。 */
static bool g_xgpuWindowAtExitRegistered = false;
static int g_xgpuRequested = -1;                        /**< -1 未探测；0/1 缓存。 */
static int g_xgpuRequestedOverride = -1;                /**< 运行期覆盖（addRequestedOverride）；-1 未设置。 */
static int g_xgpuSoftwareOnlyDepth = 0;                 /**< pushSoftwareOnly 嵌套深度（>0 时 requested 恒假）。 */

/** @brief XWindow* 指针比较（XMap 键比较契约：接键字节地址）。 */
static int xgpu_window_ptr_compare(const void* lhs, const void* rhs)
{
    const XWindow* const* a = (const XWindow* const*)lhs;
    const XWindow* const* b = (const XWindow* const*)rhs;
    if (*a == *b) return 0;
    return (*a < *b) ? -1 : 1;
}

/** @brief 条目表/活跃栈惰性初始化（静态存储 + 框架 _init；单线程 GUI 口径）。 */
static void xgpu_session_tables_init_once(void)
{
    if (!g_xgpuSessionsInited)
    {
        XMap_init(&g_xgpuWindowSessions, sizeof(XWindow*),
                  sizeof(XGpuWindowSessionEntry), xgpu_window_ptr_compare,
                  false);
        g_xgpuSessionsInited = true;
    }
    if (!g_xgpuActiveStackInited)
    {
        XVector_init(&g_xgpuActiveStack, sizeof(XGpuRenderBackend*), false);
        g_xgpuActiveStackInited = true;
    }
}

/* P3 帧表双查（帧簿记在 XPainter 层）：定义随 painter 层实现步落地；
   本文件先作跨编译单元声明（同下方 XGpuRenderDriver_gl_readbackRect
   先例）。注：实现落地前本符号无定义，链接须待 painter 层实现步就绪
   （releaseForWindow 在控件层挂接前也无调用方——两步之间无行为缺口）。 */
bool XPainter_hasOpenFrame(const XGpuRenderBackend* backend);
void XPainter_forgetFrameSlots(const XGpuRenderBackend* backend);

/** @brief backend 是否仍被活跃栈任意帧借用（P3 双查之栈查）。 */
static bool xgpu_backend_in_active_stack(const XGpuRenderBackend* backend)
{
    size_t i;
    size_t n;
    if (!g_xgpuActiveStackInited || !backend) return false;
    n = XVector_size_base((XContainer*)&g_xgpuActiveStack);
    for (i = 0; i < n; ++i)
    {
        /* 解引用取栈上存的会话指针再比较（同 current() 的修正）。 */
        if (*(XGpuRenderBackend* const*)XVector_at_base(
                &g_xgpuActiveStack, (int64_t)i) == backend)
            return true;
    }
    return false;
}

/** @brief 可否立即销毁（P3 双查：不在活跃栈且帧簿记无本会话开帧条目）。 */
static bool xgpu_backend_release_safe(const XGpuRenderBackend* backend)
{
    if (!backend) return true;
    return !(xgpu_backend_in_active_stack(backend) ||
             XPainter_hasOpenFrame(backend));
}

/** @brief 条目查找（含 zombie——acquire 重验专用）。 */
static XGpuWindowSessionEntry* xgpu_session_entry_any(XWindow* window)
{
    if (!g_xgpuSessionsInited || !window) return NULL;
    return (XGpuWindowSessionEntry*)XMap_value_base(
        (XMapBase*)&g_xgpuWindowSessions, &window);
}

/** @brief 条目查找（跳过 zombie——只读消费者；zombie 已 release，摘映射
 *         的可观测语义就是拿不到它）。 */
static XGpuWindowSessionEntry* xgpu_session_entry_live(XWindow* window)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_any(window);
    return (entry && !entry->zombie) ? entry : NULL;
}

static bool xgpu_text_equals(const char* value, const char* expected)
{
    unsigned char a;
    unsigned char b;
    if (!value || !expected) return false;
    while (*value && *expected)
    {
        a = (unsigned char)*value++;
        b = (unsigned char)*expected++;
        if (a >= (unsigned char)'A' && a <= (unsigned char)'Z')
            a = (unsigned char)(a + ('a' - 'A'));
        if (b >= (unsigned char)'A' && b <= (unsigned char)'Z')
            b = (unsigned char)(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return *value == '\0' && *expected == '\0';
}

/* ==================== 会话创建瞬时失败重试（GPU 冷启动攻坚） ==================== */
/* 现象（第一夜 B 路）：GPU 进程被 taskkill /f 强杀后，短时间内新实例的
   GL 会话创建可能瞬时失败（驱动侧 wgl 资源收尾完成前），数分钟自愈。
   旧口径下任一创建路径一次失败即进程级永久缓存（探测缓存/窗口失败缓存/
   XPainter 侧 g_xgpuRenderProbeFailed），瞬时失败被放大成永久软件回退。
   新口径：小延迟内联重试一次吸收亚百毫秒级瞬态 + 冷却重探，累计失败
   有总次数上限（真坏环境有界退避，不死循环不逐帧拖垮帧率）。 */

/** @brief 内联重试前的休眠毫秒数（强杀后驱动收尾通常亚百毫秒级）。 */
#define XGPU_SESSION_RETRY_DELAY_MS 50u

/** @brief 窗口会话失败后的冷却期毫秒数（期间按旧口径立即回退，不逐帧重试）。 */
#define XGPU_WINDOW_RETRY_COOLDOWN_MS 500u

/** @brief 窗口会话累计失败上限：达到后回到旧口径永久缓存（进程生命周期）。 */
#define XGPU_WINDOW_RETRY_MAX_FAILURES 3

/** @brief 探测累计失败上限：达到后失败永久缓存（真坏环境有界）。 */
#define XGPU_PROBE_MAX_FAILURES 3

/** @brief XGPU_SESSION_RETRY 环境开关（进程内缓存；仅 "0"=关，默认开）。 */
static bool xgpu_session_retry_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_SESSION_RETRY");
        requested = (value && *value &&
                            value[0] == '0' && value[1] == 0)
                        ? 0 : 1;
    }
    return requested != 0;
}

/** @brief 当前 µs 时钟（冷却限流计时用；单调毫秒源换算，与 XGPU_PROF
 *         聚合同源，不受对时/跳变影响）。 */
static uint64_t xgpu_session_now_us(void)
{
    return (uint64_t)XDateTime_currentMSecsSinceEpoch() * 1000u;
}

/**
 * @brief      窗口会话失败缓存是否放行本次创建尝试（P5：按窗条目判定）。
 * @details    返回 false 时调用方按旧口径立即得到 NULL（软件回退帧）；
 *             返回 true 时暂时解除该窗失败缓存放行一次重探——成败都会在
 *             acquireForWindow 侧更新条目缓存与计数。失败预算烧在该窗
 *             条目上（坏窗失效不牵连别窗）。XGPU_SESSION_RETRY=0 时本门
 *             恒不放行（与旧的一次性永久缓存完全一致）。
 * @param      entry 该窗条目（acquire 命中/新建条目；非 NULL）。
 * @return     true 允许继续尝试创建；false 本调用短路返回 NULL。
 */
static bool xgpu_window_retry_gate(XGpuWindowSessionEntry* entry)
{
    if (!entry->probeFailed) return true;
    if (!xgpu_session_retry_requested()) return false;
    if (entry->failCount >= XGPU_WINDOW_RETRY_MAX_FAILURES) return false;
    if (xgpu_session_now_us() - entry->failNs <
        (uint64_t)XGPU_WINDOW_RETRY_COOLDOWN_MS * 1000u)
        return false;
    entry->probeFailed = false; /* 冷却已过且预算未耗尽：放行重探。 */
    return true;
}

bool XGpuRenderBackend_requested(void)
{
    const char* value;
    /* 软件限定作用域优先于一切缓存/覆盖：作用域内新建 painter 一律软件
       （静态层重建窗口，见 pushSoftwareOnly 注释）。 */
    if (g_xgpuSoftwareOnlyDepth > 0) return false;
    if (g_xgpuRequested >= 0) return g_xgpuRequested != 0;
    /* 运行期覆盖（自动探测宿主调用 addRequestedOverride）优先于环境变量。 */
    if (g_xgpuRequestedOverride >= 0)
    {
        g_xgpuRequested = g_xgpuRequestedOverride;
        return g_xgpuRequested != 0;
    }
    value = XSystem_environment("XGUI_RENDER_BACKEND");
    if (!value || !*value) value = XSystem_environment("XGPU_BACKEND");
    if (value && *value)
    {
        g_xgpuRequested =
            xgpu_text_equals(value, "gpu") ||
            xgpu_text_equals(value, "opengl") ||
            xgpu_text_equals(value, "vulkan") ||
            xgpu_text_equals(value, "1") ||
            xgpu_text_equals(value, "true") ||
            xgpu_text_equals(value, "on") ? 1 : 0;
        return g_xgpuRequested != 0;
    }
#if XGPU_RUNTIME_DEFAULT_ON
    /* 桌面默认口径（XGPU_RUNTIME_DEFAULT_ON，2026-11-23 起 Windows 默认
       打开）：无任何外部设置时以 1x1 离屏会话探测本机 GPU 可用性——
       探测内部按 **Vulkan → OpenGL** 顺序（xgpu_driver_type 缺省 Vulkan，
       xgpu_create_ex 失败回退 GL），任一可用即默认 GPU 直通，全部失败
       保持软件光栅（零回归契约）。探测结果由 probeAvailable 进程内缓存
       （XGPU_SESSION_RETRY 预算内瞬断自愈）；此处负结果不落
       g_xgpuRequested 负缓存，保留预算耗尽前的重探入口，预算耗尽
       （probed=0 永久缓存）后本分支零开销。 */
    if (XGpuRenderBackend_probeAvailable())
    {
        g_xgpuRequested = 1;
        return true;
    }
    return false;
#endif
    g_xgpuRequested = 0;
    return false;
}

void XGpuRenderBackend_pushSoftwareOnly(void)
{
    ++g_xgpuSoftwareOnlyDepth;
}

void XGpuRenderBackend_popSoftwareOnly(void)
{
    if (g_xgpuSoftwareOnlyDepth > 0) --g_xgpuSoftwareOnlyDepth;
}

bool XGpuRenderBackend_softwareOnlyActive(void)
{
    return g_xgpuSoftwareOnlyDepth > 0;
}

unsigned XGpuRenderBackend_framePressure(const XGpuRenderBackend* self)
{
    if (!self || !self->m_driver || !self->m_session) return 0;
    if (!self->m_driver->framePressurePercent) return 0;
    return self->m_driver->framePressurePercent(self->m_session);
}

bool XGpuRenderBackend_frameRecording(const XGpuRenderBackend* self)
{
    if (!self || !self->m_driver || !self->m_session) return false;
    if (!self->m_driver->frameRecording) return false;
    return self->m_driver->frameRecording(self->m_session);
}

XGpuRenderBackend* XGpuRenderBackend_current(void)
{
    /* 活跃栈顶（借用）：弹层嵌套 flush push/pop 后，主窗剩余 painter
       继续路由主窗会话（栈恢复不变式）。 */
    if (!g_xgpuActiveStackInited) return NULL;
    {
        size_t n = XVector_size_base((XContainer*)&g_xgpuActiveStack);
        /* XVector_at_base 返回**元素槽地址**，须解引用取栈上存的会话指针
         * （框架宏 XVector_At_Base 同款语义）；缺解引用会把槽地址当会话
         * 指针返回 ⇒ 野指针（isValid 越界读 + 每帧越界堆写）。 */
        return n ? *(XGpuRenderBackend* const*)XVector_at_base(
                       &g_xgpuActiveStack, (int64_t)(n - 1))
                 : NULL;
    }
}

XGpuRenderBackend* XGpuRenderBackend_windowSession(XWindow* window)
{
    /* 按窗只读访问器：不改变活动会话/降级态——呈现之后的 CPU 像素
       消费者（grab/截图/拖动快照）用它补 readback。zombie 条目（已
       release）与未创建/失败条目一律 NULL（头文件生命周期契约）。 */
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    return entry ? entry->backend : NULL;
}

void XGpuRenderBackend_setSessionDegraded(XGpuRenderBackend* self,
                                          bool degraded)
{
    /* P1 会话写轨：状态本体在会话字段；粘性最近值随写同步（兼容壳
       frameDegraded() 帧外读的是它）。 */
    if (!self) return;
    self->m_frameDegraded = degraded;
    g_xgpuFrameDegraded = degraded;
}

void XGpuRenderBackend_setSessionPresented(XGpuRenderBackend* self,
                                           bool presented)
{
    if (!self) return;
    self->m_framePresented = presented;
    g_xgpuLastFramePresented = presented;
}

bool XGpuRenderBackend_windowDegraded(XWindow* window)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    return (entry && entry->backend) ? entry->backend->m_frameDegraded
                                     : false;
}

bool XGpuRenderBackend_windowFramePresented(XWindow* window)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    return (entry && entry->backend) ? entry->backend->m_framePresented
                                     : false;
}

bool XGpuRenderBackend_windowAcquireStalled(XWindow* window)
{
    /* [2026-12-07 swap 不可达自愈] 经驱动 vtable 的 acquireStalled 查询
       （Vulkan：连续 acquire 超时 ≥3 或 32 帧滚动均值 >20ms，见
       xvkl_acquire_stalled）。无钩子的驱动恒 false。粘性位
       （windowDegraded）会被 beginWindowFrame 单帧成功清零，承载不了
       "这台机器 acquire 就是慢"的长期事实，故本查询走驱动计数。
       [2026-12-07 体检四] 曾并设 painter 门的 activeAcquireStalled()
       （查活跃栈顶）——该门随终案回退（XPainter begin 段注释
       「2026-12-07 回退」：stall 期软件绘制丢标题栏/常态帧不更新；
       终案=驱动层降级渲染），全仓无调用点，已删。 */
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    XGpuRenderBackend* backend = entry ? entry->backend : NULL;
    if (!backend || !backend->m_valid || !backend->m_driver ||
        !backend->m_driver->acquireStalled)
        return false;
    return backend->m_driver->acquireStalled(backend->m_session);
}

/* ==================== 按窗条目簿记访问器（P1 下放的消费面） ====================
 * 控件层（XWidget flush/补绘）按窗读写的三件条目簿记：reupdateDone/
 * lastPresentMs/degradedFramePending。getter 走 live 查（zombie/未知窗
 * 返回缺省），setter 无条目即无副作用（置位只对已 acquire 的窗有意义）。 */

bool XGpuRenderBackend_windowReupdateDone(XWindow* window)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    return entry ? entry->reupdateDone : false;
}

void XGpuRenderBackend_setWindowReupdateDone(XWindow* window, bool done)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    if (entry) entry->reupdateDone = done;
}

int64_t XGpuRenderBackend_windowLastPresentMs(XWindow* window)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    return entry ? entry->lastPresentMs : 0;
}

void XGpuRenderBackend_setWindowLastPresentMs(XWindow* window, int64_t ms)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    if (entry) entry->lastPresentMs = ms;
}

int XGpuRenderBackend_windowDegradedFramePending(XWindow* window)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    return entry ? entry->degradedFramePending : 0;
}

void XGpuRenderBackend_setWindowDegradedFramePending(XWindow* window,
                                                     int pending)
{
    XGpuWindowSessionEntry* entry = xgpu_session_entry_live(window);
    if (entry) entry->degradedFramePending = pending;
}

void XGpuRenderBackend_releaseForWindow(XWindow* window)
{
    /* [逐窗会话 P2/P3 2026-11-25] 窗口销毁路径的会话释放（主挂钩
       XWidget_destroyWindow；其余窗销毁路径由 acquire 命中时的 winId
       校验惰性兜底）。P3 zombie 规则：栈/帧表双查（不在活跃栈任何帧
       且 XPainter_hasOpenFrame==false）不中→立即销毁+摘条目；仍被
       借用→置 zombie（查询面摘除，后端仍拥有），销毁推迟到 shutdown
       或该窗地址再次 acquire 且 winId 不符（acquire 重验路径已实现，
       借用清空后的重 release 亦就地销毁）；pop 永不销毁条目。失败
       条目（backend==NULL）无可销毁，直接摘除。NULL/未知窗无副作用。 */
    XGpuWindowSessionEntry* entry;
    if (!g_xgpuSessionsInited || !window) return;
    entry = xgpu_session_entry_any(window);
    if (!entry) return;
    if (entry->backend && !xgpu_backend_release_safe(entry->backend))
    {
        /* [2026-12-08 体检十五] 帧表借用腿消解：非栈借中（活跃栈不含本
           会话=无 painter 在用）时，槽里只是 keep-open 簿记（keep-open
           帧跨 flush 开放后槽常驻）——清槽重判，可销毁即就地销毁（旧
           驱动帧随会话回收，销毁带开放帧的会话是既有通路）。否则
           zombie 仅 shutdown 遍历回收 ⇒ 残留 windowMode=true 槽把
           M8/离屏候选永久判「窗口帧进行中」（离屏通道被封死进程全程）。
           仍在栈中（帧中途销毁的病理时序）才真正 zombie（P3 UAF 防御
           原样保留）。 */
        if (!xgpu_backend_in_active_stack(entry->backend))
        {
            XPainter_forgetFrameSlots(entry->backend);
            if (xgpu_backend_release_safe(entry->backend))
            {
                XGpuRenderBackend_destroy(entry->backend);
                entry->backend = NULL;
                XMap_remove_base((XMapBase*)&g_xgpuWindowSessions, &window);
                return;
            }
        }
        entry->zombie = true; /* 仍被栈借用：摘映射，销毁推迟。 */
        return;
    }
    if (entry->backend)
        XGpuRenderBackend_destroy(entry->backend);
    XMap_remove_base((XMapBase*)&g_xgpuWindowSessions, &window);
}

void XGpuRenderBackend_setFrameDegraded(bool degraded)
{
    /* 兼容写入口（迁移期）：写粘性最近值 + 落到当前活动会话（painter
       回退路径仍调本入口，其会话即栈顶；painter/控件层实现步改走
       setSessionDegraded 后本入口仅剩粘性语义）。 */
    XGpuRenderBackend* backend = XGpuRenderBackend_current();
    g_xgpuFrameDegraded = degraded;
    if (backend) backend->m_frameDegraded = degraded;
}

bool XGpuRenderBackend_frameDegraded(void)
{
    return g_xgpuFrameDegraded;
}

/** @brief 兼容写入口（迁移期）：写粘性最近值 + 落到当前活动会话。 */
void XGpuRenderBackend_setFramePresented(bool presented)
{
    XGpuRenderBackend* backend = XGpuRenderBackend_current();
    g_xgpuLastFramePresented = presented;
    if (backend) backend->m_framePresented = presented;
}

/** @brief 粘性最近值兼容壳：最近一帧是否 GPU present 上屏（供截图/调试
 *         选择内容来源；逐窗查询用 windowFramePresented）。 */
bool XGpuRenderBackend_framePresented(void)
{
    return g_xgpuLastFramePresented;
}

/* 最近一次会话创建的驱动类型记录：current() 只对窗口会话非 NULL，
   离屏会话下 driverType(query) 恒回 openGL 默认值——诊断输出会误导
   （"离屏也显示 opengl"假象，2026-09-24 排查 GL/Vulkan 会话归属时
   踩坑）。本记录在任何会话创建成功后更新，供诊断取真实值。 */
static XGpuRenderDriverType g_xgpuLastDriverType = XGpuRenderDriver_OpenGL;
static bool g_xgpuLastDriverTypeValid = false;

/** @brief 最近创建会话的实际驱动类型（含离屏会话；无会话时返回
 *         OpenGL 默认并置 *outValid=false）。 */
XGpuRenderDriverType XGpuRenderBackend_lastDriverType(bool* outValid)
{
    if (outValid) *outValid = g_xgpuLastDriverTypeValid;
    return g_xgpuLastDriverType;
}

static void xgpu_window_session_destroy_at_exit(void)
{
    XGpuRenderBackend_shutdown();
}

XGpuRenderBackend* XGpuRenderBackend_acquireForWindow(XWindow* window,
                                                      int width, int height)
{
    XGpuWindowSessionEntry* entry;
    uintptr_t winId;
    if (!window || width <= 0 || height <= 0) return NULL;
    xgpu_session_tables_init_once();
    /* 调用点门禁保证原生窗已挂接（XWidget flush 闸），winId 必已存在，
       无惰性建柄副作用；仍用 winId 而非 winIdIfCreated 以对齐 P2 注。 */
    winId = (uintptr_t)XWindow_winId(window);
    entry = xgpu_session_entry_any(window);
    if (entry)
    {
        if (entry->winId != winId)
        {
            /* P2 陈旧条目：窗销毁（winId 清 0）或地址复用新窗 ⇒ 旧条目
               失效，销毁重建；预算一并复位（新窗身份拿满新预算）。 */
            if (entry->backend)
            {
                /* [2026-12-08 体检十五] 先清该会话的 painter 帧槽再判销毁：
                   本入口只在 flush 起点（painter 尚未开帧）到达，槽里只是
                   上一拍 keep-open 簿记——keep-open 帧跨 flush 开放后，
                   槽引用会令 release_safe 恒假 ⇒ zombie 化推迟销毁，且
                   残留 windowMode=true 槽把 M8/离屏候选永久判「窗口帧
                   进行中」（离屏通道被封死）。旧驱动帧本体随本会话销毁
                   一起回收（resize/换 id 路径销毁带开放帧的会话是既有
                   通路），无孤儿问题。 */
                XPainter_forgetFrameSlots(entry->backend);
                if (xgpu_backend_release_safe(entry->backend))
                    XGpuRenderBackend_destroy(entry->backend);
                /* 仍被栈借用的角案不销毁：引用就此丢弃（置空后 shutdown
                   遍历 map 条目同样回收不到它——活跃栈 pop/clear 均不销
                   毁，P3「pop 永不销毁」），进程退出由 OS 兜底；本窗按
                   无会话处理。帧表借用腿已由上方 forgetFrameSlots 前置
                   清槽消解（2026-12-08 体检十五）；未实现 pending-destroy
                   表（活跃栈借用借到清空之间没有再验 release_safe 的可靠
                   销毁点，属挂账角案，仅窗销毁+同址复用+帧中途三者同时
                   成立才可达，常态不可达）。 */
                entry->backend = NULL;
            }
            entry->winId = winId;
            entry->zombie = false;
            entry->probeFailed = false;
            entry->failCount = 0;
            entry->failNs = 0;
            entry->reupdateDone = false;
            entry->lastPresentMs = 0;
            entry->degradedFramePending = 0;
        }
        else if (entry->zombie)
        {
            /* 同窗同 id 的 release（误释放路径）：恢复服务。 */
            entry->zombie = false;
        }
    }
    else
    {
        /* P5：失败也建条目——首次 acquire 即建（预算才有累积载体）。 */
        XGpuWindowSessionEntry fresh;
        XMemset(&fresh, 0, sizeof(fresh));
        fresh.winId = winId;
        if (!XMap_insert_base((XMapBase*)&g_xgpuWindowSessions, &window,
                              &fresh))
            return NULL;
        entry = (XGpuWindowSessionEntry*)XMap_value_base(
            (XMapBase*)&g_xgpuWindowSessions, &window);
        if (!entry) return NULL;
    }
    if (!xgpu_window_retry_gate(entry)) return NULL;
    if (entry->backend &&
        (XGpuRenderBackend_width(entry->backend) != width ||
         XGpuRenderBackend_height(entry->backend) != height))
    {
        /* 原地 resize 优先；不支持时销毁重建。当前两后端均**未实现**
           .resize（vulkan procs 显式 NULL，见 XGpuRenderDriver_vulkan.c
           操作表节注「resize 暂留 NULL：通用层销毁并重建会话」；GL 无
           该字段）⇒ 尺寸变化一律走下方销毁+createForWindow 全会话
           重建（surface 随新窗重挂）。 */
        if (entry->backend->m_driver->resize &&
            entry->backend->m_driver->resize(
                entry->backend->m_session, width, height))
        {
            entry->backend->m_width = width;
            entry->backend->m_height = height;
        }
        else
        {
            /* [2026-12-08 体检十五] 销毁重建前先清该会话的 painter 帧槽：
               本入口只在 flush 起点（painter 尚未开帧）到达，槽里只是上
               一拍 keep-open 簿记——keep-open 帧跨 flush 开放后，槽引用
               令 release_safe 恒假 ⇒ zombie 化推迟销毁，残留 windowMode=
               true 槽还把 M8/离屏候选永久判「窗口帧进行中」。旧驱动帧
               本体随本会话销毁一起回收（销毁带开放帧的会话是既有通路），
               无孤儿问题。 */
            XPainter_forgetFrameSlots(entry->backend);
            if (xgpu_backend_release_safe(entry->backend))
            {
                XGpuRenderBackend_destroy(entry->backend);
                entry->backend = NULL;
            }
            else
            {
                /* P3 双引用防御：resize 失败但会话仍被借用——本拍保留归属
                   直接软件回退，借引用清空后的下一拍再走 resize/重建。 */
                return NULL;
            }
        }
    }
    if (!entry->backend)
    {
        entry->backend =
            XGpuRenderBackend_createForWindow(window, width, height);
        if (!entry->backend)
        {
            /* 窗口 GL 不可用：保持软件/阶段 1。失败烧该窗条目预算（带
               冷却与总次数上限，见 xgpu_window_retry_gate）——强杀残留
               类瞬时失败可在数百毫秒后自愈重探，而非进程级永久回退。 */
            entry->probeFailed = true;
            ++entry->failCount;
            entry->failNs = xgpu_session_now_us();
            return NULL;
        }
        entry->zombie = false;
        if (!g_xgpuWindowAtExitRegistered)
        {
            if (atexit(xgpu_window_session_destroy_at_exit) == 0)
                g_xgpuWindowAtExitRegistered = true;
        }
    }
    /* 成功：push 活跃栈 + 清该窗降级（粘性清空为迁移口径，见全局块注）。
       [2026-12-07] acquire stall 时不清：虚拟显示栈下 acquire 62~100ms/
       帧"成功"，若单帧成功就清粘性位，stall 帧会提前判进 GPU 双通道。
       [2026-12-07 体检三订正] 保持 degraded 的现效=flush 走软腿
       （readback+flush + degradedFramePending 整窗恢复）；**不再是**
       「painter 门整帧走软件（实测快 ~400 倍）」——painter 门已按终案
       移除 frameDegraded 读取（XPainter begin_image；stall 期绘制由
       驱动层降级渲染=快照通道承担，仍是 GPU 全管线）。streak/均值
       恢复健康后自然回 GPU。 */
    {
        XGpuRenderBackend* backend = entry->backend;
        XVector_push_back_1_base(&g_xgpuActiveStack, &backend);
        if (!XGpuRenderBackend_windowAcquireStalled(window))
        {
            backend->m_frameDegraded = false;
            g_xgpuFrameDegraded = false;
        }
        else if (xgpu_prof_requested())
            XPrintf("[xgpu] beginWindowFrame: acquire stalled, keep degraded\n");
    }
    return entry->backend;
}

void XGpuRenderBackend_endWindowFrame(void)
{
    /* 只弹一个栈帧（P3：pop 永不销毁条目/后端——弹层探针同窗双引用
       场景第一次 pop 销毁必 UAF）；空栈为配平失误兜底（无操作）。 */
    if (g_xgpuActiveStackInited &&
        XVector_size_base((XContainer*)&g_xgpuActiveStack) > 0)
        XVector_pop_back_base(&g_xgpuActiveStack);
    if (!g_xgpuActiveStackInited ||
        XVector_size_base((XContainer*)&g_xgpuActiveStack) == 0)
        g_xgpuFrameDegraded = false; /* 迁移口径：begin 门改读栈顶会话字段后失效。 */
}

void XGpuRenderBackend_shutdown(void)
{
    if (g_xgpuSessionsInited)
    {
        /* 遍历销毁全部会话（含 zombie 条目——推迟到期；失败条目
           backend=NULL 自然跳过），随后清全部条目。 */
        XMap_iterator it = XMap_begin(&g_xgpuWindowSessions);
        while (!XMap_iterator_isEnd(&it))
        {
            XPair* pair = XMap_iterator_data(&it);
            XGpuWindowSessionEntry* entry =
                (XGpuWindowSessionEntry*)XPair_second(pair);
            if (entry && entry->backend)
                XGpuRenderBackend_destroy(entry->backend);
            XMap_iterator_add(&g_xgpuWindowSessions, &it);
        }
        XMap_clear_base((XContainer*)&g_xgpuWindowSessions);
    }
    if (g_xgpuActiveStackInited)
        XVector_clear_base((XContainer*)&g_xgpuActiveStack);
    g_xgpuFrameDegraded = false;
    /* 失败预算随条目清零：进程退出/应用析构后再重建（嵌入式的应用重启
       流程）拿满新预算，与「缓存清空」的既有语义一致（幂等保留）。 */
}

/* ==================== 字形图集管理 ==================== */

/** @brief 饱和乘法：(a*b+127)/255，用于预乘与透明度折算。 */
static uint8_t xgpu_mul255_scalar(unsigned a, unsigned b)
{
    return (uint8_t)((a * b + 127u) / 255u);
}

/**
 * @brief      清空图集条目与装箱游标（纹理内容无需清理，随后按需覆盖；
 *             顶部白纹素带除外——游标恒从带下开始，装箱不触碰该带）。
 * @param      resetCounters true 同时清零命中/上传统计（公共 reset 用）。
 */
static void xgpu_glyph_atlas_reset(XGpuRenderBackend* self, bool resetCounters)
{
    if (!self) return;
    XVector_clear_base((XContainer*)&self->m_glyphEntries);
    if (self->m_glyphHash)
        XMemset(self->m_glyphHash, 0,
                (size_t)XGPU_GLYPH_HASH_SLOTS * sizeof(XGpuGlyphHashSlot));
    self->m_glyphCursorX = 0;
    /* 图集 y in [0, XGPU_RENDER_GLYPH_ATLAS_WHITE_BAND) 是驱动初始化写入
       的不透明白纹素带（纯色 quad 的采样点），任何字形不得落进去。 */
    self->m_glyphCursorY = XGPU_RENDER_GLYPH_ATLAS_WHITE_BAND;
    self->m_glyphRowHeight = 0;
    if (resetCounters)
    {
        self->m_glyphUploads = 0;
        self->m_glyphHits = 0;
    }
}

/**
 * @brief      在图集中为 w×h 的字形分配一个位置（行式 shelf 装箱）。
 * @details    当前行放不下换行；图集纵向放不下或条目数超上限时整体
 *             重置（旧条目全部失效，重置后仍放不下说明字形大于图集，
 *             返回 false 由调用方回退逐字形上传路径）。
 */
static bool xgpu_glyph_atlas_alloc(XGpuRenderBackend* self, int width,
                                   int height, int* outX, int* outY)
{
    if (width <= 0 || height <= 0 ||
        width > XGPU_RENDER_GLYPH_ATLAS_SIZE ||
        height > XGPU_RENDER_GLYPH_ATLAS_SIZE)
        return false;
    if (self->m_glyphCursorX + width > XGPU_RENDER_GLYPH_ATLAS_SIZE)
    {
        self->m_glyphCursorX = 0;
        self->m_glyphCursorY += self->m_glyphRowHeight;
        self->m_glyphRowHeight = 0;
    }
    if (self->m_glyphCursorY + height > XGPU_RENDER_GLYPH_ATLAS_SIZE ||
        XVector_size_base((XContainer*)&self->m_glyphEntries) >=
            XGPU_GLYPH_ATLAS_MAX_ENTRIES)
        xgpu_glyph_atlas_reset(self, false);
    if (self->m_glyphCursorX + width > XGPU_RENDER_GLYPH_ATLAS_SIZE)
    {
        self->m_glyphCursorX = 0;
        self->m_glyphCursorY += self->m_glyphRowHeight;
        self->m_glyphRowHeight = 0;
    }
    if (self->m_glyphCursorY + height > XGPU_RENDER_GLYPH_ATLAS_SIZE)
        return false;
    *outX = self->m_glyphCursorX;
    *outY = self->m_glyphCursorY;
    self->m_glyphCursorX += width;
    if (height > self->m_glyphRowHeight)
        self->m_glyphRowHeight = height;
    return true;
}

/**
 * @brief      在图集中查找键+尺寸完全匹配的条目。
 * @details    哈希索引快速路径（O(1)，XGPU_GLYPH_INDEX=0 或表未就绪时
 *             回退线性扫）：P-glyph-hash-index 2026-10-31——文本页每字形
 *             1-2 次查询 × 条目数（上限 8192，512² 图集实测可积千级）的
 *             线性扫是逐字形提交开销的主体，且随图集占用 O(N²) 恶化。
 *             哈希探测 64 步上限仅在病态聚集时触发，此时落入线性扫作
 *             权威判定（最坏退化为旧行为，绝不假阴性引发重复登记）。
 */
static const XGpuGlyphAtlasEntry* xgpu_glyph_atlas_find(
    const XGpuRenderBackend* self, uint64_t key, int width, int height)
{
    int i;
    int count = (int)XVector_size_base(
        (XContainer*)&self->m_glyphEntries);
    if (xgpu_glyph_index_requested() && self->m_glyphHash)
    {
        uint32_t widthHeight = ((uint32_t)width << 16) | (uint32_t)height;
        const XGpuGlyphHashSlot* slots = self->m_glyphHash;
        uint32_t slotI = xgpu_glyph_hash_of(key, widthHeight) &
                         (XGPU_GLYPH_HASH_SLOTS - 1u);
        uint32_t n;
        for (n = 0; n < 64; ++n)
        {
            const XGpuGlyphHashSlot* slot = &slots[slotI];
            if (!slot->m_widthHeight)
                return NULL; /* 空槽即止：无墓碑 ⇒ 本键不在表中。 */
            if (slot->m_key == key && slot->m_widthHeight == widthHeight)
                return (const XGpuGlyphAtlasEntry*)XVector_at_base(
                    &self->m_glyphEntries, (int64_t)slot->m_index);
            slotI = (slotI + 1u) & (XGPU_GLYPH_HASH_SLOTS - 1u);
        }
        /* 探测超限（理论不可达：负载 ≤0.5 且无删除）：继续线性扫权威
           判定，防假阴性导致同键重复登记。 */
    }
    for (i = 0; i < count; ++i)
    {
        const XGpuGlyphAtlasEntry* entry =
            (const XGpuGlyphAtlasEntry*)XVector_at_base(
                &self->m_glyphEntries, i);
        if (entry->m_key == key && entry->m_width == width &&
            entry->m_height == height)
            return entry;
    }
    return NULL;
}

/**
 * @brief      哈希登记新条目（push_back 成功后调用）。
 * @details    表惰性建立（首个条目触发 XCalloc）；分配失败静默保持
 *             线性回退——只损查询加速，不损正确性。表满理论不可达
 *             （条目上限 8192 < 槽 16384），防御性静默放弃本次登记。
 */
static void xgpu_glyph_hash_insert(XGpuRenderBackend* self, uint64_t key,
                                   uint32_t widthHeight, uint32_t index)
{
    XGpuGlyphHashSlot* slots;
    uint32_t i;
    uint32_t n;
    if (!xgpu_glyph_index_requested()) return;
    if (!self->m_glyphHash)
    {
        self->m_glyphHash = (XGpuGlyphHashSlot*)XCalloc_System(
            (size_t)XGPU_GLYPH_HASH_SLOTS, sizeof(XGpuGlyphHashSlot));
        if (!self->m_glyphHash) return;
    }
    slots = self->m_glyphHash;
    i = xgpu_glyph_hash_of(key, widthHeight) & (XGPU_GLYPH_HASH_SLOTS - 1u);
    for (n = 0; n < XGPU_GLYPH_HASH_SLOTS; ++n)
    {
        XGpuGlyphHashSlot* slot = &slots[i];
        if (!slot->m_widthHeight)
        {
            slot->m_key = key;
            slot->m_widthHeight = widthHeight;
            slot->m_index = index;
            return;
        }
        i = (i + 1u) & (XGPU_GLYPH_HASH_SLOTS - 1u);
    }
}

bool XGpuRenderBackend_glyphAtlasContains(const XGpuRenderBackend* self,
                                          uint64_t key, int width, int height)
{
    if (!XGpuRenderBackend_isValid(self)) return false;
    return xgpu_glyph_atlas_find(self, key, width, height) != NULL;
}

void XGpuRenderBackend_resetGlyphAtlas(XGpuRenderBackend* self)
{
    if (!self) return;
    xgpu_glyph_atlas_reset(self, true);
}

unsigned XGpuRenderBackend_glyphAtlasUploadCount(const XGpuRenderBackend* self)
{
    return self ? self->m_glyphUploads : 0u;
}

unsigned XGpuRenderBackend_glyphAtlasHitCount(const XGpuRenderBackend* self)
{
    return self ? self->m_glyphHits : 0u;
}

/** @brief XGPU_ATLAS_RESET_SAFE 环境开关（"0"=关，默认开）。
 *  @note  与驱动侧同名的安全变体配对：开启时命中重传失败不再沿用旧
 *         图集内容绘制（该槽位可能已被帧中重置重打包复用），回退
 *         drawAlphaBitmap 逐字形路径，保证"重置后旧 glyph 引用不悬空"。 */
static bool xgpu_atlas_reset_safe_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_ATLAS_RESET_SAFE");
        requested = value && *value &&
                            !(value[0] == '0' && value[1] == 0)
                        ? 1 : 0;
    }
    return requested != 0;
}

/* ==================== 生命周期 ==================== */

/**
 * @brief      通用会话创建：按类型取驱动操作表并创建驱动会话。
 * @param      window 目标窗口；NULL 表示离屏会话。
 * @param      width/height 渲染缓冲尺寸（像素）。
 * @return     新通用会话；驱动不支持或创建失败返回 NULL。
 */
/**
 * @brief      解析渲染驱动类型（XGUI_RENDER_BACKEND/XGPU_BACKEND）。
 * @details    [2026-11-23 用户定案] **缺省（未设置）= Vulkan 优先**：
 *             桌面默认走 Vulkan，创建失败由 xgpu_create_ex 有序回退
 *             OpenGL，再失败返回 NULL（上层软件光栅兜底）。
 *             显式值保持历史语义：`vulkan`=Vulkan；其余（gpu/opengl/1/
 *             true/on 等）仍=OpenGL——门禁与历史脚本用 `gpu` 表示 GL，
 *             逐位口径不变。`software` 在 requested() 层已短路为纯软件，
 *             不会走到本函数。
 */
static XGpuRenderDriverType xgpu_driver_type(void)
{
    const char* value = XSystem_environment("XGUI_RENDER_BACKEND");
    if (!value || !*value) value = XSystem_environment("XGPU_BACKEND");
    if (!value || !*value) return XGpuRenderDriver_Vulkan;
    if (xgpu_text_equals(value, "vulkan"))
        return XGpuRenderDriver_Vulkan;
    return XGpuRenderDriver_OpenGL;
}

/**
 * @brief      驱动会话创建（瞬时失败一次性内联重试）。
 * @details    GPU 冷启动攻坚：强杀残留场景下驱动收尾通常亚百毫秒级，
 *             首次 sessionCreate 可能瞬时失败——休眠一小段后重试一次，
 *             避免把瞬态放大为调用方的永久回退（探测/窗口缓存）。
 *             XGPU_SESSION_RETRY=0 时与旧口径逐字节一致（单次调用）。
 *             成功路径零额外开销（只在失败分支休眠/打印）。
 * @return     驱动会话；重试后仍失败返回 NULL（调用方按原失败路径处理）。
 */
static XGpuRenderDriverSession* xgpu_session_create_with_retry(
    const XGpuRenderDriverProcs* driver, XWindow* window, int width,
    int height)
{
    XGpuRenderDriverSession* session = driver->sessionCreate(window, width,
                                                             height);
    if (!session && xgpu_session_retry_requested())
    {
        XThread_msleep(XGPU_SESSION_RETRY_DELAY_MS);
        session = driver->sessionCreate(window, width, height);
        /* 罕见异常路径的常驻一行诊断（不受 XGPU_PROF 门控；经
           XERROR_PRINTF 走 XPrintf 输出栈，外部依赖约束 2.4）：定位
           「瞬态失败 vs 真坏环境」必须留下证据。 */
        XERROR_PRINTF(
                "[xgpu] session retry: %s (window=%p %dx%d)",
                session ? "recovered on 2nd attempt" : "failed twice",
                (void*)window, width, height);
    }
    return session;
}

static XGpuRenderBackend* xgpu_create_ex(XWindow* window, int width,
                                         int height)
{
    XGpuRenderBackend* self;
    const XGpuRenderDriverProcs* driver;
    XGpuRenderDriverType type = xgpu_driver_type();
    if (width <= 0 || height <= 0) return NULL;
    driver = XGpuRenderDriver_procs(type);
    if (!driver && type == XGpuRenderDriver_Vulkan)
    {
        /* 显式类型未实现/未编译：回退 OpenGL。 */
        type = XGpuRenderDriver_OpenGL;
        driver = XGpuRenderDriver_procs(type);
    }
    if (!driver || !driver->available) return NULL;
    self = (XGpuRenderBackend*)XCalloc_System(1u, sizeof(*self));
    if (!self) return NULL;
    XVector_init(&self->m_glyphEntries, sizeof(XGpuGlyphAtlasEntry), true);
    /* 装箱游标初值：XCalloc 的 0 会让首个字形落进图集顶部的白纹素带
       （驱动初始化写入、纯色 quad 的采样点）；初值/reset 值同源。 */
    self->m_glyphCursorY = XGPU_RENDER_GLYPH_ATLAS_WHITE_BAND;
    self->m_width = width;
    self->m_height = height;
    self->m_windowMode = window != NULL;
    self->m_window = window; /* [逐窗会话 2026-11-25] 归属窗键镜像（离屏 NULL）。 */
    self->m_driver = driver;
    self->m_driverType = type;
    self->m_session = xgpu_session_create_with_retry(driver, window, width,
                                                     height);
    if (!self->m_session && type == XGpuRenderDriver_Vulkan)
    {
        /* 有序回退：Vulkan 驱动创建失败 -> OpenGL -> software。 */
        driver = XGpuRenderDriver_procs(XGpuRenderDriver_OpenGL);
        if (!driver)
        {
            /* 错误返回路径先清理再返回（self 已分配）。 */
            XClassDeinit((XClass*)&self->m_glyphEntries);
            XFree_System(self);
            return NULL;
        }
        self->m_driver = driver;
        self->m_driverType = XGpuRenderDriver_OpenGL;
        self->m_session = xgpu_session_create_with_retry(driver, window,
                                                         width, height);
    }
    if (!self->m_session)
    {
        XClassDeinit((XClass*)&self->m_glyphEntries);
        XFree_System(self);
        return NULL;
    }
    self->m_valid = true;
    g_xgpuLastDriverType = self->m_driverType;
    g_xgpuLastDriverTypeValid = true;
    return self;
}


XGpuRenderBackend* XGpuRenderBackend_create(int width, int height)
{
    return xgpu_create_ex(NULL, width, height);
}

XGpuRenderBackend* XGpuRenderBackend_createForWindow(XWindow* window,
                                                     int width, int height)
{
    return xgpu_create_ex(window, width, height);
}

void XGpuRenderBackend_addRequestedOverride(bool on)
{
    /* -1→0/1 的覆盖写入即生效（requested 下次调用读覆盖值）。 */
    g_xgpuRequestedOverride = on ? 1 : 0;
    g_xgpuRequested = g_xgpuRequestedOverride;
}

bool XGpuRenderBackend_probeAvailable(void)
{
    /* 进程内缓存：探测有一次性成本（离屏 1x1 窗口 + GL 上下文创建）。 */
    static int probed = -1;   /**< -1 未探测；0/1 已定论（0=永久不可用）。 */
    static int failCount = 0; /**< 累计失败次数（瞬时失败预算，见下）。 */
    bool available;
    if (probed >= 0) return probed != 0;
    {
        /* 1x1 离屏会话试创建：sessionCreate 内部完成各后端的就绪校验
           （Vulkan：实例/物理设备/设备/管线；GL：makeCurrent + 核心函数
           加载 + FBO/纹理完整性）。按缺省顺序 **Vulkan → OpenGL** 尝试，
           任一成功即判本机有可用 GPU；全部失败判定无可用 GPU——探测会话
           随即销毁，不留资源。成功后销毁探测会话；正式渲染会话由宿主
           流程另行创建。（create 内部在 XGPU_SESSION_RETRY 口径下自带
           一次内联重试，已经吸收亚百毫秒级瞬态。） */
        XGpuRenderBackend* probe = XGpuRenderBackend_create(1, 1);
        available = XGpuRenderBackend_isValid(probe);
        if (probe) XGpuRenderBackend_destroy(probe);
    }
    if (available)
    {
        probed = 1;
    }
    else
    {
        ++failCount;
        /* 冷启动攻坚：强杀残留短窗内的探测失败是瞬时现象，预算内不永久
           写死——下次调用重探；预算耗尽（XGPU_PROBE_MAX_FAILURES）或
           XGPU_SESSION_RETRY=0 时按旧口径永久缓存失败（真坏环境有界，
           不会死循环烧探测成本）。 */
        if (!(xgpu_session_retry_requested() &&
              failCount < XGPU_PROBE_MAX_FAILURES))
            probed = 0;
    }
    return available;
}

void XGpuRenderBackend_destroy(XGpuRenderBackend* self)
{
    if (!self) return;
    /* [逐窗会话 teardown 2026-11-26] 销毁即清 painter 帧表本会话槽位
       （悬挂 backend 指针/残留 windowMode 槽 = UAF 读 + 离屏通道被
       永久封死）。单漏斗覆盖：release 立即销毁、acquire 陈旧销毁、
       shutdown 遍历、离屏/探测会话销毁（后三类本无槽，扫描即空转）。
       在会话拆除前清（指针还可比对），定义于 XPainter.c（本文件顶部
       已有同族跨编译单元声明先例）。 */
    XPainter_forgetFrameSlots(self);
    if (self->m_driver && self->m_session)
        self->m_driver->sessionDestroy(self->m_session);
    if (self->m_glyphHash)
        XFree_System(self->m_glyphHash);
    XClassDeinit((XClass*)&self->m_glyphEntries);
    XFree_System(self);
}

bool XGpuRenderBackend_isWindowMode(const XGpuRenderBackend* self)
{
    return self && self->m_valid && self->m_windowMode;
}

XGpuRenderDriverType XGpuRenderBackend_driverType(
        const XGpuRenderBackend* self)
{
    return self ? self->m_driverType : XGpuRenderDriver_OpenGL;
}

bool XGpuRenderBackend_isValid(const XGpuRenderBackend* self)
{
    return self && self->m_valid && self->m_driver && self->m_session;
}

int XGpuRenderBackend_width(const XGpuRenderBackend* self)
{ return XGpuRenderBackend_isValid(self) ? self->m_width : 0; }

int XGpuRenderBackend_height(const XGpuRenderBackend* self)
{ return XGpuRenderBackend_isValid(self) ? self->m_height : 0; }

/* ==================== 帧控制与原语 ==================== */

bool XGpuRenderBackend_beginFrameImage(XGpuRenderBackend* self,
                                       const XImage* initialImage)
{
    if (!XGpuRenderBackend_isValid(self)) return false;
    xgpu_prof_frame_tick(self, self->m_windowMode);
    return self->m_driver->beginFrame(self->m_session, initialImage);
}

bool XGpuRenderBackend_beginFrame(XGpuRenderBackend* self)
{ return XGpuRenderBackend_beginFrameImage(self, NULL); }

void XGpuRenderBackend_clear(XGpuRenderBackend* self, uint32_t argb)
{
    if (!XGpuRenderBackend_isValid(self)) return;
    self->m_driver->clear(self->m_session, argb);
}

void XGpuRenderBackend_setClipRect(XGpuRenderBackend* self, const XRect* rect)
{
    if (!XGpuRenderBackend_isValid(self)) return;
    self->m_driver->setClipRect(self->m_session, rect);
}

bool XGpuRenderBackend_fillRect(XGpuRenderBackend* self, const XRect* rect,
                                uint32_t color, float opacity, bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !rect || rect->width <= 0 ||
        rect->height <= 0)
        return false;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    xgpu_sync_upload_if_requested(self);
    {
        uint64_t profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
        bool primitiveOk = self->m_driver->fillRect(self->m_session, rect,
                                                    color, opacity,
                                                    sourceOver);
        if (xgpu_prof_requested())
            g_xgpuProf.m_fillRectUs += xgpu_prof_now_us() - profT0;
        ++g_xgpuProf.m_fillRectCount;
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawRectBatch(XGpuRenderBackend* self,
                                     const XRect* rects,
                                     const uint32_t* colors, int count,
                                     uint32_t color, bool sourceOver)
{
    uint64_t profT0;
    bool ok;
    if (!XGpuRenderBackend_isValid(self) || !rects || count <= 0)
        return false;
    if (!self->m_driver->drawRectBatch) return false;
    xgpu_sync_upload_if_requested(self);
    profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
    ok = self->m_driver->drawRectBatch(self->m_session, rects, colors, count,
                                       color, sourceOver);
    if (xgpu_prof_requested())
        g_xgpuProf.m_fillRectUs += xgpu_prof_now_us() - profT0;
    g_xgpuProf.m_fillRectCount += (unsigned)count;
    xgpu_sync_readback_if_requested(self);
    return ok;
}

bool XGpuRenderBackend_drawImage(XGpuRenderBackend* self, const XImage* image,
                                 int x, int y, int width, int height,
                                 float opacity, bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !image || width <= 0 || height <= 0)        return false;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    if (XImage_width(image) != width || XImage_height(image) != height)
        return false;
    xgpu_sync_upload_if_requested(self);
    {
        uint64_t profT0 = xgpu_prof_requested()
                              ? xgpu_prof_now_us()
                              : 0;
        bool primitiveOk = self->m_driver->drawImage(self->m_session, image,
                                                     x, y, width, height,
                                                     opacity, sourceOver);
        if (xgpu_prof_requested())
        {
            g_xgpuProf.m_drawImageUs += xgpu_prof_now_us() - profT0;
            ++g_xgpuProf.m_drawImageCount;
        }
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawImageUv(XGpuRenderBackend* self,
                                   const XImage* image, int x, int y,
                                   int width, int height, float u0, float v0,
                                   float u1, float v1, float opacity,
                                   bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !image || width <= 0 ||
        height <= 0)
        return false;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    if (XImage_width(image) <= 0 || XImage_height(image) <= 0)
        return false;
    if (!self->m_driver->drawImageUv)
        return false; /* 驱动未实现：调用方回退软件路径。 */
    xgpu_sync_upload_if_requested(self);
    {
        bool primitiveOk = self->m_driver->drawImageUv(
            self->m_session, image, x, y, width, height, u0, v0, u1, v1,
            opacity, sourceOver);
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawImageUvSmooth(XGpuRenderBackend* self,
                                         const XImage* image, int x, int y,
                                         int width, int height, float u0,
                                         float v0, float u1, float v1,
                                         float opacity, bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !image || width <= 0 ||
        height <= 0)
        return false;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    if (XImage_width(image) <= 0 || XImage_height(image) <= 0)
        return false;
    if (!self->m_driver->drawImageUvSmooth) return false;
    xgpu_sync_upload_if_requested(self);
    {
        bool primitiveOk = self->m_driver->drawImageUvSmooth(
            self->m_session, image, x, y, width, height, u0, v0, u1, v1,
            opacity, sourceOver);
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawImageRegion(XGpuRenderBackend* self,
                                       const XImage* image, int srcX,
                                       int srcY, int srcW, int srcH,
                                       int dstX, int dstY, float opacity,
                                       bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !image || srcW <= 0 ||
        srcH <= 0)
        return false;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    if (srcX < 0 || srcY < 0 || srcX + srcW > XImage_width(image) ||
        srcY + srcH > XImage_height(image))
        return false;
    if (!self->m_driver->drawImageRegion)
        return false; /* 驱动未实现：调用方回退整幅路径。 */
    xgpu_sync_upload_if_requested(self);
    {
        bool primitiveOk = self->m_driver->drawImageRegion(
            self->m_session, image, srcX, srcY, srcW, srcH, dstX, dstY,
            opacity, sourceOver);
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawGradientAlpha(XGpuRenderBackend* self,
                                         const unsigned char* coverage,
                                         int width, int height, int x, int y,
                                         const unsigned char* lutPremul,
                                         int lutAxis, float opacity,
                                         bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !coverage || width <= 0 ||
        height <= 0 || !lutPremul)
        return false;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    if (!self->m_driver->drawGradientAlpha)
        return false; /* 驱动未实现：调用方回退软件路径。 */
    xgpu_sync_upload_if_requested(self);
    {
        bool primitiveOk = self->m_driver->drawGradientAlpha(
            self->m_session, coverage, width, height, x, y, lutPremul,
            lutAxis, opacity, sourceOver);
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawAlphaBitmap(XGpuRenderBackend* self,
                                       const uint8_t* alpha, int width,
                                       int height, int stride, int x, int y,
                                       uint32_t color, float opacity,
                                       bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !alpha || width <= 0 ||
        height <= 0 || stride < width)
        return false;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    xgpu_sync_upload_if_requested(self);
    {
        bool primitiveOk = self->m_driver->drawAlphaBitmap(
            self->m_session, alpha, width, height, stride, x, y, color,
            opacity, sourceOver);
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawGlyphAlpha(XGpuRenderBackend* self,
                                      uint64_t key, int width, int height,
                                      const uint8_t* alpha, int stride,
                                      int x, int y, uint32_t color,
                                      float opacity, bool sourceOver)
{
    const XGpuGlyphAtlasEntry* entry;
    uint32_t premulColor;
    unsigned colorA;
    xgpu_sync_upload_if_requested(self);
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    /* 覆盖图必须紧凑（stride == width）：图集子矩形上传按紧凑布局。
       painter 侧两条字形路径的缓冲均为自分配紧凑布局，恒满足。 */
    if (!XGpuRenderBackend_isValid(self) || width <= 0 ||
        height <= 0 || stride != width)
        return false;
    /* 单次查询两用：命中取条目；alpha==NULL 且未命中即「备忘确认在
       图集、条目却缺失」的契约失败（原实现校验+取条目两次线性扫，
       P-glyph-hash-index 2026-10-31 收敛为一次）。 */
    entry = xgpu_glyph_atlas_find(self, key, width, height);
    if (!entry && !alpha)
        return false;
    /* alpha 非空 = 调用方提供了新鲜覆盖图数据（含非 AA 二值钳位）。
       命中图集缓存时仍需重新上传——图集可能存有旧的未钳位内容
       （实测铁证：非 AA 边缘 0x1b 残留导致 "disabling text
       antialiasing restores hard edge" 失败）。 */
    if (entry && alpha)
    {
        if (!self->m_driver->glyphAtlasUpload(self->m_session, alpha,
                                              width, height, entry->m_x,
                                              entry->m_y))
        {
            /* 命中重传失败：安全变体下不画旧图集内容（槽位可能已被
               重置重打包复用），回退逐字形上传路径；命中计数保持。 */
            ++self->m_glyphHits;
            if (xgpu_atlas_reset_safe_requested())
                return XGpuRenderBackend_drawAlphaBitmap(
                    self, alpha, width, height, stride, x, y, color,
                    opacity, sourceOver);
        }
    }
    if (!entry)
    {
        int atlasX = 0;
        int atlasY = 0;
        /* 超出图集能力的字形（大于图集或分配失败）回退逐字形上传路径。 */
        if (!xgpu_glyph_atlas_alloc(self, width, height, &atlasX, &atlasY))
            return XGpuRenderBackend_drawAlphaBitmap(
                self, alpha, width, height, stride, x, y, color, opacity,
                sourceOver);
        if (!self->m_driver->glyphAtlasUpload(self->m_session, alpha,
                                              width, height, atlasX, atlasY))
            return false;
        {
            /* 容量与倍增扩容交给 XVector（容器优先，禁手工裸数组扩容）；
               走 push_back 的倍增扩容路径，与旧容量翻倍口径一致。 */
            XGpuGlyphAtlasEntry stored;
            stored.m_key = key;
            stored.m_width = width;
            stored.m_height = height;
            stored.m_x = atlasX;
            stored.m_y = atlasY;
            if (!XVector_push_back_1_base(&self->m_glyphEntries, &stored))
                return false;
            /* 哈希登记（下标存取：XVector 扩容搬移不影响）。 */
            xgpu_glyph_hash_insert(
                self, key,
                ((uint32_t)width << 16) | (uint32_t)height,
                (uint32_t)XVector_size_base(
                    (XContainer*)&self->m_glyphEntries) - 1u);
            entry = (const XGpuGlyphAtlasEntry*)XVector_at_base(
                &self->m_glyphEntries,
                (int64_t)XVector_size_base(
                    (XContainer*)&self->m_glyphEntries) - 1);
        }
        ++self->m_glyphUploads;
    }
    else
        ++self->m_glyphHits;
    /* 绘制期预乘：modulate 乘法把透明度折入预乘颜色的 alpha。 */
    colorA = (unsigned)((color >> 24) & 0xffu);
    colorA = (unsigned)(colorA * (unsigned)(opacity * 255.0f + 0.5f) +
                        127u) / 255u;
    premulColor = ((uint32_t)colorA << 24) |
                  ((uint32_t)xgpu_mul255_scalar((color >> 16) & 0xffu,
                                                colorA) << 16) |
                  ((uint32_t)xgpu_mul255_scalar((color >> 8) & 0xffu,
                                                colorA) << 8) |
                  (uint32_t)xgpu_mul255_scalar(color & 0xffu, colorA);
    xgpu_sync_upload_if_requested(self);
    {
        uint64_t profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
        bool drawOk = self->m_driver->glyphAtlasDraw(
            self->m_session, entry->m_x, entry->m_y, width, height,
            x, y, premulColor, sourceOver);
        if (xgpu_prof_requested())
            g_xgpuProf.m_glyphQuadUs += xgpu_prof_now_us() - profT0;
        ++g_xgpuProf.m_glyphQuadCount;
        xgpu_sync_readback_if_requested(self);
        return drawOk;
    }
}

bool XGpuRenderBackend_drawSolidQuad(XGpuRenderBackend* self, float x1,
                                     float y1, float x2, float y2, float x3,
                                     float y3, float x4, float y4,
                                     uint32_t premulColor, bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self)) return false;
    xgpu_sync_upload_if_requested(self);
    {
        uint64_t profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
        bool primitiveOk = self->m_driver->drawSolidQuad(
            self->m_session, x1, y1, x2, y2, x3, y3, x4, y4, premulColor,
            sourceOver);
        if (xgpu_prof_requested())
            g_xgpuProf.m_solidQuadUs += xgpu_prof_now_us() - profT0;
        ++g_xgpuProf.m_solidQuadCount;
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_drawAaLine(XGpuRenderBackend* self, float x0, float y0,
                                  float x1, float y1, float halfWidth,
                                  int capStyle, uint32_t premulColor,
                                  bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self)) return false;
    if (!self->m_driver->drawAaLine) return false; /* 可选能力（VK 未接）。 */
    return self->m_driver->drawAaLine(self->m_session, x0, y0, x1, y1,
                                      halfWidth, capStyle, premulColor,
                                      sourceOver);
}

/* ==================== 渲染到纹理（渲染目标栈薄转发） ==================== */

/* 能力判据=三个条目齐备：缺一即视为不支持（Vulkan 本轮三项全 NULL），
   调用方据此保持既有直绘路径，包装层不做任何「尽力而为」的半支持。 */
bool XGpuRenderBackend_supportsRenderTargets(const XGpuRenderBackend* self)
{
    if (!XGpuRenderBackend_isValid(self)) return false;
    return self->m_driver->pushRenderTarget &&
           self->m_driver->popRenderTarget &&
           self->m_driver->drawRenderTarget;
}

bool XGpuRenderBackend_pushRenderTarget(XGpuRenderBackend* self, int width,
                                        int height,
                                        XGpuRenderTargetId reuseId,
                                        XGpuRenderTargetId* outTargetId)
{
    bool ok;
    if (outTargetId) *outTargetId = XGPU_RENDER_TARGET_NONE;
    if (!XGpuRenderBackend_isValid(self) || !outTargetId || width <= 0 ||
        height <= 0)
        return false;
    if (!self->m_driver->pushRenderTarget)
        return false; /* 驱动未实现：调用方保持既有直绘路径。 */
    /* 同步调试模式的目标尺寸已变：先冲一次同步上传/读回，让宿主图像与
       新目标的既有内容对齐（未开 SYNC 时两个钩子零成本）。 */
    xgpu_sync_upload_if_requested(self);
    ok = self->m_driver->pushRenderTarget(self->m_session, width, height,
                                          reuseId, outTargetId);
    if (!ok)
    {
        *outTargetId = XGPU_RENDER_TARGET_NONE;
        return false;
    }
    ++self->m_renderTargetDepth;
    return true;
}

bool XGpuRenderBackend_popRenderTarget(XGpuRenderBackend* self)
{
    if (!XGpuRenderBackend_isValid(self)) return false;
    if (!self->m_driver->popRenderTarget)
        return false; /* 驱动未实现：无栈可弹。 */
    if (!self->m_driver->popRenderTarget(self->m_session))
        return false;
    if (self->m_renderTargetDepth > 0) --self->m_renderTargetDepth;
    return true;
}

int XGpuRenderBackend_renderTargetDepth(const XGpuRenderBackend* self)
{
    return self ? self->m_renderTargetDepth : 0;
}

bool XGpuRenderBackend_drawRenderTarget(XGpuRenderBackend* self,
                                        XGpuRenderTargetId targetId, int x,
                                        int y, int width, int height,
                                        float opacity, bool sourceOver)
{
    if (!XGpuRenderBackend_isValid(self) || !targetId || width <= 0 ||
        height <= 0)
        return false;
    if (!self->m_driver->drawRenderTarget)
        return false; /* 驱动未实现：调用方回退软件/直绘。 */
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    xgpu_sync_upload_if_requested(self);
    {
        uint64_t profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
        bool primitiveOk = self->m_driver->drawRenderTarget(
            self->m_session, targetId, x, y, width, height, opacity,
            sourceOver);
        if (xgpu_prof_requested())
            g_xgpuProf.m_drawImageUs += xgpu_prof_now_us() - profT0;
        ++g_xgpuProf.m_drawImageCount;
        xgpu_sync_readback_if_requested(self);
        return primitiveOk;
    }
}

bool XGpuRenderBackend_readback(XGpuRenderBackend* self, XImage* target)
{
    uint64_t profT0;
    if (!XGpuRenderBackend_isValid(self) || !target ||
        XImage_width(target) != self->m_width ||
        XImage_height(target) != self->m_height)
        return false;
    profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
    {
        bool ok = self->m_driver->readback(self->m_session, target);
        if (xgpu_prof_requested())
        {
            g_xgpuProf.m_readbackUs += xgpu_prof_now_us() - profT0;
            ++g_xgpuProf.m_readbackCount;
        }
        return ok;
    }
}

bool XGpuRenderBackend_readbackRect(XGpuRenderBackend* self, XImage* target,
                                    int x, int y, int width, int height)
{
    uint64_t profT0;
    bool ok;
    if (!XGpuRenderBackend_isValid(self) || !target ||
        XImage_width(target) != self->m_width ||
        XImage_height(target) != self->m_height)
        return false;
    /* 越界钳位（驱动侧双重防护）：负/超界部分裁剪到会话范围内；钳位后
       为空 = 无事可做，按成功返回（调用方不做整帧回退）。 */
    if (x < 0) { width += x; x = 0; }
    if (y < 0) { height += y; y = 0; }
    if (width > self->m_width - x) width = self->m_width - x;
    if (height > self->m_height - y) height = self->m_height - y;
    if (width <= 0 || height <= 0) return true;
    /* 活动驱动非 GL 表（回退 vulkan/未来其它驱动）无直连入口：返回
       false 让调用方回退整帧 readback，语义等价旧路径。 */
    if (self->m_driver != XGpuRenderDriver_procs(XGpuRenderDriver_OpenGL))
        return false;
    profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
    ok = XGpuRenderDriver_gl_readbackRect(self->m_session, target,
                                          x, y, width, height);
    if (xgpu_prof_requested())
    {
        /* 计入与 readback 同一累加器：[xgpu-prof] 的 readback 均值
           反映的就是呈现链真实读回成本（新旧通道同口径可比）。 */
        g_xgpuProf.m_readbackUs += xgpu_prof_now_us() - profT0;
        ++g_xgpuProf.m_readbackCount;
    }
    return ok;
}

void XGpuRenderBackend_endFrame(XGpuRenderBackend* self)
{
    if (!XGpuRenderBackend_isValid(self)) return;
    self->m_driver->endFrame(self->m_session);
}

/* ==================== 窗口直通上屏（阶段 2） ==================== */

bool XGpuRenderBackend_presentToWindow(XGpuRenderBackend* self)
{
    uint64_t profT0;
    bool ok;
    if (!XGpuRenderBackend_isValid(self) || !self->m_windowMode)
        return false;
    profT0 = xgpu_prof_requested() ? xgpu_prof_now_us() : 0;
    ok = self->m_driver->presentToWindow(self->m_session);
    if (xgpu_prof_requested())
    {
        g_xgpuProf.m_presentUs += xgpu_prof_now_us() - profT0;
        ++g_xgpuProf.m_presentCount;
    }
    return ok;
}

#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */

#endif /* XGUI_ON */
