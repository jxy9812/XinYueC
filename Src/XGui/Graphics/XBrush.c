/******************************************************************************
 * @file       XBrush.c
 * @brief      画刷值类型实现（对标 Qt 6.8 QBrush）。
 * @details    采用进程级驻留池：相同描述只存一份，XBrush 仅持 8 字节只读
 *             句柄。语义等价 QBrush 隐式共享的**数据共享面**
 *             （QBrushData::ref，qbrush.cpp:550-600 的 detach）。
 *             B5（key=brushcontract）起纹理归属池带 **copy/release 契约**：
 *             XBrush_copy（赋值：释放旧份额 + retain 新份额）、
 *             XBrush_deinit（析构：release）与各 setter 的 detach 维护条目
 *             计数；裸赋值/按值传参/返回值是**借用**（不记账）。
 *             XBrush_texturePoolTrim 只回收计数归零且未钉住的条目；
 *             登记分配失败时会自动 Trim 重试（生产消费点）。模型与判据
 *             见 XBrush.h 文件头「copy/release 契约 + Trim」。
 *             三张池表（画刷数据 / 渐变 / 纹理归属）的块指针表都按需倍增，
 *             **没有条目硬上限**：旧实现池满时「回落复用最后一条」，会让
 *             第 N+1 种内容静默串用第 N 种的载荷（纹理即串图），已移除。
 *             纹理另有归属池，按「来源身份 + 内容指纹」去重：同一条纹理
 *             反复设置只留一份只读副本（见 xbrush_own_pixmap）。
 *             Qt 侧对应实现：QBrushData 引用计数 + QTexturedBrushData
 *             纹理槽 + QBrush::detach（qbrush.cpp:151-200、550-600、
 *             726-784）。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XBrush.h"

#if XGUI_ON

#include <string.h>
#include <limits.h> /* INT_MAX：块表容量倍增的上界保护。 */
#include <stddef.h> /* offsetof：载荷指针反解归属条目（Trim/resolve）。 */
#include "XMemory.h"
#include "XPainter.h"
#include "XGradient.h"
#include "XPixmap.h"
#include "XCryptographicHash.h" /* XImage 内容指纹复用框架 XxHash64。 */

/* ==================== 可增长块表（三张池表共用） ==================== */

/** @brief 块表初始容量（块数）；之后按需倍增，无上限。 */
#define XBRUSH_TABLE_MIN_CHUNKS 4

/**
 * @brief 池表骨架：块指针表（可扩容）+ 已分配块数 + 表容量。
 * @details 只对**块指针表**做 XRealloc_System；每块内存独立申请、地址
 *          永不移动 ⇒ 表扩容不会让已经发出去的条目指针（画刷句柄、
 *          XBrush_texture 的借用指针）失效。旧实现用固定长度数组
 *          （XBRUSH_MAX_*_CHUNKS）硬限容，池满后回落复用最后一条 ⇒
 *          第 N+1 种内容静默串用第 N 种的载荷。
 * @note      块本身进程级常驻：块永不逐条释放（**条目载荷**可由
 *            XBrush_texturePoolTrim 释放并进入空闲槽，块内存不回收）；
 *            扩容单调增长，代价 O(块数）。
 * @note      为什么不用框架 XVector（铁律「框架有的绝不手搓」的例外说明）：
 *            ① 任务书对这里的实现口径明确放行「块指针表改为可增长（倍增；
 *               用 XMalloc_System/XRealloc 或框架容器）」；
 *            ② XVector 是 XClass/XContainer 值容器（XVector.h:104
 *               `XVector_init(typeSize,useCow)`，扩容/访问经 vtable +
 *               COW detach 分派，块大小按 VECTORNUM 起步），而本表是
 *               **进程级常驻、永不 deinit、只增不减**的裸指针槽位表，
 *               且被 paint 路径上的 setTexture 高频访问——套 XVector 会把
 *               vtable 分派与 detach 判定带进热路径，还拿不到任务书要求的
 *               「倍增」增长率；③ 本表从不把内部指针发出去（发出去的是
 *               各块的条目指针，块地址稳定），没有容器语义需求。
 */
typedef struct XBrushChunkTable
{
    void** m_chunks;   /**< 块指针表；容量 m_capacity 项，未补块槽位为 NULL。 */
    int m_count;       /**< 已分配块数（前 m_count 项有效）。 */
    int m_capacity;    /**< 块指针表容量（0=未分配）。 */
} XBrushChunkTable;

/**
 * @brief 把块表容量扩到至少 need 块（倍增；失败时原表保持有效）。
 * @param t 目标块表；NULL 返回 false。
 * @param need 需要的块数（≥1）。
 * @return 成功返回 true；分配失败返回 false——XRealloc_System 失败时旧
 *         块仍有效，表保持原容量，调用方按「取条目失败」处理（不回落）。
 */
