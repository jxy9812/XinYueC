/**
 * @file       XImageConvertAlignTest.c
 * @brief      XPixmap ⇄ XImage 转换链的堆账目回归锁（key=frameguard）。
 * @details    缺陷（B3 批复核员实测，本轮根修）：
 *             `XPixmap_toImage`（XPixmap.c:756-767）的实现是
 *                 XClassDeinit(out);  XImage_init(out);  XClassCopy(out, &src);
 *             而 `XImage_init`（**修复前** XImage.c:778-784；根修后该函数
 *             仍在 :778-816，只是末尾多了归属位保全分支）开头是
 *                 XMemset(self, 0, sizeof(XImage));  XClass_init(...);
 *             ——**整块清零把 `XClass::m_is_heap`（堆壳归属位）与
 *             `m_memory`（内存方法）一并抹掉**。于是「`XImage_create()`
 *             出来的堆对象」经一次转换后归属位变 0，调用方随后的
 *             `XClassDelete(out)` 只做析构、**不释放堆壳**
 *             （XClass.c:34-54 的 `if (!is_heap) return;`）。
 *             sizeof(XImage)=32（XClass 24 + m_data 8），glibc
 *             malloc_usable_size(32)=40 ⇒ **每次转换净漏 40 字节**，
 *             与 B3 批实测的「~40B/次」逐字节吻合。
 *             危害面：XFileDialog 的 List 视图每对话框 2 枚图标即被打成
 *             16 个 [LEAK]（图标接入被这条泄漏直接卡死）。
 *
 *             根修落点（XImage.c，本域内）：`XImage_init` 不再无条件抹掉
 *             归属位——**目标已经是一个已初始化的 XImage**（虚表精确等于
 *             XImage 虚表）时，保留 `m_is_heap` 与 `m_memory`；否则（全新
 *             栈对象/未初始化存储）照旧整块清零。判据与框架既有
 *             `xvariant_isInited`（XVariant.c:85-93）同型：虚表身份即
 *             「本类已初始化对象」的唯一可靠凭据。
 *
 * 验收三项（任务书）：
 *   ① 同一像素图转 100 次，第二轮堆计数 **+0**（旧缺陷每轮 +40×100）；
 *   ② 图像内容**逐像素一致**（转换前后像素值逐点相等，含 alpha）；
 *   ③ **释放源后转换结果仍有效**（源像素图析构后，转换出的图像像素
 *      仍可读、数值不变——XImageData 引用计数接管，见 XImage.c:640 的
 *      `XImageData_ref` 与 :650 的 `XImageData_unref`）。
 *
 * @note       堆计数口径与 xq_align_run.c 的 xq_mem_now 一致（系统堆 +
 *             多级池 + 可变池）；系统堆按 malloc_usable_size 记账 ⇒
 *             断言只判「增/减方向」与「第二轮净增 0」，不写死字节数。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XPIXMAP_ON

#include "XClass.h"
#include "XImage.h"
#include "XMemory.h"
#include "XPixmap.h"

#include <stdio.h>

/** @brief 当前框架分配器在用字节（系统堆 + 多级池 + 可变池，同 xq_mem_now）。 */
static size_t xic_memNow(void)
{
    XMemoryStatistics sys = XMemory_statistics_2(XMEMORY_TYPE_SYSTEM);
    XMemoryStatistics mp = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
    XMemoryStatistics vp = XMemory_statistics_2(XMEMORY_TYPE_VARIABLEPOOL);
    return sys.systemBytes + mp.poolUsedBytes + vp.poolUsedBytes;
}

/** @brief 转换重复次数（任务书要求 100 次）。 */
#define XIC_REPEAT 100

/** @brief 测试源图边长（正方形，便于逐像素遍历）。 */
#define XIC_SIZE 4

/**
 * @brief 造一张带 alpha 的测试源图（ARGB32，像素按坐标取样）。
 * @param out 输出图像（调用方负责 init/deinit）。
 */
static void xic_makeSource(XImage* out)
{
    int x;
    int y;
    XImage_init_ex(out, XIC_SIZE, XIC_SIZE, XImageFormat_ARGB32);
    for (y = 0; y < XIC_SIZE; ++y)
    {
        for (x = 0; x < XIC_SIZE; ++x)
        {
            uint32_t r = (uint32_t)(0x10 + x * 0x20) & 0xffu;
            uint32_t g = (uint32_t)(0x20 + y * 0x20) & 0xffu;
            uint32_t b = (uint32_t)(0x30 + (x + y) * 0x10) & 0xffu;
            uint32_t a = (uint32_t)(0x80 + x * 0x10 + y * 0x08) & 0xffu;
            XImage_setPixel(out, x, y, (a << 24) | (r << 16) | (g << 8) | b);
        }
    }
}

/**
 * @brief 由源图造一张像素图（不做格式转换 ⇒ 像素值可与源图逐点对拍）。
 * @param out 输出像素图（栈对象，调用方负责 deinit）。
 * @param src 源图。
 */
static void xic_makePixmap(XPixmap* out, const XImage* src)
{
    XMemset(out, 0, sizeof(*out));
    XPixmap_fromImage(src, XPixmapImageConversion_NoFormatConversion, out);
}

/* ==================== ① 反复转换：第二轮堆计数 +0 ==================== */

/**
 * @brief 同一像素图转 100 次：堆目标每轮净增 0（第二轮判定）。
 * @details 复现步骤严格照 B3 批口径：堆上建 XImage 目标 →
 *         XPixmap_toImage → XClassDelete。旧缺陷每轮漏一个 40 字节的
 *         XImage 堆壳（归属位被 XImage_init 清零），100 轮即 +4000。
 *         本用例同时覆盖「栈目标」与「堆目标」两条路径：栈目标本来就不
 *         漏（不该被堆壳账目牵连），堆目标是缺陷本体。
 */
XQ_TEST(XImageConvert, pixmapToImageRepeatedNoLeak)
{
    XImage src;
    XPixmap pm;
    size_t before;
    size_t afterFirst;
    size_t afterSecond;
    long long firstDelta;
    long long secondDelta;
    int i;

    xic_makeSource(&src);
    xic_makePixmap(&pm, &src);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    /* 首轮：堆目标（缺陷本体）+ 栈目标（对照）。 */
    before = xic_memNow();
    for (i = 0; i < XIC_REPEAT; ++i)
    {
        XImage* heapOut = XImage_create();
        XImage stackOut;
        XQ_REQUIRE(heapOut != NULL);
        XPixmap_toImage(&pm, heapOut);
        XClassDelete((XClass*)heapOut);

        XMemset(&stackOut, 0, sizeof(stackOut));
        XImage_init(&stackOut);
        XPixmap_toImage(&pm, &stackOut);
        XClassDeinit((XClass*)&stackOut);
    }
    afterFirst = xic_memNow();
    firstDelta = (long long)afterFirst - (long long)before;

    /* 第二轮：同样 100 次，必须净增 0。 */
    before = xic_memNow();
    for (i = 0; i < XIC_REPEAT; ++i)
    {
        XImage* heapOut = XImage_create();
        XImage stackOut;
        XQ_REQUIRE(heapOut != NULL);
        XPixmap_toImage(&pm, heapOut);
        XClassDelete((XClass*)heapOut);

        XMemset(&stackOut, 0, sizeof(stackOut));
        XImage_init(&stackOut);
        XPixmap_toImage(&pm, &stackOut);
        XClassDeinit((XClass*)&stackOut);
    }
    afterSecond = xic_memNow();
    secondDelta = (long long)afterSecond - (long long)before;

    XQ_CHECK_MSG(firstDelta >= 0,
                 "首轮堆计数不应净减少（实际 %lld）", firstDelta);
    XQ_CHECK_MSG(secondDelta == 0,
                 "第二轮 %d 次转换堆增长 %+lld 字节（旧缺陷每轮漏一个 "
                 "XImage 堆壳，40 字节/次；首轮 %+lld）",
                 XIC_REPEAT, secondDelta, firstDelta);

    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&src);
}