static bool xbrush_table_reserve(XBrushChunkTable* t, int need)
{
    int cap;
    size_t oldBytes;
    size_t newBytes;
    void** grown;
    if (!t || need < 1) return false;
    if (need <= t->m_capacity) return true;
    cap = t->m_capacity > 0 ? t->m_capacity : XBRUSH_TABLE_MIN_CHUNKS;
    while (cap < need) {
        if (cap > INT_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    oldBytes = sizeof(void*) * (size_t)t->m_capacity;
    newBytes = sizeof(void*) * (size_t)cap;
    grown = (void**)XRealloc_System(t->m_chunks, newBytes);
    if (!grown) return false; /* 契约：失败时原块保持有效。 */
    /* realloc 的新区内容未定义：新增槽位清零，保证「未补块」可判。 */
    XMemset((char*)grown + oldBytes, 0, newBytes - oldBytes);
    t->m_chunks = grown;
    t->m_capacity = cap;
    return true;
}

/**
 * @brief 取第 chunkIndex 块的块首地址（按需补块并整块清零）。
 * @details 缺口按序补齐：m_count 始终等于「第一块未补的块号」，故不存在
 *          中间为 NULL 的块（NULL 只可能出现在 realloc 后的未补槽位）。
 * @param t 目标块表；NULL 返回 NULL。
 * @param chunkIndex 块号（≥0）。
 * @param chunkBytes 每块字节数（>0）。
 * @return 块首地址；OOM 返回 NULL 且已补的块保持有效。
 */
static void* xbrush_table_chunk(XBrushChunkTable* t, int chunkIndex,
                                size_t chunkBytes)
{
    int i;
    void* chunk;
    if (!t || chunkIndex < 0 || chunkBytes == 0) return NULL;
    if (chunkIndex < t->m_count) return t->m_chunks[chunkIndex];
    if (!xbrush_table_reserve(t, chunkIndex + 1)) return NULL;
    for (i = t->m_count; i <= chunkIndex; ++i) {
        chunk = XMalloc_System(chunkBytes);
        if (!chunk) return NULL;
        /* 整块清零：条目必须有确定初值（MSVC /RTC1 下读栈垃圾即崩），
         * 且「未登记槽位」可判。 */
        XMemset(chunk, 0, chunkBytes);
        t->m_chunks[i] = chunk;
        t->m_count = i + 1;
    }
    return t->m_chunks[chunkIndex];
}

/* ==================== 画刷数据驻留池 ==================== */

/** @brief 画刷数据池每块条目数（块数按需倍增，无硬上限）。 */
#define XBRUSH_CHUNK_SIZE 64

/** @brief 画刷共享数据块（只读；池拥有）。 */
typedef struct XBrushData
{
    uint8_t m_style;              /**< XBrushStyle。 */
    uint8_t m_reserved[3];        /**< 对齐填充。 */
    uint32_t m_argb;              /**< 颜色 ARGB32 快照（比较/不透明判定用）。 */
    XColor m_color;               /**< 原始颜色（保留色域/精度）。 */
    const XGradient* m_gradient;  /**< 渐变（池内只读副本；NULL 表示无）。 */
    const XPixmap* m_texture;     /**< 纹理（纹理池条目载荷；NULL 表示无）。 */
    const XImage* m_textureImage; /**< 纹理图像（池内拥有副本载荷；NULL 表示无）。 */
    XBrushTransform m_transform;  /**< 变换（默认单位阵）。 */
    /* —— B5（key=brushcontract）尾部追加：纹理池条目的身份快照 ——
     * 句柄拷贝不经钩子 ⇒ 条目计数挂不到句柄上（见 XBrush.h 文件头
     * 「显式引用计数 + Trim」）。这里快照「条目内容指纹 + 槽位世代」：
     * 指纹让同内容描述跨 Trim 稳定复用；世代让**被回收后槽位复用**的
     * 陈旧句柄在读取时判定失效（XBrush_texture/textureImage 返回 NULL），
     * 绝不把新载荷误当旧纹理。 */
    uint64_t m_texFp;             /**< 纹理内容指纹（0=无纹理）。 */
    uint64_t m_texImgFp;          /**< 纹理图像内容指纹（0=无）。 */
    uint32_t m_textureGen;        /**< 纹理条目槽位世代（0=无）。 */
    uint32_t m_textureImageGen;   /**< 纹理图像条目槽位世代（0=无）。 */
} XBrushData;

static XBrushChunkTable g_brushTable; /**< 画刷数据块表。 */
static int g_brushPoolCount = 0;      /**< 已登记画刷条目数。 */

/** @brief 渐变拷贝池（块式增长；池拥有，调用方可释放源对象）。 */
#define XBRUSH_GRAD_CHUNK 16

static XBrushChunkTable g_gradTable; /**< 渐变块表。 */
static int g_gradCount = 0;          /**< 已登记渐变条目数。 */

/** @brief 取第 index 条渐变条目（按需分配块）。 */
static XGradient* xbrush_grad_slot(int index)
{
    XGradient* chunk;
    if (index < 0) return NULL;
    chunk = (XGradient*)xbrush_table_chunk(&g_gradTable,
                                           index / XBRUSH_GRAD_CHUNK,
                                           sizeof(XGradient) * XBRUSH_GRAD_CHUNK);
    if (!chunk) return NULL;
    return &chunk[index % XBRUSH_GRAD_CHUNK];
}

/** @brief 纹理归属池（块式增长；池拥有副本，调用方可释放源对象）。
 * @details 条目按「载荷种类 + 身份/内容」去重，value = 池内只读副本
 *          （XPixmap 或 XImage 结构体内嵌，副本像素数据与来源 COW 共享）。
 *          生存期由**显式引用计数** m_refs 决定（B5 key=brushcontract）：
 *          XBrush 句柄拷贝不可见 ⇒ 借用不增计数，存储点经
 *          XBrush_texturePoolRetainBrush/ReleaseBrush 显式配对；
 *          XBrush_texturePoolTrim 只回收 m_refs==0 的活跃条目（模型与
 *          判据见 XBrush.h 文件头）。块指针表按需倍增：多种纹理各占一条，
 *          绝不回落复用。
 */
#define XBRUSH_TEX_CHUNK 16

/** @brief 纹理条目载荷种类（FREE=空闲槽，可被下次登记复用）。 */
enum
{
    XBRUSH_TEX_KIND_FREE = 0,   /**< 空闲槽（载荷已 deinit）。 */
    XBRUSH_TEX_KIND_PIXMAP = 1, /**< m_owned 有效（XPixmap 纹理）。 */
    XBRUSH_TEX_KIND_IMAGE = 2   /**< m_image 有效（XImage 纹理图像）。 */
};

typedef struct XBrushTextureEntry
{
    const XPixmap* m_src;    /**< 来源指针（身份键①；图像条目恒 NULL）。 */
    int64_t m_srcKey;        /**< 来源平台数据序列号（身份键②；alter 后变）。 */
    uint64_t m_fingerprint;  /**< 内容指纹（身份键③；0=不入池）。 */
    XPixmap m_owned;         /**< 池内 XPixmap 副本（KIND_PIXMAP）。 */
    XImage m_image;          /**< 池内 XImage 副本（KIND_IMAGE）。 */
    uint32_t m_generation;   /**< 槽位世代（每次登记/回收 +1；0=从未用）。 */
    uint32_t m_refs;         /**< copy/release 引用计数（所有者句柄数）。 */
    uint32_t m_pins;         /**< 钉住计数（值语义容器：永不撤销、免于 Trim）。 */
    uint8_t m_kind;          /**< XBRUSH_TEX_KIND_*。 */
    uint8_t m_reserved[3];   /**< 保留/对齐填充（块分配时整块清零）。 */
} XBrushTextureEntry;

static XBrushChunkTable g_texTable;     /**< 纹理归属块表。 */
static int g_texCount = 0;              /**< 曾分配的槽位数（含空闲槽）。 */
static int g_texFreeCount = 0;          /**< 其中空闲槽位数（Trim 产物）。 */
static int g_texLiveCount = 0;          /**< 活跃条目数（KIND != FREE）。 */
static int g_texPixmapCount = 0;        /**< 活跃 XPixmap 载荷条目数。 */
static int g_texImageCount = 0;         /**< 活跃 XImage 载荷条目数。 */
static int g_texRetainedCount = 0;      /**< m_refs>0 的活跃条目数。 */
static int g_texPinnedCount = 0;        /**< m_pins>0 的活跃条目数。 */
static uint64_t g_texDedupeHits = 0;    /**< 命中已有条目的设置次数（诊断用）。 */
static uint64_t g_texAcquireCalls = 0;  /**< copy/deinit 记账 +1 累计次数。 */
static uint64_t g_texDisposeCalls = 0;  /**< copy/deinit 记账 -1 累计次数。 */
static uint64_t g_texTrimReclaims = 0;  /**< Trim 累计回收条数。 */
static uint64_t g_texAutoTrimCalls = 0; /**< 分配失败触发的自动 Trim 次数。 */

/** @brief 取第 index 条纹理归属条目（按需分配块）。 */
static XBrushTextureEntry* xbrush_tex_slot(int index)
{
    XBrushTextureEntry* chunk;
    if (index < 0) return NULL;
    chunk = (XBrushTextureEntry*)xbrush_table_chunk(
        &g_texTable, index / XBRUSH_TEX_CHUNK,
        sizeof(XBrushTextureEntry) * XBRUSH_TEX_CHUNK);
    if (!chunk) return NULL;
    return &chunk[index % XBRUSH_TEX_CHUNK];
}

/**
 * @brief 由载荷字段指针反解归属条目（指针必须精确落在某个槽位载荷首址）。
 * @details 载荷指针是描述里唯一的转发键：条目回收后槽位可能被**另一条
 *          不同内容**复用，故反解之后调用方还必须核对 m_kind 与槽位世代
 *          （见 xbrush_entry_resolve_pixmap/image），绝不只凭指针判活。
 * @param payload 载荷字段地址（&e->m_owned 或 &e->m_image）。
 * @param offset 该字段在 XBrushTextureEntry 内的偏移（offsetof）。
 * @return 归属条目；指针不在已分配槽位网格上返回 NULL。
 */
static XBrushTextureEntry* xbrush_entry_of(const void* payload, size_t offset)
{
    uintptr_t base;
    int i;
    if (!payload) return NULL;
    base = (uintptr_t)payload - (uintptr_t)offset;
    if ((uintptr_t)payload < (uintptr_t)offset) return NULL;
    for (i = 0; i < g_texTable.m_count; ++i) {
        uintptr_t chunk = (uintptr_t)g_texTable.m_chunks[i];
        uintptr_t end;
        if (!chunk) continue;
        end = chunk + sizeof(XBrushTextureEntry) * XBRUSH_TEX_CHUNK;
        if (base >= chunk && base < end) {
            /* 槽位网格对齐：块按「条目大小 × 条数」分配，合法载荷首址
             * 必然整除条目大小；否则是别的模块的野指针，判无效。 */
            if (((base - chunk) % sizeof(XBrushTextureEntry)) != 0) return NULL;
            return (XBrushTextureEntry*)(void*)base;
        }
    }
    return NULL;
}

/** @brief 反解 XPixmap 载荷条目（种类必须为 PIXMAP 且指针精确匹配）。 */
static XBrushTextureEntry* xbrush_entry_resolve_pixmap(const XPixmap* p)
{
    XBrushTextureEntry* e =
        xbrush_entry_of(p, offsetof(XBrushTextureEntry, m_owned));
    if (!e || e->m_kind != XBRUSH_TEX_KIND_PIXMAP) return NULL;
    if (&e->m_owned != p) return NULL;
    return e;
}

/** @brief 反解 XImage 载荷条目（种类必须为 IMAGE 且指针精确匹配）。 */
static XBrushTextureEntry* xbrush_entry_resolve_image(const XImage* p)
{
    XBrushTextureEntry* e =
        xbrush_entry_of(p, offsetof(XBrushTextureEntry, m_image));
    if (!e || e->m_kind != XBRUSH_TEX_KIND_IMAGE) return NULL;
    if (&e->m_image != p) return NULL;
    return e;
}

/** @brief 取一个可登记槽位：优先复用 Trim 出来的空闲槽，否则追加新槽。 */
static XBrushTextureEntry* xbrush_tex_alloc(void)
{
    int i;
    XBrushTextureEntry* e;
    for (i = 0; i < g_texCount; ++i) {
        e = xbrush_tex_slot(i);
        if (!e) return NULL;
        if (e->m_kind == XBRUSH_TEX_KIND_FREE) {
            --g_texFreeCount;
            return e;
        }
    }
    e = xbrush_tex_slot(g_texCount);
    if (!e) return NULL;
    ++g_texCount;
    return e;
}

/** @brief 把槽位标为活跃载荷种类并推进世代（世代 0 保留给「从未用」）。 */
static void xbrush_tex_activate(XBrushTextureEntry* e, uint8_t kind)
{
    ++e->m_generation;
    if (e->m_generation == 0) e->m_generation = 1;
    e->m_kind = kind;
    e->m_refs = 0;
    e->m_pins = 0;
    ++g_texLiveCount;
    if (kind == XBRUSH_TEX_KIND_PIXMAP)
        ++g_texPixmapCount;
    else
        ++g_texImageCount;
}

/** @brief 两段式内容指纹混合（复用框架 XxHash64，不手搓哈希）。 */
static uint64_t xbrush_fpMix(uint64_t accumulated, uint64_t part)
{
    uint64_t pair[2];
    pair[0] = accumulated;
    pair[1] = part;
    return XCryptographicHash_value(pair, sizeof(pair),
                                    XCryptographicHash_XxHash64);
}

/**
 * @brief 计算 XImage 的内容指纹（对齐 XPixmap_contentFingerprint 的口径）。
 * @details 元数据（尺寸/格式/深度/行字节/总字节/颜色数/DPR）+ 颜色表 +
 *          像素字节全部参与，内容相同必然同值、内容变化必然变值。
 *          空图像返回 0（0 保留给「无载荷」，非空图最低返回 1）。
 */
static uint64_t xbrush_image_fingerprint(const XImage* img)
{
    struct
    {
        int32_t width;
        int32_t height;
        int32_t format;
        int32_t depth;
        int32_t bytesPerLine;
        int32_t sizeInBytes;
        int32_t colorCount;
        int32_t dprThousand;
        uint32_t reserved0;
        uint32_t reserved1;
    } meta;
    uint64_t h;
    int colorCount;
    int bytes;
    const uint8_t* bits;
    if (!img || XImage_isNull(img)) return 0;
    XMemset(&meta, 0, sizeof(meta));
    meta.width = XImage_width(img);
    meta.height = XImage_height(img);
    meta.format = (int32_t)XImage_format(img);
    meta.depth = XImage_depth(img);
    meta.bytesPerLine = XImage_bytesPerLine(img);
    meta.sizeInBytes = XImage_sizeInBytes(img);
    meta.colorCount = XImage_colorCount(img);
    meta.dprThousand =
        (int32_t)(XImage_devicePixelRatio(img) * 1000.0f + 0.5f);
    h = XCryptographicHash_value(&meta, sizeof(meta),
                                 XCryptographicHash_XxHash64);
    colorCount = meta.colorCount;
    if (colorCount > 0) {
        int cap = colorCount > 256 ? 256 : colorCount;
        uint32_t colors[256];
        XMemset(colors, 0, sizeof(colors));
        (void)XImage_colorTable(img, colors, cap);
        h = xbrush_fpMix(h, XCryptographicHash_value(
                                colors, sizeof(uint32_t) * (size_t)cap,
                                XCryptographicHash_XxHash64));
    }
    bits = XImage_constBits(img);
    bytes = XImage_sizeInBytes(img);
    if (bits && bytes > 0)
        h = xbrush_fpMix(h, XCryptographicHash_value(
                                bits, (size_t)bytes,
                                XCryptographicHash_XxHash64));
    return h ? h : 1u;
}

/** @brief 把纹理按「来源身份 + 内容」归池去重（同一纹理只留一份副本）。
 *
 * [缺陷根治 2026-11-17，key=brushpool] 旧实现每次调用都
 * `XPixmap_create_ex` + `XClass_copy_base` 堆拷一份 XPixmap，而池内去重
 * `xbrush_intern` 按 texture **指针** 比较——拷贝产生的指针必然不同 ⇒
 * 同一条纹理设 N 次就留下 N 份归属副本 + N 条池条目，永不回收
 * （W3/W4 复核：同纹理设 100 次，第二轮仍 +15280 字节，与
 * `--leak-tolerance=0` 硬冲突）。
 *
 * 现按 Qt 6.8 QBrush 的隐式共享语义（qbrush.h:112 QBrushData 引用计数）
 * 分三级判据去重：
 *   ① 同来源指针 **且** 同平台数据实例序列号（XPixmap_cacheKey，alter 时
 *      变化）⇒ 零分配复用。指针优先：同一条纹理反复设置绝不拷第二份；
 *   ② 不同指针但像素内容指纹（XPixmap_contentFingerprint——尺寸/格式/
 *      DPR/颜色表/逐行像素，图标缓存那轮的既有 API）相同 ⇒ 共用同一份
 *      池内副本（内容相等即绘制等价）；
 *   ③ 都不命中才拷贝一次并登记。
 * 来源 XPixmap 释放后池内副本仍有效：XClass_copy_base 走 XPixmap 的
 * VXPixmap_copy，像素数据按引用计数 COW 共享（生存期由池持有引用）。
 * 判据②的代价是首次见到某来源时做一次 O(像素) 指纹（零分配）；判据①
 * 命中时不做指纹，重复设置是纯比较。
 *
 * 容量：块表**没有上限**（倍增，见 xbrush_table_reserve）；Trim 出来的
 * 空闲槽优先复用，三种判据都不命中且无空闲槽时追加新槽；登记失败只可能
 * 是 OOM，此时返回 NULL（不回落复用别人的副本）。
 * 空像素图（指针非空但 XPixmap_isNull，如只 init 未装载）**不入池**：
 * Qt 6.8 的 setTexture 对它走 detach(Qt::NoBrush)，不保存纹理载荷。
 *
 * @param src 纹理来源；NULL/空像素图返回 NULL。
 * @param outFp 输出内容指纹（0=未登记）；可为 NULL。
 * @param outGen 输出槽位世代（0=未登记）；可为 NULL。
 * @return 池内只读副本指针（借用）；未登记返回 NULL。
 */
static const XPixmap* xbrush_own_pixmap(const XPixmap* src, uint64_t* outFp,
                                        uint32_t* outGen)
{
    int64_t srcKey;
    uint64_t fingerprint;
    int i;
    XBrushTextureEntry* e;
    if (outFp) *outFp = 0;
    if (outGen) *outGen = 0;
    if (!src || XPixmap_isNull(src)) return NULL;
    srcKey = XPixmap_cacheKey(src);
    for (i = 0; i < g_texCount; ++i) {
        e = xbrush_tex_slot(i);
        if (!e) break;
        if (e->m_kind != XBRUSH_TEX_KIND_PIXMAP) continue;
        if (e->m_src == src && e->m_srcKey == srcKey) {
            ++g_texDedupeHits;
            if (outFp) *outFp = e->m_fingerprint;
            if (outGen) *outGen = e->m_generation;
            return &e->m_owned; /* ① 同指针同实例：不拷贝、不算指纹。 */
        }
    }
    fingerprint = XPixmap_contentFingerprint(src);
    if (fingerprint != 0) {
        /* 空像素图指纹恒为 0（无内容可比），只走指针判据，避免把
         * 「同为空」误并到某条真实内容条目上。 */
        for (i = 0; i < g_texCount; ++i) {
            e = xbrush_tex_slot(i);
            if (!e) break;
            if (e->m_kind != XBRUSH_TEX_KIND_PIXMAP) continue;
            if (e->m_fingerprint == fingerprint) {
                ++g_texDedupeHits;
                if (outFp) *outFp = fingerprint;
                if (outGen) *outGen = e->m_generation;
                return &e->m_owned; /* ② 不同指针同内容：共用一份。 */
            }
        }
    }
    e = xbrush_tex_alloc();
    if (!e) {
        /* 生产消费点（Trim 映射）：登记失败（扩容/OOM）时先回收计数
         * 归零的条目再重试——正常路径不动池，借用画刷的效力不受影响。 */
        ++g_texAutoTrimCalls;
        (void)XBrush_texturePoolTrim();
        e = xbrush_tex_alloc();
    }
    if (!e) {
        /* 重试仍失败：**不回落**——宁可不带纹理（样式已置
         * TexturePattern、纹理槽 NULL），也绝不把别人的像素串给本画刷；
         * 下次同一个来源重设会重试登记。旧实现此处回落复用最后一条，
         * 正是「第 257 种纹理会静默串用第 256 种」的根因。 */
        return NULL;
    }
    XMemset(&e->m_owned, 0, sizeof(e->m_owned));
    XPixmap_init(&e->m_owned);
    XClass_copy_base((XClass*)&e->m_owned, (const XClass*)src);
    e->m_src = src;
    e->m_srcKey = srcKey;
    e->m_fingerprint = fingerprint;
    e->m_image = (XImage){ 0 }; /* 空闲槽残留先清（MSVC /RTC1 防脏读）。 */
    xbrush_tex_activate(e, XBRUSH_TEX_KIND_PIXMAP);
    if (outFp) *outFp = fingerprint;
    if (outGen) *outGen = e->m_generation;
    return &e->m_owned;
}

/** @brief 把纹理图像按内容指纹归池去重（拥有副本；源可立即释放）。
 * @details B5（key=brushcontract）前本槽是**调用方借用**，池条目长期
 *          记住外部 XImage 指针 ⇒ 源释放后悬垂。现改为池内拥有副本
 *          （XClass_copy_base 走 XImage 的 COW 引用计数，零像素拷贝），
 *          判据按内容指纹（XImage 无 cacheKey 身份，内容即身份）。
 *          空图像（XImage_isNull）不入池（Qt detach(NoBrush)）。
 * @param src 图像来源；NULL/空图像返回 NULL。
 * @param outFp 输出内容指纹；可为 NULL。
 * @param outGen 输出槽位世代；可为 NULL。
 * @return 池内只读副本指针（借用）；未登记返回 NULL。
 */
static const XImage* xbrush_own_image(const XImage* src, uint64_t* outFp,
                                      uint32_t* outGen)
{
    uint64_t fp;
    int i;
    XBrushTextureEntry* e;
    if (outFp) *outFp = 0;
    if (outGen) *outGen = 0;
    if (!src || XImage_isNull(src)) return NULL;
    fp = xbrush_image_fingerprint(src);
    if (!fp) return NULL;
    for (i = 0; i < g_texCount; ++i) {
        e = xbrush_tex_slot(i);
        if (!e) break;
        if (e->m_kind != XBRUSH_TEX_KIND_IMAGE) continue;
        if (e->m_fingerprint == fp) {
            ++g_texDedupeHits;
            if (outFp) *outFp = fp;
            if (outGen) *outGen = e->m_generation;
            return &e->m_image;
        }
    }
    e = xbrush_tex_alloc();
    if (!e) {
        /* 生产消费点（Trim 映射）：分配失败先回收归零条目再重试。 */
        ++g_texAutoTrimCalls;
        (void)XBrush_texturePoolTrim();
        e = xbrush_tex_alloc();
    }
    if (!e) return NULL; /* 重试仍 OOM：不回落复用别人的副本。 */
    XMemset(&e->m_image, 0, sizeof(e->m_image));
    XImage_init(&e->m_image);
    XClass_copy_base((XClass*)&e->m_image, (const XClass*)src);
    e->m_src = NULL;
    e->m_srcKey = 0;
    e->m_fingerprint = fp;
    e->m_owned = (XPixmap){ 0 }; /* 空闲槽残留先清（MSVC /RTC1 防脏读）。 */
    xbrush_tex_activate(e, XBRUSH_TEX_KIND_IMAGE);
    if (outFp) *outFp = fp;
    if (outGen) *outGen = e->m_generation;
    return &e->m_image;
}

/** @brief 把渐变按值拷入池（去重）；返回池内只读副本。 */
static const XGradient* xbrush_own_gradient(const XGradient* src)
{
    int i;
    if (!src) return NULL;
    for (i = 0; i < g_gradCount; ++i) {
        const XGradient* it = xbrush_grad_slot(i);
        if (it && XMemcmp(it, src, sizeof(XGradient)) == 0) return it;
    }
    {
        XGradient* copy = xbrush_grad_slot(g_gradCount);
        if (!copy) return NULL;
        XMemcpy(copy, src, sizeof(XGradient));
        ++g_gradCount;
        return copy;
    }
}

/** @brief 取第 index 条驻留数据（按需分配块）。 */
static XBrushData* xbrush_slot(int index)
{
    XBrushData* chunk;
    if (index < 0) return NULL;
    chunk = (XBrushData*)xbrush_table_chunk(&g_brushTable,
                                            index / XBRUSH_CHUNK_SIZE,
                                            sizeof(XBrushData) * XBRUSH_CHUNK_SIZE);
    if (!chunk) return NULL;
    return &chunk[index % XBRUSH_CHUNK_SIZE];
}

/** @brief 校验句柄是否落在驻留池有效区（未初始化/脏句柄一律回 NoBrush）。 */
static const XBrushData* xbrush_valid(const XBrushData* d)
{
    int i;
    if (!d) return NULL;
    for (i = 0; i < g_brushTable.m_count; ++i) {
        const XBrushData* chunk = (const XBrushData*)g_brushTable.m_chunks[i];
        if (chunk && d >= chunk && d < chunk + XBRUSH_CHUNK_SIZE) return d;
    }
    return NULL;
}

static const XBrushTransform k_identityTransform = { 1.0f, 0.0f, 0.0f, 1.0f,
                                                     0.0f, 0.0f, 0.0f, 0.0f, 1.0f };

static bool xbrush_transform_equal(const XBrushTransform* a,
                                   const XBrushTransform* b)
{
    return XMemcmp(a, b, sizeof(*a)) == 0;
}

/** @brief 画刷句柄当前引用的纹理池条目（含种类/世代核对）；无则 NULL。 */
static XBrushTextureEntry* xbrush_tex_entryOfBrush(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    XBrushTextureEntry* e = NULL;
    if (!d || d->m_style != (uint8_t)XBrushStyle_TexturePattern) return NULL;
    if (d->m_texture) {
        e = xbrush_entry_resolve_pixmap(d->m_texture);
        if (e && e->m_generation != d->m_textureGen) e = NULL;
    } else if (d->m_textureImage) {
        e = xbrush_entry_resolve_image(d->m_textureImage);
        if (e && e->m_generation != d->m_textureImageGen) e = NULL;
    }
    return e;
}

/**
 * @brief copy/release 契约的 +1 侧（XBrush_copy 内部使用）：对句柄当前
 *        引用的纹理条目登记一份所有者。
 * @details 借用语义的句柄（裸赋值/按值传参得到的副本）不调用本函数；
 *          只有经 XBrush_copy 建立的所有者副本才记账。条目被回收后
 *          （世代不符）或样式非纹理时无可记账对象，返回 false。
 */
static bool xbrush_tex_acquire(const XBrush* self)
{
    XBrushTextureEntry* e = xbrush_tex_entryOfBrush(self);
    if (!e) return false;
    if (e->m_refs == 0) ++g_texRetainedCount;
    ++e->m_refs;
    ++g_texAcquireCalls;
    return true;
}

/**
 * @brief copy/release 契约的 -1 侧（XBrush_copy 覆盖旧值 / XBrush_deinit /
 *        各 setter 的 detach 使用）：撤销本句柄持有的一份所有者。
 * @details 计数已归零（借用句柄、重复释放、条目已回收）时返回 false，绝不
 *          产生负数。
 */
static bool xbrush_tex_dispose(const XBrush* self)
{
    XBrushTextureEntry* e = xbrush_tex_entryOfBrush(self);
    if (!e || e->m_refs == 0) return false;
    --e->m_refs;
    if (e->m_refs == 0) --g_texRetainedCount;
    ++g_texDisposeCalls;
    return true;
}

static const XBrushData* xbrush_intern(const XBrushData* src)
{
    int i;
    for (i = 0; i < g_brushPoolCount; ++i) {
        const XBrushData* it = xbrush_slot(i);
        if (!it) break;
        if (it->m_style == src->m_style && it->m_argb == src->m_argb &&
            it->m_gradient == src->m_gradient && it->m_texture == src->m_texture &&
            it->m_textureImage == src->m_textureImage &&
            /* B5：载荷指针可能被 Trim 后的槽位复用，必须连同内容指纹与
             * 槽位世代一起比较，否则「同指针不同内容」会被误并。 */
            it->m_texFp == src->m_texFp &&
            it->m_texImgFp == src->m_texImgFp &&
            it->m_textureGen == src->m_textureGen &&
            it->m_textureImageGen == src->m_textureImageGen &&
            xbrush_transform_equal(&it->m_transform, &src->m_transform))
            return it;
    }
    {
        XBrushData* copy = xbrush_slot(g_brushPoolCount);
        if (!copy) return NULL; /* OOM：不回落复用别的画刷条目。 */
        XMemcpy(copy, src, sizeof(XBrushData));
        copy->m_reserved[0] = copy->m_reserved[1] = copy->m_reserved[2] = 0;
        ++g_brushPoolCount;
        return copy;
    }
}

static XBrushData xbrush_current(const XBrush* self)
{
    XBrushData d;
    const XBrushData* valid = self ? xbrush_valid(self->m_data) : NULL;
    XMemset(&d, 0, sizeof(d));
    if (valid) {
        XMemcpy(&d, valid, sizeof(d));
    } else {
        d.m_style = (uint8_t)XBrushStyle_NoBrush;
        d.m_color = XColor_create_argb(0xFF000000u);
        d.m_argb = 0xFF000000u;
        d.m_transform = k_identityTransform;
    }
    return d;
}

XBrush XBrush_create(void)
{
    XBrush b;
    b.m_data = NULL;
    return b;
}

XBrush XBrush_create_style(XBrushStyle style)
{
    XBrush b = XBrush_create();
    XBrush_setStyle(&b, style);
    return b;
}

XBrush XBrush_create_color(XColor color, XBrushStyle style)
{
    XBrush b = XBrush_create();
    XBrush_setColor(&b, color);
    XBrush_setStyle(&b, style);
    return b;
}

void XBrush_init(XBrush* self)
{
    if (!self) return;
    self->m_data = NULL;
}

void XBrush_deinit(XBrush* self)
{
    /* copy/release 契约的析构侧：撤销本句柄对纹理池条目持有的一份所有者
     * （借用句柄/重复释放/条目已回收时为空操作），再清空句柄。池数据本身
     * 不归句柄所有——条目交给 XBrush_texturePoolTrim 按计数归零回收。 */
    if (!self) return;
    (void)xbrush_tex_dispose(self);
    self->m_data = NULL;
}

void XBrush_copy(XBrush* dest, const XBrush* src)
{
    /* copy/release 契约的赋值侧（对标 QBrush::operator=，qbrush.cpp:595-605）：
     * 先释放目标旧值持有的一份所有者，再对源值 retain 一份。
     * 自赋值按 Qt 早退（qbrush.cpp:598 `if (d == b.d) return`）。 */
    if (!dest || dest == src) return;
    (void)xbrush_tex_dispose(dest);
    dest->m_data = src ? src->m_data : NULL;
    (void)xbrush_tex_acquire(dest);
}

void XBrush_swap(XBrush* a, XBrush* b)
{
    const struct XBrushData* tmp;
    if (!a || !b) return;
    tmp = a->m_data;
    a->m_data = b->m_data;
    b->m_data = tmp;
}

XBrushStyle XBrush_style(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    if (!d) return XBrushStyle_NoBrush;
    return (XBrushStyle)d->m_style;
}

void XBrush_setStyle(XBrush* self, XBrushStyle style)
{
    XBrushData d;
    if (!self) return;
    d = xbrush_current(self);
    /* Qt 6.8 qbrush.cpp:653-661：同值早退。 */
    if ((uint8_t)style == d.m_style) return;
    /* Qt 6.8 qbrush.cpp:550-600 detach(非纹理)：新建的 QBrushData 只携带
     * style/color/transform，纹理载荷（QTexturedBrushData）被丢弃。本实现
     * 同口径：切到非纹理样式即撤销本句柄的纹理所有者份额，并清空纹理/
     * 纹理图像槽（以及它们的指纹与世代），使 XBrush_texture()/
     * textureImage() 落 NULL。 */
    if (style != XBrushStyle_TexturePattern) {
        (void)xbrush_tex_dispose(self);
        d.m_texture = NULL;
        d.m_texFp = 0;
        d.m_textureGen = 0;
        d.m_textureImage = NULL;
        d.m_texImgFp = 0;
        d.m_textureImageGen = 0;
    }
    /* Qt detach 的样式族切换：QGradientBrushData 不携带旧族的渐变载荷
     * ⇒ 新样式不是渐变族时丢弃渐变（否则 TexturePattern 画刷会因残留
     * gradient 走 XBrush_applyToPainter 的渐变分支，与 Qt 不符）。 */
    if (style != XBrushStyle_LinearGradientPattern &&
        style != XBrushStyle_RadialGradientPattern &&
        style != XBrushStyle_ConicalGradientPattern)
        d.m_gradient = NULL;
    d.m_style = (uint8_t)style;
    self->m_data = xbrush_intern(&d);
}

XColor XBrush_color(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    if (!d) {
        return XColor_create_argb(0xFF000000u);
    }
    return d->m_color;
}

void XBrush_setColor(XBrush* self, XColor color)
{
    XBrushData d;
    if (!self) return;
    d = xbrush_current(self);
    d.m_color = color;
    d.m_argb = XColor_rgba(&color);
    self->m_data = xbrush_intern(&d);
}

const XGradient* XBrush_gradient(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    return d ? d->m_gradient : NULL;
}

void XBrush_setGradient(XBrush* self, const XGradient* gradient)
{
    XBrushData d;
    if (!self) return;
    d = xbrush_current(self);
    if (gradient) {
        /* Qt 6.8 detach(渐变)（qbrush.cpp:550-600）：QGradientBrushData 不
         * 携带纹理，切到渐变即丢弃纹理/图像载荷（本句柄的份额先撤销）。 */
        (void)xbrush_tex_dispose(self);
        d.m_texture = NULL;
        d.m_texFp = 0;
        d.m_textureGen = 0;
        d.m_textureImage = NULL;
        d.m_texImgFp = 0;
        d.m_textureImageGen = 0;
    }
    d.m_gradient = xbrush_own_gradient(gradient);
    if (gradient)
        d.m_style = (uint8_t)XBrushStyle_LinearGradientPattern;
    self->m_data = xbrush_intern(&d);
}

const XPixmap* XBrush_texture(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    XBrushTextureEntry* e;
    if (!d || d->m_style != (uint8_t)XBrushStyle_TexturePattern ||
        !d->m_texture)
        return NULL;
    /* Qt 6.8 qbrush.cpp:709-713：非 TexturePattern 返回空 QPixmap。再加
     * 一道世代核对：条目被 Trim 回收后槽位可能被别的载荷复用，陈旧句柄
     * 必须判失效（返回 NULL），不得把新载荷误当旧纹理。 */
    e = xbrush_entry_resolve_pixmap(d->m_texture);
    if (!e || e->m_generation != d->m_textureGen) return NULL;
    return &e->m_owned;
}

void XBrush_setTexture(XBrush* self, const XPixmap* texture)
{
    XBrushData d;
    bool hasTexture;
    if (!self) return;
    /* Qt 6.8 原文 void QBrush::setTexture(const QPixmap &pixmap)
     * （qbrush.cpp:726-736）：判据是 `pixmap.isNull()`，**不是**「指针为空」
     * ——非空 ⇒ detach(Qt::TexturePattern)；空 ⇒ detach(Qt::NoBrush)。
     * 故指针非空但未初始化（XPixmap_isNull 为真）的像素图同样落 NoBrush，
     * 既不切 TexturePattern，也不往归属池登记一条「空图」条目。 */
    hasTexture = texture && !XPixmap_isNull(texture);
    /* detach：先撤销本句柄对旧纹理持有的所有者份额（copy/release 契约）。 */
    (void)xbrush_tex_dispose(self);
    d = xbrush_current(self);
    d.m_texture = hasTexture
                      ? xbrush_own_pixmap(texture, &d.m_texFp,
                                          &d.m_textureGen)
                      : NULL;
    if (!d.m_texture) {
        /* 未入池（空/OOM）：照片段与世代一并清零，别留陈旧身份。 */
        d.m_texFp = 0;
        d.m_textureGen = 0;
        hasTexture = false;
    }
    d.m_textureImage = NULL;
    d.m_texImgFp = 0;
    d.m_textureImageGen = 0;
    /* Qt detach(TexturePattern) 新建 QTexturedBrushData，不携带 gradient。 */
    d.m_gradient = NULL;
    d.m_style = hasTexture ? (uint8_t)XBrushStyle_TexturePattern
                           : (uint8_t)XBrushStyle_NoBrush;
    self->m_data = xbrush_intern(&d);
}

const XImage* XBrush_textureImage(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    XBrushTextureEntry* e;
    if (!d || d->m_style != (uint8_t)XBrushStyle_TexturePattern ||
        !d->m_textureImage)
        return NULL;
    /* Qt 6.8 qbrush.cpp:750-754：非 TexturePattern 返回空 QImage；世代
     * 核对同 XBrush_texture（Trim 后槽位复用 ⇒ 陈旧句柄判失效）。 */
    e = xbrush_entry_resolve_image(d->m_textureImage);
    if (!e || e->m_generation != d->m_textureImageGen) return NULL;
    return &e->m_image;
}

void XBrush_setTextureImage(XBrush* self, const XImage* image)
{
    XBrushData d;
    bool hasImage;
    if (!self) return;
    /* 同 setTexture 的 Qt 6.8 口径（qbrush.cpp:774-784）：判据是
     * `image.isNull()`；空图像 ⇒ detach(Qt::NoBrush)，不登记载荷。
     * B5：载荷改为**池内拥有副本**（不再保存调用方裸指针）。 */
    hasImage = image && !XImage_isNull(image);
    /* detach：先撤销本句柄对旧纹理/图像持有的所有者份额。 */
    (void)xbrush_tex_dispose(self);
    d = xbrush_current(self);
    d.m_textureImage = hasImage
                           ? xbrush_own_image(image, &d.m_texImgFp,
                                              &d.m_textureImageGen)
                           : NULL;
    if (!d.m_textureImage) {
        d.m_texImgFp = 0;
        d.m_textureImageGen = 0;
        hasImage = false;
    }
    d.m_texture = NULL;
    d.m_texFp = 0;
    d.m_textureGen = 0;
    /* Qt detach(TexturePattern) 不携带 gradient。 */
    d.m_gradient = NULL;
    d.m_style = hasImage ? (uint8_t)XBrushStyle_TexturePattern
                         : (uint8_t)XBrushStyle_NoBrush;
    self->m_data = xbrush_intern(&d);
}

XBrushTexturePoolStats XBrush_texturePoolStats(void)
{
    XBrushTexturePoolStats s;
    int i;
    XMemset(&s, 0, sizeof(s));
    s.m_entryCount = g_texLiveCount;
    s.m_chunkCount = g_texTable.m_count;
    s.m_chunkTableCapacity = g_texTable.m_capacity;
    s.m_dedupeHits = g_texDedupeHits;
    s.m_pixmapEntryCount = g_texPixmapCount;
    s.m_imageEntryCount = g_texImageCount;
    s.m_retainedEntryCount = g_texRetainedCount;
    s.m_freeSlotCount = g_texFreeCount;
    s.m_retainCalls = g_texAcquireCalls;
    s.m_releaseCalls = g_texDisposeCalls;
    s.m_trimReclaims = g_texTrimReclaims;
    s.m_pinnedEntryCount = g_texPinnedCount;
    s.m_autoTrimCalls = g_texAutoTrimCalls;
    /* 引用计数分布：逐活跃条目采样（诊断路径，条目数有限）。 */
    for (i = 0; i < g_texCount; ++i) {
        const XBrushTextureEntry* e = xbrush_tex_slot(i);
        if (!e || e->m_kind == XBRUSH_TEX_KIND_FREE) continue;
        s.m_refsSum += (uint64_t)e->m_refs;
        if ((int)e->m_refs > s.m_refsMax) s.m_refsMax = (int)e->m_refs;
    }
    return s;
}

bool XBrush_texturePoolPinBrush(const XBrush* self)
{
    XBrushTextureEntry* e = xbrush_tex_entryOfBrush(self);
    if (!e) return false;
    if (e->m_pins == 0) ++g_texPinnedCount;
    ++e->m_pins;
    return true;
}

int XBrush_texturePoolTrim(void)
{
    int reclaimed = 0;
    int i;
    for (i = 0; i < g_texCount; ++i) {
        XBrushTextureEntry* e = xbrush_tex_slot(i);
        if (!e) break;
        if (e->m_kind == XBRUSH_TEX_KIND_FREE) continue;
        /* 判据只有「copy/release 计数归零」一条：借用句柄不记账、被
         * XBrush_copy 或 XBrush_texturePoolPinBrush 记账的条目计数 >0
         * ⇒ 永不回收（存活所有者画刷的纹理绝不悬垂）。 */
        if (e->m_refs != 0 || e->m_pins != 0) continue;
        if (e->m_kind == XBRUSH_TEX_KIND_PIXMAP) {
            XClassDeinit((XClass*)&e->m_owned); /* 释放池持有的像素数据引用。 */
            --g_texPixmapCount;
        } else {
            XClassDeinit((XClass*)&e->m_image);
            --g_texImageCount;
        }
        XMemset(&e->m_owned, 0, sizeof(e->m_owned));
        XMemset(&e->m_image, 0, sizeof(e->m_image));
        e->m_src = NULL;
        e->m_srcKey = 0;
        e->m_fingerprint = 0;
        e->m_refs = 0;
        e->m_pins = 0;
        e->m_kind = XBRUSH_TEX_KIND_FREE;
        ++e->m_generation; /* 陈旧句柄的世代核对据此失效。 */
        if (e->m_generation == 0) e->m_generation = 1;
        --g_texLiveCount;
        ++g_texFreeCount;
        ++reclaimed;
    }
    g_texTrimReclaims += (uint64_t)reclaimed;
    return reclaimed;
}

void XBrush_detach(XBrush* self)
{
    (void)self; /* 常驻池：数据本就只读共享，无需分离。 */
}

XBrushTransform XBrush_transform(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    if (!d) return k_identityTransform;
    return d->m_transform;
}

void XBrush_setTransform(XBrush* self, const XBrushTransform* transform)
{
    XBrushData d;
    if (!self) return;
    d = xbrush_current(self);
    d.m_transform = transform ? *transform : k_identityTransform;
    self->m_data = xbrush_intern(&d);
}

bool XBrush_isOpaque(const XBrush* self)
{
    const XBrushData* d = self ? xbrush_valid(self->m_data) : NULL;
    if (!d) return false;
    if (d->m_texture || d->m_textureImage) return false;
    if (d->m_style != (uint8_t)XBrushStyle_SolidPattern) return false;
    return ((d->m_argb >> 24) & 0xFFu) == 0xFFu;
}

bool XBrush_isEqual(const XBrush* a, const XBrush* b)
{
    const XBrushData* da = a ? xbrush_valid(a->m_data) : NULL;
    const XBrushData* db = b ? xbrush_valid(b->m_data) : NULL;
    if (a == b) return true;
    if (!da || !db) return da == db;
    /* 指纹与槽位世代同参与比较：Trim 回收后槽位复用会让载荷指针“看起来
     * 相同”而内容不同（世代/指纹不同），不能判等。 */
    return da->m_style == db->m_style &&
           da->m_argb == db->m_argb &&
           da->m_gradient == db->m_gradient &&
           da->m_texture == db->m_texture &&
           da->m_textureImage == db->m_textureImage &&
           da->m_texFp == db->m_texFp &&
           da->m_texImgFp == db->m_texImgFp &&
           da->m_textureGen == db->m_textureGen &&
           da->m_textureImageGen == db->m_textureImageGen &&
           xbrush_transform_equal(&da->m_transform, &db->m_transform);
}

bool XBrush_isDetached(const XBrush* self)
{
    (void)self;
    return false; /* 常驻池：永不独占，对齐 isDetached 的只读语义。 */
}

void XBrush_applyToPainter(const XBrush* self, XPainter* painter, const XRect* rect)
{
    XBrushStyle style;
    const XGradient* grad;
    XRect r;
    if (!painter) return;
    style = XBrush_style(self);
    grad = XBrush_gradient(self);
    if (grad && style != XBrushStyle_NoBrush && style != XBrushStyle_SolidPattern) {
        XPainterGradient pg;
        int i, n;
        XMemset(&pg, 0, sizeof(pg));
        pg.m_type = (XPainterGradientType)XGradient_type(grad);
        if (rect) { r = *rect; } else { r.x = 0; r.y = 0; r.width = 1; r.height = 1; }
        if (pg.m_type == XPainterGradientType_Linear) {
            pg.m_startX = (float)r.x;
            pg.m_startY = (float)r.y;
            pg.m_endX = (float)r.x;
            pg.m_endY = (float)(r.y + r.height);
        } else {
            pg.m_centerX = (float)(r.x + r.width / 2);
            pg.m_centerY = (float)(r.y + r.height / 2);
            pg.m_focalX = pg.m_centerX;
            pg.m_focalY = pg.m_centerY;
            pg.m_radius = (float)((r.width < r.height ? r.width : r.height) / 2);
            pg.m_angleDeg = 0.0f;
        }
        n = XGradient_stopCount(grad);
        if (n > XPAINTER_GRADIENT_MAX_STOPS) n = XPAINTER_GRADIENT_MAX_STOPS;
        for (i = 0; i < n; ++i) {
            XGradientStop s;
            if (!XGradient_stopAt(grad, i, &s)) break;
            pg.m_stops[i].m_position = (float)s.m_position;
            pg.m_stops[i].m_color = s.m_color;
            pg.m_stopCount = i + 1;
        }
        XPainter_setBrushGradient(painter, &pg);
        XPainter_setBrushStyle(painter, (XPainterBrushStyle)style);
        return;
    }
    {
        XColor color = XBrush_color(self);
        XPainter_setBrush(painter, XColor_rgba(&color));
        XPainter_setBrushStyle(painter, (XPainterBrushStyle)style);
    }
}

#endif /* XGUI_ON */