/* ==================== ② 转换前后逐像素一致 ==================== */

/**
 * @brief 转换出的图像与源图逐像素相等（尺寸 + 每个像素的 RGBA）。
 * @details 源图用 ARGB32 且建像素图时带 NoFormatConversion ⇒ 平台像素图
 *          保持同一格式 ⇒ 像素值可逐点对拍（不掺格式换算噪声）。
 */
XQ_TEST(XImageConvert, pixmapToImagePixelsIdentical)
{
    XImage src;
    XPixmap pm;
    XImage out;
    int x;
    int y;
    bool same = true;

    xic_makeSource(&src);
    xic_makePixmap(&pm, &src);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    XMemset(&out, 0, sizeof(out));
    XImage_init(&out);
    XPixmap_toImage(&pm, &out);

    XQ_CHECK(!XImage_isNull(&out));
    XQ_EQ_I64(XImage_width(&out), XIC_SIZE);
    XQ_EQ_I64(XImage_height(&out), XIC_SIZE);
    XQ_EQ_I64(XImage_format(&out), XImage_format(&src));
    for (y = 0; y < XIC_SIZE && same; ++y)
    {
        for (x = 0; x < XIC_SIZE; ++x)
        {
            uint32_t a = XImage_pixel(&src, x, y);
            uint32_t b = XImage_pixel(&out, x, y);
            if (a != b)
            {
                same = false;
                XQ_CHECK_MSG(a == b,
                             "像素 (%d,%d) 不一致：源 %08X 转出 %08X",
                             x, y, a, b);
                break;
            }
        }
    }
    XQ_CHECK_MSG(same, "转换结果与源图存在像素差异");

    XClassDeinit((XClass*)&out);
    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&src);
}

/* ==================== ③ 释放源后转换结果仍有效 ==================== */

/**
 * @brief 源像素图析构后，转换出的图像仍可读且像素不变。
 * @details 语义依据：XPixmap_toImage 走 `XClassCopy`（XImage.c:717-732
 *          的 VXImage_copy）**共享** XImageData 并递增引用计数 ⇒ 源
 *          像素图析构只把引用计数减 1，数据仍在 ⇒ 转换结果独立有效。
 */
XQ_TEST(XImageConvert, pixmapToImageOutlivesSource)
{
    XImage src;
    XPixmap pm;
    XImage out;
    uint32_t expect[XIC_SIZE * XIC_SIZE];
    int x;
    int y;
    bool same = true;

    xic_makeSource(&src);
    xic_makePixmap(&pm, &src);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    for (y = 0; y < XIC_SIZE; ++y)
    {
        for (x = 0; x < XIC_SIZE; ++x)
            expect[y * XIC_SIZE + x] = XImage_pixel(&src, x, y);
    }

    XMemset(&out, 0, sizeof(out));
    XImage_init(&out);
    XPixmap_toImage(&pm, &out);
    XQ_REQUIRE(!XImage_isNull(&out));

    /* 释放源（像素图 + 其内部源图）。 */
    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&src);

    XQ_CHECK_MSG(!XImage_isNull(&out),
                 "源释放后转换结果不应变成空图");
    for (y = 0; y < XIC_SIZE && same; ++y)
    {
        for (x = 0; x < XIC_SIZE; ++x)
        {
            uint32_t got = XImage_pixel(&out, x, y);
            if (got != expect[y * XIC_SIZE + x])
            {
                same = false;
                XQ_CHECK_MSG(got == expect[y * XIC_SIZE + x],
                             "源释放后像素 (%d,%d) 变了：期望 %08X 实得 %08X",
                             x, y, expect[y * XIC_SIZE + x], got);
                break;
            }
        }
    }
    XQ_CHECK_MSG(same, "源释放后转换结果像素被破坏");

    XClassDeinit((XClass*)&out);
}

#endif /* XGUI_ON && XPIXMAP_ON */
