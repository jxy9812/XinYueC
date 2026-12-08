/**
 * @file       XBrushPoolAlignTest.c
 * @brief      XBrush 纹理归属池去重（key=brushpool）行为级回归锁。
 * @details    缺陷实录（W3/W4 复核，2026-11-16）：
 *             `XBrush_setTexture` 每次调用都经 `xbrush_own_texture`
 *             （XBrush.c:66，改前）堆拷一份 XPixmap，而驻留池去重
 *             `xbrush_intern`（XBrush.c:131，改前）按 **texture 指针**
 *             比较——每次拷贝产生的指针必然不同 ⇒ 同一条纹理设 N 次就
 *             产生 N 份归属副本、N 条池条目，永不回收，与
 *             `--leak-tolerance=0` 硬冲突（B7 因此把 XPixmap 纹理槽从
 *             XGraphicsView 的零泄漏用例中移除，见
 *             XGraphicsViewAlignTest.c:2311-2317 的说明）。
 *
 *             修法（对齐 Qt 6.8 QBrush 的隐式共享语义，qbrush.h:112）：
 *             纹理归属池改按「来源身份 + 内容」三级去重——
 *               ① 同来源指针 **且** 同平台数据实例序列号（XPixmap_cacheKey）
 *                  ⇒ 零分配复用（指针优先，绝不拷第二份）；
 *               ② 不同指针但 XPixmap_contentFingerprint（框架既有 API，
 *                  图标缓存那轮落的）相同 ⇒ 共用同一份池内副本；
 *               ③ 都不命中才拷贝一次并登记。
 *             归属副本仍随 XBrush 常驻池同生命周期（进程级只读池），
 *             源 XPixmap 释放后画刷纹理仍有效（与改前拥有语义一致）；
 *             区分「同指针复用」与「同内容去重」是两条独立判据。
 *
 * 验收（任务书四项 + 身份键守卫）：
 *   ① 同一纹理设 100 次：第二轮堆计数 +0（本机改前基线：第二轮仍
 *      +15280 字节，且 100 次返回 100 个不同指针），100 次拿到的
 *      XBrush_texture 指针恒等；
 *   ② 不同指针同内容按内容指纹去重（共享同一纹理指针）；内容改动后
 *      重新归属、两把画刷互不污染；
 *   ③ 纹理笔刷绘制像素与改前一致（XGraphicsView 背景纹理路径逐格
 *      对拍；源像素图释放后仍按同一相位绘制）；
 *   ④ 用例内全部资源自收，运行器 `--leak-tolerance=0` 零容忍（池条目
 *      属既有常驻池，首遍填充由运行器判 `[INIT]`、复核遍 +0）。
 *   ⑤ 额外锁死身份键①的守卫：同一个 XPixmap 对象重装载不同内容（指针
 *      不变、平台数据实例序列号变）必须取新副本，不得把指针相同当成
 *      内容相同而返回陈旧纹理。
 *
 * 扩容（B3 批 key=brushpool，2026-11-17）：旧实现块指针表是定长数组
 * （纹理 16 块 × 16 条 = 256 条硬上限），满后 `xbrush_own_texture`
 * **回落复用最后一条** ⇒ 第 257 种纹理静默串用第 256 种的像素（正确性
 * 缺陷，不只是容量限制）。现三张池表（画刷数据/渐变/纹理归属）的块指针
 * 表都改为倍增扩容、无条目上限，并新增 `XBrush_texturePoolStats()`
 * 观察规模。对应用例：
 *   ⑥ 连续 300 种不同内容纹理：归属指针两两不同（含下标 255 vs 256，
 *      即「第 257 种不得等于第 256 种」）、每条像素各自正确、经
 *      XGraphicsView 纹理路径逐格对拍、第二轮重设堆计数 +0 且池规模不变；
 *   ⑦ 空值语义按 Qt 6.8 的**判据**（`isNull`，不是「指针为空」）：
 *      `XBrush_setTexture(NULL|空 XPixmap)` / `XBrush_setTextureImage(NULL|
 *      空 XImage)` 都把样式置 NoBrush 且不登记条目（qbrush.cpp:726-736、
 *      774-784）；清空只影响本画刷、不动共享同一纹理的值副本。
 *
 * B5（key=brushcontract，2026-11-18）追加 ⑧~⑮：纹理池 copy/release 契约 + Trim。
 *   - 模型：XBrush_copy（赋值=释放旧份额+retain 新份额）/ XBrush_deinit
 *     （release）是唯一所有权入口；裸赋值/按值传参/返回值是**借用**；
 *     `XBrush_texturePoolTrim()` 只回收计数归零且未钉住的条目；登记
 *     分配失败时自动 Trim 重试（生产消费点）。见 XBrush.h 文件头。
 *   - ⑧ trimKeepsRetainedBrushDrawable：XGraphicsView 存储点经 copy 记账的
 *     条目在 Trim 后仍可绘制，像素与 Trim 前逐格一致；重复设置 10 次计数
 *     不累积；deinit 后计数归零、Trim 才回收；
 *   - ⑨ trimReclaimsUnretainedEntry：未记账条目被回收（条目数/空闲槽
 *     统计按回收数变化、堆回落 ≥8KB、acquire 句柄返回 NULL）；
 *     同内容再登记走空闲槽 ⇒ 新世代，旧值副本不得复活（ABA 锁）；
 *   - ⑩ borrowCopiesDoNotCount：结构体赋值 / XBrush_swap 不记账；
 *     XBrush_copy +1 / XBrush_deinit -1 成对；
 *   - ⑪ setStyleNonTextureDropsPayload：`setStyle` 同值早退、切非纹理即丢
 *     载荷（qbrush.cpp:550-600、653-661），`texture()/textureImage()` 按
 *     `style==TexturePattern` 门控（qbrush.cpp:709-713、750-754）；
 *   - ⑫ textureImageOwnedSurvivesSourceFree：纹理图像槽改为池内拥有副本，
 *     源图像释放后仍可绘制（旧借用槽会悬垂）；
 *   - ⑬ mdiAreaDeinitReleasesTexture：XMdiArea setBackground(画刷) 的 copy
 *     记账、成员自赋值早退、换纯色释放旧份额、直接析构由 deinit 释放；
 *   - ⑭ graphicsViewDeinitReleasesTexture：不清背景直接删视图，验证
 *     deinit 配对释放（不先置 NULL 也能回收）；
 *   - ⑮ paletteTexturePinnedSurvivesTrim：XPalette 值语义容器存入的纹理
 *     画刷被 copy 记账并钉住，任意 Trim 后不退化（条目常驻）。
 *
 * B8（key=brushtrim，2026-11-18）追加 ⑯~⑰——消费方接入的泄漏回归：
 *   - ⑯ opacityEffectMaskRetainedThenTrimReclaims：XGraphicsOpacityEffect
 *     m_opacityMask 长寿命存储点的完整闭环——setOpacityMask 经 XBrush_copy
 *     记账（refsSum +1），反复交替 set 不同值堆计数回基线（释放旧+retain 新
 *     成对），Trim 不回收所有者条目，直接析构效果对象由 deinit 释放份额，
 *     随后 Trim 回收归零条目、借用画刷失效（无悬垂）、堆回落；
 *   - ⑰ paletteAllSlotsRepeatedSetZeroGrowth：XPalette 66 格（4 组×22 角色
 *     中的有效格）反复 setColor/setBrush（纯色刷无纹理、不钉条目），堆计数
 *     零增长、每格读回一致——证明值语义容器的 copy/deinit 空路径不误记
 *     账、不误分配。
 *
 * @note       纹理内容一律用**定值**（不掺运行期地址/序号）——否则每条
 *             用例在运行器的泄漏复核遍都会造出新内容、新池条目，把
 *             `[INIT]` 误判成 `[LEAK]`。⑥ 的 300 种内容由下标确定性派生，
 *             复核遍逐像素同内容 ⇒ 全部命中内容键去重。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XPIXMAP_ON

#include "XBrush.h"
#include "XGradient.h"
#include "XLinearGradient.h"
#include "XPixmap.h"
#include "XImage.h"
#include "XPainter.h"
#include "XGraphicsView.h"
#include "XGraphicsScene.h"
#include "XMdiArea.h"
#include "XPalette.h"
#include "XWidget.h"
#include "XClass.h"
#include "XMemory.h"
#if XWIDGET_ON
#include "XGraphicsOpacityEffect.h" /* B8 key=brushtrim：掩码存储点泄漏回归。 */
#endif

/* 「连设」次数：任务书 ① 指定 100 次。 */
#define XBP_REPEAT 100

/** @brief 当前框架分配器在用字节（系统堆 + 多级池 + 可变池，同 xq_mem_now）。 */
static size_t xbp_memNow(void)
{
    XMemoryStatistics sys = XMemory_statistics_2(XMEMORY_TYPE_SYSTEM);
    XMemoryStatistics mp = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
    XMemoryStatistics vp = XMemory_statistics_2(XMEMORY_TYPE_VARIABLEPOOL);
    return sys.systemBytes + mp.poolUsedBytes + vp.poolUsedBytes;
}

/**
 * @brief 造一张 size×size 的 2×2 块棋盘图（同 XGraphicsViewAlignTest ③ 口径）。
 * @details 以 `((x/2)+(y/2))&1` 交替 base/accent：4×4 时左上/右下 2×2 为
 *          base、右上/左下为 accent，横纵周期均为 4。
 */
static void xbp_makeChecker(XImage* img, int size, uint32_t base, uint32_t accent)
{
    int x;
    int y;
    XImage_init_ex(img, size, size, XImageFormat_ARGB32);
    XImage_fill(img, base);
    for (y = 0; y < size; ++y)
        for (x = 0; x < size; ++x)
            if ((((x / 2) + (y / 2)) & 1) != 0)
                XImage_setPixel(img, x, y, accent);
}

/** @brief XImage → XPixmap（拷贝构造一次；输出由调用方 XClassDeinit）。 */
static void xbp_imageToPixmap(const XImage* img, XPixmap* out)
{
    XMemset(out, 0, sizeof(*out)); /* 裸栈清零：防 init 的 vtable 探测读栈垃圾。 */
    XPixmap_fromImage(img, 0, out);
}

/* ==================== ① 同纹理设 100 次：第二轮 +0 ==================== */

/**
 * @brief 改前必挂的核心场景：同一条纹理设 100 次不应产生 100 份归属副本。
 * @details 判据三层：
 *          ① 100 次调用返回的 XBrush_texture 指针恒等（同指针复用，
 *             不拷第二份）——改前每次都是新拷贝指针，首条断言即失败；
 *          ② 第二轮 100 次堆计数与第一轮结束时完全一致（+0）——改前
 *             每轮都新增 100 份副本 + 100 条池条目，线性增长；
 *          ③ 源 XPixmap 释放后画刷纹理仍非空且像素不变（归属语义保留）。
 */
XQ_TEST(XBrushPool, repeat100SecondRoundZeroGrowth)
{
    XImage tile;
    XPixmap pm;
    XBrush brush;
    const XPixmap* owned0;
    size_t before;
    size_t afterFirst;
    size_t afterSecond;
    long long firstDelta;
    long long secondDelta;
    int samePtr = 1;
    int i;

    XBrush_init(&brush);
    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    /* 先设一次拿到基线归属指针（池可能在前面用例里已建过同内容条目）。 */
    XBrush_setTexture(&brush, &pm);
    owned0 = XBrush_texture(&brush);
    XQ_CHECK_PTR(owned0);

    before = xbp_memNow();
    for (i = 0; i < XBP_REPEAT; ++i) {
        XBrush_setTexture(&brush, &pm);
        if (XBrush_texture(&brush) != owned0) samePtr = 0;
    }
    afterFirst = xbp_memNow();
    firstDelta = (long long)afterFirst - (long long)before;

    for (i = 0; i < XBP_REPEAT; ++i) {
        XBrush_setTexture(&brush, &pm);
        if (XBrush_texture(&brush) != owned0) samePtr = 0;
    }
    afterSecond = xbp_memNow();
    secondDelta = (long long)afterSecond - (long long)afterFirst;

    XQ_CHECK_MSG(samePtr, "同纹理 %d 次拿到了不同的归属指针", XBP_REPEAT);
    XQ_CHECK_MSG(secondDelta == 0,
                 "第二轮 %d 次堆增长 %+lld 字节（首轮 %+lld）",
                 XBP_REPEAT, secondDelta, firstDelta);
    XQ_CHECK(XBrush_style(&brush) == XBrushStyle_TexturePattern);

    /* 归属语义：源像素图释放后，池内副本仍持有同一份像素数据。 */
    XClassDeinit((XClass*)&pm);
    {
        XImage got;
        XQ_CHECK_PTR(XBrush_texture(&brush));
        XQ_CHECK(!XPixmap_isNull(XBrush_texture(&brush)));
        XMemset(&got, 0, sizeof(got));
        XImage_init(&got);
        XPixmap_toImage(XBrush_texture(&brush), &got);
        XQ_EQ_I64(XImage_pixel(&got, 0, 0), 0xFFFF0000u);
        XQ_EQ_I64(XImage_pixel(&got, 2, 0), 0xFF0000FFu);
        XQ_EQ_I64(XImage_pixel(&got, 2, 2), 0xFFFF0000u);
        XClassDeinit((XClass*)&got);
    }

    XClassDeinit((XClass*)&tile);
}

/* ==================== ② 不同指针同内容：按内容指纹去重 ==================== */

/**
 * @brief 两张内容相同的独立 XPixmap 共用同一份池内归属副本。
 * @details 判据：
 *          ① 两图内容指纹相同（前提，框架既有 API 的语义保证）；
 *          ② 两把画刷的 XBrush_texture 指针相同（内容键去重落地）；
 *          ③ 内容改动（XPixmap_fill 走 COW detach + touch）后重新设置：
 *             轨迹与旧副本分离，且旧的画刷纹理像素不被污染；
 *          ④ 两源释放后两把画刷的纹理仍有效（池内副本独立持有）。
 */
XQ_TEST(XBrushPool, contentDedupeThenDistinct)
{
    XImage imgA;
    XImage imgB;
    XPixmap pmA;
    XPixmap pmB;
    XBrush ba;
    XBrush bb;
    const XPixmap* shared;
    uint64_t fpA;
    uint64_t fpB;
    uint64_t fpAfterFill;

    xbp_makeChecker(&imgA, 3, 0xFF102030u, 0xFF405060u);
    xbp_makeChecker(&imgB, 3, 0xFF102030u, 0xFF405060u);
    xbp_imageToPixmap(&imgA, &pmA);
    xbp_imageToPixmap(&imgB, &pmB);
    XQ_REQUIRE(!XPixmap_isNull(&pmA) && !XPixmap_isNull(&pmB));

    fpA = XPixmap_contentFingerprint(&pmA);
    fpB = XPixmap_contentFingerprint(&pmB);
    XQ_CHECK_MSG(fpA != 0 && fpA == fpB,
                 "同内容指纹应相同：A=%llu B=%llu",
                 (unsigned long long)fpA, (unsigned long long)fpB);

    XBrush_init(&ba);
    XBrush_init(&bb);
    XBrush_setTexture(&ba, &pmA);
    XBrush_setTexture(&bb, &pmB);
    shared = XBrush_texture(&ba);
    XQ_CHECK_PTR(shared);
    XQ_CHECK_MSG(XBrush_texture(&bb) == shared,
                 "不同指针同内容未按内容键去重");
    /* 内容键去重的直接推论：描述符逐字段相等（XBrush_isEqual 按值比）。 */
    XQ_CHECK(XBrush_isEqual(&ba, &bb));

    /* 内容改动：B 脱离共享副本，旧的画刷 A 不受污染。 */
    XPixmap_fill(&pmB, 0xFF00FF00u);
    fpAfterFill = XPixmap_contentFingerprint(&pmB);
    XQ_CHECK_MSG(fpAfterFill != fpA, "fill 后内容指纹应变化");
    XBrush_setTexture(&bb, &pmB);
    XQ_CHECK_MSG(XBrush_texture(&bb) != shared,
                 "内容变化后不应复用旧归属副本");
    {
        XImage gotA;
        XImage gotB;
        uint32_t pxA;
        uint32_t pxB;
        XMemset(&gotA, 0, sizeof(gotA));
        XMemset(&gotB, 0, sizeof(gotB));
        XImage_init(&gotA);
        XImage_init(&gotB);
        XPixmap_toImage(XBrush_texture(&ba), &gotA);
        XPixmap_toImage(XBrush_texture(&bb), &gotB);
        pxA = XImage_pixel(&gotA, 0, 0);
        pxB = XImage_pixel(&gotB, 0, 0);
        XQ_CHECK_MSG(pxA == 0xFF102030u, "画刷 A 被内容改动污染：0x%08X", pxA);
        XQ_CHECK_MSG(pxB != pxA, "画刷 B 未取到新内容：0x%08X", pxB);
        XClassDeinit((XClass*)&gotA);
        XClassDeinit((XClass*)&gotB);
    }

    /* 源释放后两把画刷的纹理仍有效（池拥有归属副本）。 */
    XClassDeinit((XClass*)&pmA);
    XClassDeinit((XClass*)&pmB);
    XQ_CHECK_PTR(XBrush_texture(&ba));
    XQ_CHECK_PTR(XBrush_texture(&bb));
    XQ_CHECK(!XPixmap_isNull(XBrush_texture(&ba)));
    XQ_CHECK(!XPixmap_isNull(XBrush_texture(&bb)));

    XClassDeinit((XClass*)&imgA);
    XClassDeinit((XClass*)&imgB);
}

/* ==================== ③ 纹理笔刷绘制像素与改前一致 ==================== */

/**
 * @brief XGraphicsView 背景纹理路径的逐格回归（复用 ⑫ 背景笔刷用例口径）。
 * @details tile = 4×4 棋盘（左上/右下红、右上/左下蓝），64×64 视口逐格
 *          对拍期望色；随后再设 100 次纹理并重复渲染，像素必须逐格不变
 *          ——去重的只是归属副本的份数，不是绘制结果。
 *          最后释放源 XPixmap 再渲染一次：仍按同相位出图（归属副本
 *          持有像素数据，无悬垂、无空纹理）。
 */
XQ_TEST(XBrushPool, texturePixelsUnchanged)
{
    XGraphicsScene* scene = XGraphicsScene_create();
    XGraphicsView* view = XGraphicsView_create(NULL, 0);
    XImage tile;
    XImage img;
    XPixmap pm;
    XPainter painter;
    XBrush brush;
    XRectF r;
    int i;

    XQ_REQUIRE(scene != NULL && view != NULL);
    r.x = 0.0f;
    r.y = 0.0f;
    r.width = 64.0f;
    r.height = 64.0f;
    XGraphicsScene_setSceneRect(scene, &r);
    XGraphicsView_setScene(view, scene);
    XWidget_resize((XWidget*)view, 64, 64);

    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);
    XGraphicsView_setBackgroundBrush(view, &brush);

    XMemset(&img, 0, sizeof(img));
    XImage_init_ex(&img, 64, 64, XImageFormat_ARGB32);
    XImage_fill(&img, 0u);
    XPainter_init(&painter, NULL);
    XQ_REQUIRE(XPainter_begin_image(&painter, &img));
    XGraphicsView_renderViewport(view, &painter, NULL);
    XPainter_deinit(&painter);

    /* 棋盘相位：块 (x/2+y/2) 为偶数 = 红、奇数 = 蓝。 */
    XQ_EQ_I64(XImage_pixel(&img, 0, 0), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 1, 1), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 2, 0), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 3, 1), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 0, 2), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 2, 2), 0xFFFF0000u);
    /* 周期 4：第二块与第一块逐格同相（列/行都验）。 */
    XQ_EQ_I64(XImage_pixel(&img, 4, 0), XImage_pixel(&img, 0, 0));
    XQ_EQ_I64(XImage_pixel(&img, 6, 2), XImage_pixel(&img, 2, 2));
    XQ_EQ_I64(XImage_pixel(&img, 0, 4), XImage_pixel(&img, 0, 0));
    XQ_EQ_I64(XImage_pixel(&img, 63, 63), XImage_pixel(&img, 3, 3));

    /* 连设 100 次后再画：像素逐格不变（去重不改变绘制结果）。 */
    for (i = 0; i < XBP_REPEAT; ++i)
        XBrush_setTexture(&brush, &pm);
    XImage_fill(&img, 0u);
    XPainter_init(&painter, NULL);
    XQ_REQUIRE(XPainter_begin_image(&painter, &img));
    XGraphicsView_renderViewport(view, &painter, NULL);
    XPainter_deinit(&painter);
    XQ_EQ_I64(XImage_pixel(&img, 0, 0), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 2, 0), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 0, 2), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 2, 2), 0xFFFF0000u);

    /* 源释放后仍按同相位出图（归属副本持有像素，无悬垂）。 */
    XClassDeinit((XClass*)&pm);
    XImage_fill(&img, 0u);
    XPainter_init(&painter, NULL);
    XQ_REQUIRE(XPainter_begin_image(&painter, &img));
    XGraphicsView_renderViewport(view, &painter, NULL);
    XPainter_deinit(&painter);
    XQ_EQ_I64(XImage_pixel(&img, 0, 0), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 2, 0), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 2, 2), 0xFFFF0000u);

    XGraphicsView_setBackgroundBrush(view, NULL);
    XClassDeinit((XClass*)&img);
    XClassDeinit((XClass*)&tile);
    XClassDelete((XClass*)view);
    XClassDelete((XClass*)scene);
}

/* ==================== ⑤ 同指针重新装载：不得返回陈旧副本 ==================== */

/**
 * @brief 同一个 XPixmap 对象换内容后，身份判据必须看到「平台数据实例变了」。
 * @details 指针优先判据是「同指针 **且** 同 XPixmap_cacheKey」——若只看
 *          指针，调用方把同一个 XPixmap 重新装载（XPixmap_fromImage 重新
 *          init，地址不变、平台数据与像素内容全换）后仍会拿到旧副本。
 *          本用例在同一栈地址上先后装载两份不同内容，断言缓存键变化、
 *          归属副本指针变化、像素取到新内容。
 */
XQ_TEST(XBrushPool, samePointerReinitUsesNewContent)
{
    XImage imgA;
    XImage imgB;
    XPixmap pm;
    XBrush brush;
    const XPixmap* first;
    int64_t keyA;
    int64_t keyB;

    xbp_makeChecker(&imgA, 4, 0xFF112233u, 0xFF445566u);
    xbp_makeChecker(&imgB, 4, 0xFF778899u, 0xFFAABBCCu);
    XMemset(&pm, 0, sizeof(pm));
    XPixmap_fromImage(&imgA, 0, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));
    keyA = XPixmap_cacheKey(&pm);

    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);
    first = XBrush_texture(&brush);
    XQ_CHECK_PTR(first);

    /* 同地址重装载：指针相同，但平台数据实例与像素内容都变了。 */
    XPixmap_fromImage(&imgB, 0, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));
    keyB = XPixmap_cacheKey(&pm);
    XQ_CHECK_MSG(keyA != keyB, "重装载后实例序列号未变：%lld", (long long)keyA);

    XBrush_setTexture(&brush, &pm);
    XQ_CHECK_MSG(XBrush_texture(&brush) != first,
                 "同指针重装载后仍复用了旧归属副本");
    {
        XImage got;
        XMemset(&got, 0, sizeof(got));
        XImage_init(&got);
        XPixmap_toImage(XBrush_texture(&brush), &got);
        XQ_EQ_I64(XImage_pixel(&got, 0, 0), 0xFF778899u);
        XClassDeinit((XClass*)&got);
    }

    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&imgA);
    XClassDeinit((XClass*)&imgB);
}

/* ==================== ⑥ 扩容：300 种纹理各自独立（跨旧 256 上限） ==================== */

/* 跨越旧硬上限（16 块 × 16 条 = 256 条）的纹理种数：下标 255 是旧实现的
 * 「最后一条」，下标 256 起旧实现会回落复用它。 */
#define XBP_DISTINCT 300

/** @brief 第 i 种纹理的确定性基色（同 i 两遍运行同色 ⇒ 复核遍可复用条目）。 */
static uint32_t xbp_texBase(int i)
{
    /* 4099 为奇数 ⇒ i∈[0,300) 时低 24 位互不相同，300 张图内容两两不同；
     * 只由 i 决定，不掺地址/序号（否则泄漏复核遍会造出新池条目）。 */
    return 0xFF000000u | (((uint32_t)i * 4099u + 0x1234u) & 0x00FFFFFFu);
}

/** @brief 第 i 种纹理的伴色：翻转低 8 位，保证每张图两像素可判别。 */
static uint32_t xbp_texAccent(int i)
{
    return xbp_texBase(i) ^ 0x000000FFu;
}

/** @brief 造第 i 种 2×2 纹理：基色填充 + (1,1) 伴色（平铺周期 2）。 */
static bool xbp_makeTex(XPixmap* out, int i)
{
    XImage tile;
    if (!out) return false;
    XMemset(&tile, 0, sizeof(tile));
    XImage_init_ex(&tile, 2, 2, XImageFormat_ARGB32);
    XImage_fill(&tile, xbp_texBase(i));
    XImage_setPixel(&tile, 1, 1, xbp_texAccent(i));
    XMemset(out, 0, sizeof(*out));
    XPixmap_fromImage(&tile, 0, out);
    XClassDeinit((XClass*)&tile);
    return !XPixmap_isNull(out);
}

/** @brief 判一张归属副本的像素是否等于第 i 种内容（2×2 两格都对拍）。 */
static bool xbp_texMatches(const XPixmap* pm, int i)
{
    XImage got;
    bool ok;
    if (!pm) return false;
    XMemset(&got, 0, sizeof(got));
    XImage_init(&got);
    XPixmap_toImage(pm, &got);
    ok = XImage_width(&got) == 2 && XImage_height(&got) == 2 &&
         XImage_pixel(&got, 0, 0) == xbp_texBase(i) &&
         XImage_pixel(&got, 1, 1) == xbp_texAccent(i);
    XClassDeinit((XClass*)&got);
    return ok;
}

/**
 * @brief 300 种不同内容纹理各自独立：不串图、跨旧 256 上限、重设零增长。
 * @details 判据（任务书扩容四项）：
 *          ① 300 次设置拿到的归属指针**两两不同**——重点是
 *             owned[255] != owned[256]（旧实现在此回落复用 ⇒ 断言必红）；
 *          ② 每条归属副本的像素都等于自己那一种内容（不是别人的）；
 *          ③ 池统计：条目数 ≥ 300（旧硬上限 256 永远到不了）、块表容量
 *             ≥ 已分配块数；
 *          ④ 第二轮重设同一批 300 条：堆计数 +0、归属指针不变、池规模
 *             （条目/块数/容量）不变、去重命中恰好 +300；
 *          ⑤ 经 XGraphicsView 纹理路径对 255/256 两条逐格对拍（串图会
 *             在这里显示成别人的底色）；
 *          ⑥ 源像素图全部释放后抽查 5 条（含边界）仍持有各自像素。
 * @note       第一遍会新建 300 条池条目（运行器判 `[INIT]`，复核遍因内容
 *             确定性而全部命中内容键去重、零增长）。
 */
XQ_TEST(XBrushPool, threeHundredTexturesStayIndependent)
{
    XPixmap srcs[XBP_DISTINCT];
    const XPixmap* owned[XBP_DISTINCT];
    XBrush brush;
    XBrushTexturePoolStats st1;
    XBrushTexturePoolStats st2;
    size_t before;
    size_t after;
    long long repeatDelta;
    int missing = 0;
    int styleBad = 0;
    int dupPairs = 0;
    int ptrDrift = 0;
    int badPixels = 0;
    int firstBad = -1;
    int i;
    int j;

    XMemset(srcs, 0, sizeof(srcs));
    XMemset(owned, 0, sizeof(owned));
    XBrush_init(&brush);

    /* ---- 第一遍：300 种不同内容各建一张纹理并设进画刷 ---- */
    for (i = 0; i < XBP_DISTINCT; ++i) {
        if (!xbp_makeTex(&srcs[i], i)) {
            ++missing;
            continue;
        }
        XBrush_setTexture(&brush, &srcs[i]);
        owned[i] = XBrush_texture(&brush);
        if (!owned[i]) {
            ++missing;
            continue;
        }
        if (XBrush_style(&brush) != XBrushStyle_TexturePattern) ++styleBad;
    }
    XQ_CHECK_MSG(missing == 0, "%d 张纹理没有拿到归属条目（扩容失败？）", missing);
    XQ_CHECK_MSG(styleBad == 0, "%d 张纹理没切到 TexturePattern", styleBad);

    /* ① 两两不同：旧实现在第 257 条起回落到第 256 条 ⇒ 重复对成群。 */
    for (i = 0; i < XBP_DISTINCT; ++i)
        for (j = i + 1; j < XBP_DISTINCT; ++j)
            if (owned[i] && owned[i] == owned[j]) ++dupPairs;
    XQ_CHECK_MSG(dupPairs == 0, "%d 对纹理共用了同一归属副本（串图）", dupPairs);
    XQ_CHECK_MSG(owned[255] != owned[256],
                 "第 257 种纹理（下标 256）复用了第 256 种（下标 255）的副本");
    XQ_CHECK(owned[256] != owned[299]);

    /* ③ 池规模：条目数越过旧硬上限 256 才算扩容生效。 */
    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_entryCount >= XBP_DISTINCT,
                 "纹理池只登记 %d 条，少于 %d（扩容未生效）",
                 st1.m_entryCount, XBP_DISTINCT);
    XQ_CHECK_MSG(st1.m_chunkTableCapacity >= st1.m_chunkCount,
                 "块表容量 %d 小于已分配块数 %d",
                 st1.m_chunkTableCapacity, st1.m_chunkCount);

    /* ④ 第二轮重设：零增长、零换条目、池规模不变、命中恰好 300 次。 */
    before = xbp_memNow();
    for (i = 0; i < XBP_DISTINCT; ++i) {
        if (XPixmap_isNull(&srcs[i])) continue;
        XBrush_setTexture(&brush, &srcs[i]);
        if (XBrush_texture(&brush) != owned[i]) ++ptrDrift;
    }
    after = xbp_memNow();
    repeatDelta = (long long)after - (long long)before;
    XQ_CHECK_MSG(ptrDrift == 0, "重设后有 %d 条纹理换了归属副本", ptrDrift);
    XQ_CHECK_MSG(repeatDelta == 0, "重设 %d 条纹理堆增长 %+lld 字节",
                 XBP_DISTINCT, repeatDelta);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_entryCount == st1.m_entryCount &&
                 st2.m_chunkCount == st1.m_chunkCount &&
                 st2.m_chunkTableCapacity == st1.m_chunkTableCapacity,
                 "重设后池规模变化：条目 %d→%d、块 %d→%d、容量 %d→%d",
                 st1.m_entryCount, st2.m_entryCount,
                 st1.m_chunkCount, st2.m_chunkCount,
                 st1.m_chunkTableCapacity, st2.m_chunkTableCapacity);
    XQ_CHECK_MSG(st2.m_dedupeHits - st1.m_dedupeHits == (uint64_t)XBP_DISTINCT,
                 "重设 %d 次只命中 %llu 次去重",
                 XBP_DISTINCT,
                 (unsigned long long)(st2.m_dedupeHits - st1.m_dedupeHits));

    /* ② 每条归属副本的像素都是自己的内容（覆盖跨旧上限整段）。 */
    for (i = 0; i < XBP_DISTINCT; ++i) {
        if (!owned[i]) continue;
        if (!xbp_texMatches(owned[i], i)) {
            if (firstBad < 0) firstBad = i;
            ++badPixels;
        }
    }
    XQ_CHECK_MSG(badPixels == 0, "%d 张归属纹理内容不对（首个下标 %d）",
                 badPixels, firstBad);

    /* ⑤ 绘制路径逐格对拍：相邻两条（255/256）底色必不同。 */
    {
        XGraphicsScene* scene = XGraphicsScene_create();
        XGraphicsView* view = XGraphicsView_create(NULL, 0);
        XRectF r;
        int probe[2];
        int k;
        XQ_REQUIRE(scene != NULL && view != NULL);
        r.x = 0.0f;
        r.y = 0.0f;
        r.width = 64.0f;
        r.height = 64.0f;
        XGraphicsScene_setSceneRect(scene, &r);
        XGraphicsView_setScene(view, scene);
        XWidget_resize((XWidget*)view, 64, 64);
        probe[0] = 255;
        probe[1] = 256;
        for (k = 0; k < 2; ++k) {
            int idx = probe[k];
            XImage img;
            XPainter painter;
            XBrush render;
            XBrush_init(&render);
            XBrush_setTexture(&render, &srcs[idx]);
            XGraphicsView_setBackgroundBrush(view, &render);
            XMemset(&img, 0, sizeof(img));
            XImage_init_ex(&img, 64, 64, XImageFormat_ARGB32);
            XImage_fill(&img, 0u);
            XPainter_init(&painter, NULL);
            XQ_REQUIRE(XPainter_begin_image(&painter, &img));
            XGraphicsView_renderViewport(view, &painter, NULL);
            XPainter_deinit(&painter);
            /* 2×2 平铺：偶数格基色、奇数格伴色（周期 2）。 */
            XQ_EQ_I64(XImage_pixel(&img, 0, 0), xbp_texBase(idx));
            XQ_EQ_I64(XImage_pixel(&img, 1, 1), xbp_texAccent(idx));
            XQ_EQ_I64(XImage_pixel(&img, 2, 2), xbp_texBase(idx));
            XQ_EQ_I64(XImage_pixel(&img, 3, 1), xbp_texAccent(idx));
            XClassDeinit((XClass*)&img);
        }
        XGraphicsView_setBackgroundBrush(view, NULL);
        XClassDelete((XClass*)view);
        XClassDelete((XClass*)scene);
    }

    /* ⑥ 源全部释放后，池内副本仍各自持有自己的像素（归属语义 × 300 条）。 */
    for (i = 0; i < XBP_DISTINCT; ++i)
        XClassDeinit((XClass*)&srcs[i]);
    {
        int chk[5];
        int k;
        chk[0] = 0;
        chk[1] = 1;
        chk[2] = 255;
        chk[3] = 256;
        chk[4] = 299;
        for (k = 0; k < 5; ++k) {
            int idx = chk[k];
            XQ_CHECK_MSG(owned[idx] && xbp_texMatches(owned[idx], idx),
                         "源释放后第 %d 张归属纹理失效", idx);
        }
    }
}

/* ==================== ⑦ 空值语义：Qt 6.8 清空口径 ==================== */

/**
 * @brief 清纹理按 Qt 6.8 落 NoBrush，且只影响本画刷（值副本不受牵连）。
 * @details Qt 6.8 原文判据是 **isNull 而不是指针为空**：
 *          `QBrush::setTexture(const QPixmap&)`（qbrush.cpp:726-736）走
 *          `pixmap.isNull()` 分支、`QBrush::setTextureImage(const QImage&)`
 *          （qbrush.cpp:774-784）走 `image.isNull()` —— 故「指针非空但对象
 *          为空」也必须落 detach(Qt::NoBrush)，且不得登记「空图」池条目。
 *          旧实现两者都只判指针非空且保留旧样式，与 Qt 不符。
 *          判据：
 *          ① 设纹理 ⇒ TexturePattern；传 NULL ⇒ NoBrush 且纹理槽 NULL；
 *          ② 清空前拍的**值副本**（`copy = brush`，生产代码同款隐式拷贝）
 *             仍是 TexturePattern 且纹理指针不变——证明清空走的是新条目、
 *             没动共享数据块，也没有任何「回收」动作；
 *          ③ 清空后重设同一纹理仍取回**同一条目**（池条目未销毁）；
 *          ④ 纹理图像槽同口径，且两槽互斥；
 *          ⑤ 空对象（`XPixmap_init` / `XImage_init` 后 isNull 为真、指针
 *             非空）：样式落 NoBrush、纹理槽/借用槽为 NULL，且池条目数
 *             不因「空图」而增长（回归锁：判据必须是 isNull）。
 */
XQ_TEST(XBrushPool, clearTextureFallsBackToNoBrush)
{
    XPixmap pm;
    XImage img;
    XBrush brush;
    XBrush copy;
    const XPixmap* owned;

    XQ_REQUIRE(xbp_makeTex(&pm, 0));
    XMemset(&img, 0, sizeof(img));
    XImage_init_ex(&img, 2, 2, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFF204060u);

    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);
    owned = XBrush_texture(&brush);
    XQ_CHECK_PTR(owned);
    XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_TexturePattern);

    /* ② 值副本（隐式结构体赋值 = 生产代码的拷贝方式）先拍一份。 */
    copy = brush;
    XBrush_setTexture(&brush, NULL);
    XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_NoBrush);
    XQ_CHECK(XBrush_texture(&brush) == NULL);
    XQ_EQ_I64(XBrush_style(&copy), XBrushStyle_TexturePattern);
    XQ_CHECK_MSG(XBrush_texture(&copy) == owned, "清空操作改动了值副本的纹理");

    /* ③ 池条目没被销毁：重设同一纹理取回同一条目。 */
    XBrush_setTexture(&brush, &pm);
    XQ_CHECK_MSG(XBrush_texture(&brush) == owned,
                 "清空后重设同一纹理没取回原条目（条目被回收了？）");

    /* ④ 纹理图像槽：设图像清纹理，传 NULL ⇒ NoBrush。
     * B5（key=brushcontract）起该槽是**池内拥有副本**（不再是调用方
     * 借用）：指针必然不等于调用方的 &img，但内容等价且源可释放。 */
    XBrush_setTextureImage(&brush, &img);
    XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_TexturePattern);
    XQ_CHECK(XBrush_texture(&brush) == NULL);
    XQ_CHECK_PTR(XBrush_textureImage(&brush));
    XQ_CHECK_MSG(XBrush_textureImage(&brush) != &img,
                 "纹理图像槽仍保存调用方借用指针（未改为池内拥有副本）");
    XQ_CHECK_MSG(!XImage_isNull(XBrush_textureImage(&brush)),
                 "池内纹理图像副本为空");
    XBrush_setTextureImage(&brush, NULL);
    XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_NoBrush);
    XQ_CHECK(XBrush_textureImage(&brush) == NULL);

    /* ⑤ 空对象（指针非空、isNull 为真）：Qt 判据是 isNull。 */
    {
        XPixmap emptyPm;
        XImage emptyImg;
        XBrushTexturePoolStats stBefore;
        XBrushTexturePoolStats stAfter;

        XMemset(&emptyPm, 0, sizeof(emptyPm));
        XMemset(&emptyImg, 0, sizeof(emptyImg));
        XPixmap_init(&emptyPm);
        XImage_init(&emptyImg);
        XQ_CHECK_MSG(XPixmap_isNull(&emptyPm), "XPixmap_init 后应为空像素图");
        XQ_CHECK_MSG(XImage_isNull(&emptyImg), "XImage_init 后应为空图像");

        /* 先设成真纹理，再用空对象覆盖：判据错成「指针非空」时会停在
         * TexturePattern 并把空图登记进池。 */
        XBrush_setTexture(&brush, &pm);
        XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_TexturePattern);
        stBefore = XBrush_texturePoolStats();
        XBrush_setTexture(&brush, &emptyPm);
        stAfter = XBrush_texturePoolStats();
        XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_NoBrush);
        XQ_CHECK_MSG(XBrush_texture(&brush) == NULL,
                     "空像素图（指针非空）被当成纹理登记了");
        XQ_CHECK_MSG(stAfter.m_entryCount == stBefore.m_entryCount,
                     "空像素图让归属池条目从 %d 涨到 %d",
                     stBefore.m_entryCount, stAfter.m_entryCount);

        XBrush_setTextureImage(&brush, &img);
        XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_TexturePattern);
        XBrush_setTextureImage(&brush, &emptyImg);
        XQ_EQ_I64(XBrush_style(&brush), XBrushStyle_NoBrush);
        XQ_CHECK_MSG(XBrush_textureImage(&brush) == NULL,
                     "空图像（指针非空）被当成纹理图像借用槽了");

        XClassDeinit((XClass*)&emptyPm);
        XClassDeinit((XClass*)&emptyImg);
    }

    XClassDeinit((XClass*)&img);
    XClassDeinit((XClass*)&pm);
}

/* ==================== ⑧ B5：显式引用计数 + 安全 Trim ==================== */

/**
 * @brief 渲染 64×64 视口到新图（调用方 XClassDeinit；失败返回 false）。
 * @details 与既有 ③ 用例同口径：空图 + XPainter begin_image + renderViewport。
 */
static bool xbp_renderView(XGraphicsView* view, XImage* img)
{
    XPainter painter;
    bool ok;
    XMemset(img, 0, sizeof(*img));
    XImage_init_ex(img, 64, 64, XImageFormat_ARGB32);
    XImage_fill(img, 0u);
    XPainter_init(&painter, NULL);
    ok = XPainter_begin_image(&painter, img);
    if (ok) XGraphicsView_renderViewport(view, &painter, NULL);
    XPainter_deinit(&painter);
    return ok;
}

/**
 * @brief ⑧ Trim 前活画刷纹理仍可绘制；copy 记账的所有者条目免于 Trim。
 * @details 验收①：XGraphicsView 的 m_backgroundBrush 是 copy/release
 *          契约的存储点——XGraphicsView_setBackgroundBrush 经 XBrush_copy
 *          对纹理条目记账。
 *          判据：
 *          ① 存储后记账 +1 累计次数增 1、持计数条目为 1；
 *          ② Trim 前绘制棋盘相位逐格正确；
 *          ③ 执行 XBrush_texturePoolTrim() 后画刷纹理仍非空、再绘制的
 *             像素与 Trim 前**逐格一致**（所有者条目不被回收）；
 *          ④ 存储点清空（setBackgroundBrush(NULL)→XBrush_deinit）后条目
 *             仍是「活着但计数归零」——Trim 之前仍可读；
 *          ⑤ 计数归零后 Trim 才回收。
 */
XQ_TEST(XBrushPool, trimKeepsRetainedBrushDrawable)
{
    XGraphicsScene* scene = XGraphicsScene_create();
    XGraphicsView* view = XGraphicsView_create(NULL, 0);
    XImage tile;
    XPixmap pm;
    XImage img;
    XBrush brush;
    XBrushTexturePoolStats st0;
    XBrushTexturePoolStats st1;
    XRectF r;

    XQ_REQUIRE(scene != NULL && view != NULL);
    r.x = 0.0f;
    r.y = 0.0f;
    r.width = 64.0f;
    r.height = 64.0f;
    XGraphicsScene_setSceneRect(scene, &r);
    XGraphicsView_setScene(view, scene);
    XWidget_resize((XWidget*)view, 64, 64);

    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));
    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);
    XQ_REQUIRE(XBrush_texture(&brush) != NULL);

    st0 = XBrush_texturePoolStats();
    XGraphicsView_setBackgroundBrush(view, &brush);
    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_retainCalls - st0.m_retainCalls == 1,
                 "存储点未对纹理条目 copy 记账（copy 侧累计 %llu→%llu）",
                 (unsigned long long)st0.m_retainCalls,
                 (unsigned long long)st1.m_retainCalls);
    XQ_CHECK_MSG(st1.m_retainedEntryCount >= 1,
                 "copy 记账后持计数条目数为 %d", st1.m_retainedEntryCount);

    /* ①b 计数配对证明：存储点重复设置同一画刷 10 次，计数不得累积
     * （XBrush_copy 内部「释放旧份额 + retain 新份额」必须成对）。 */
    {
        int k;
        for (k = 0; k < 10; ++k)
            XGraphicsView_setBackgroundBrush(view, &brush);
        st1 = XBrush_texturePoolStats();
        XQ_CHECK_MSG(st1.m_retainedEntryCount - st0.m_retainedEntryCount == 1,
                     "重复设置同一画刷后持计数条目净增 %d（应为 1，计数漏配）",
                     st1.m_retainedEntryCount - st0.m_retainedEntryCount);
        XQ_CHECK_MSG((st1.m_retainCalls - st0.m_retainCalls) -
                         (st1.m_releaseCalls - st0.m_releaseCalls) == 1,
                     "copy/deinit 记账未配对：净 +%llu（应 +1）",
                     (unsigned long long)
                         ((st1.m_retainCalls - st0.m_retainCalls) -
                          (st1.m_releaseCalls - st0.m_releaseCalls)));
        XQ_CHECK_MSG(st1.m_refsSum - st0.m_refsSum == 1,
                     "copy 计数之和净增 %llu（应 +1）",
                     (unsigned long long)(st1.m_refsSum - st0.m_refsSum));
        XQ_CHECK_MSG(st1.m_refsMax >= 1,
                     "单存储点持有但最大计数为 %d", st1.m_refsMax);
    }

    /* ② Trim 前绘制：棋盘相位（块 (x/2+y/2) 偶=红、奇=蓝）。 */
    XQ_REQUIRE(xbp_renderView(view, &img));
    XQ_EQ_I64(XImage_pixel(&img, 0, 0), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 2, 0), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 0, 2), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 2, 2), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 63, 63), XImage_pixel(&img, 3, 3));
    XClassDeinit((XClass*)&img);

    /* ③ Trim 后仍可绘制且像素逐格不变。 */
    (void)XBrush_texturePoolTrim(); /* 本条目是所有者 ⇒ 不在回收之列。 */
    XQ_CHECK_MSG(XBrush_texture(&brush) != NULL,
                 "所有者条目被 Trim 回收了");
    XQ_REQUIRE(xbp_renderView(view, &img));
    XQ_EQ_I64(XImage_pixel(&img, 0, 0), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 2, 0), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 0, 2), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 2, 2), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 63, 63), XImage_pixel(&img, 3, 3));
    XClassDeinit((XClass*)&img);

    /* ④ 存储点释放：计数归零但条目在 Trim 之前仍可读。 */
    XGraphicsView_setBackgroundBrush(view, NULL);
    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_retainedEntryCount == st0.m_retainedEntryCount,
                 "清空存储点后持计数条目数未回到基线：%d（基线 %d）",
                 st1.m_retainedEntryCount, st0.m_retainedEntryCount);
    XQ_CHECK_MSG(XBrush_texture(&brush) != NULL,
                 "deinit 后条目立即失效（回收应只发生在 Trim）");

    /* ⑤ 计数归零后 Trim 才回收（证明回收判据就是 copy/release 计数）。 */
    XQ_CHECK_MSG(XBrush_texturePoolTrim() >= 1,
                 "计数归零的条目未被 Trim 回收");
    XQ_CHECK_MSG(XBrush_texture(&brush) == NULL,
                 "Trim 回收后画刷仍返回载荷（悬垂风险）");

    XClassDelete((XClass*)view);
    XClassDelete((XClass*)scene);
    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&tile);
}

/**
 * @brief ⑨ Trim 回收计数归零条目：统计下降、堆回落、陈旧句柄失效。
 * @details 验收②（核心）：条目未被任何存储点 retain ⇒ 计数为 0 ⇒
 *          XBrush_texturePoolTrim 回收它：活跃条目数下降、空闲槽增加、
 *          池持有像素数据的引用被释放（堆计数回落）、存活画刷的陈旧
 *          句柄在 texture() 处判失效（返回 NULL，绝不悬垂）。
 *          同内容再登记拿到**新世代**条目（槽位复用但旧句柄不复活：
 *          世代核对把旧描述挡回 NULL）——这是 Trim 后槽位复用的 ABA 锁。
 */
XQ_TEST(XBrushPool, trimReclaimsUnretainedEntry)
{
    XImage src;
    XPixmap pm;
    XBrush brush;
    XBrush stale;
    const XPixmap* owned;
    XBrushTexturePoolStats st1;
    XBrushTexturePoolStats st2;
    size_t before;
    size_t atOwned;
    size_t afterTrim;
    int reclaimed;

    /* 64×64 = 16KB 像素：Trim 的堆回落必须可测量。基线必须在**造源之前**
     * 取——源图像/像素图在归属前占堆，随后源被释放、池内副本接手同一份
     * 像素数据，只看「释放源之后」的差值会被源侧释放抵消。 */
    before = xbp_memNow();
    XMemset(&src, 0, sizeof(src));
    XMemset(&pm, 0, sizeof(pm));
    xbp_makeChecker(&src, 64, 0xFF102030u, 0xFF405060u);
    xbp_imageToPixmap(&src, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);
    owned = XBrush_texture(&brush);
    XQ_REQUIRE(owned != NULL);
    stale = brush; /* 值副本：Trim 后必须是「陈旧句柄」，不得复活。 */
    /* 源释放：池内副本成为像素数据的唯一持有者。 */
    XClassDeinit((XClass*)&src);
    XClassDeinit((XClass*)&pm);
    XQ_CHECK_MSG(!XPixmap_isNull(owned), "源释放后池内载荷应仍有效");
    atOwned = xbp_memNow();
    XQ_CHECK_MSG(atOwned > before,
                 "池内载荷未占用堆：%zu → %zu", before, atOwned);

    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_retainedEntryCount == 0 ||
                 st1.m_retainedEntryCount < st1.m_entryCount,
                 "测试前提失败：本条目不应被 retain");
    reclaimed = XBrush_texturePoolTrim();
    st2 = XBrush_texturePoolStats();
    afterTrim = xbp_memNow();

    XQ_CHECK_MSG(reclaimed >= 1, "Trim 未回收任何计数归零条目（%d）", reclaimed);
    XQ_CHECK_MSG(st2.m_entryCount == st1.m_entryCount - reclaimed,
                 "条目数 %d - 回收 %d ≠ %d",
                 st1.m_entryCount, reclaimed, st2.m_entryCount);
    XQ_CHECK_MSG(st2.m_freeSlotCount == st1.m_freeSlotCount + reclaimed,
                 "空闲槽 %d + 回收 %d ≠ %d",
                 st1.m_freeSlotCount, reclaimed, st2.m_freeSlotCount);
    XQ_CHECK_MSG(st2.m_trimReclaims - st1.m_trimReclaims == (uint64_t)reclaimed,
                 "Trim 累计计数未同步");
    XQ_CHECK_MSG(XBrush_texture(&brush) == NULL,
                 "Trim 后存活画刷仍返回已回收载荷（悬垂风险）");
    XQ_CHECK_MSG(afterTrim + 8192 <= atOwned,
                 "Trim 后堆未回落：%zu → %zu（回收 %d 条）",
                 atOwned, afterTrim, reclaimed);

    /* 同内容再登记：槽位复用 ⇒ 新世代；旧值副本（stale）不得复活。 */
    {
        XImage src2;
        XPixmap pm2;
        XImage got;
        XMemset(&src2, 0, sizeof(src2));
        XMemset(&pm2, 0, sizeof(pm2));
        xbp_makeChecker(&src2, 64, 0xFF102030u, 0xFF405060u);
        xbp_imageToPixmap(&src2, &pm2);
        XQ_REQUIRE(!XPixmap_isNull(&pm2));
        XBrush_setTexture(&brush, &pm2);
        XQ_CHECK_MSG(XBrush_texture(&brush) != NULL,
                     "Trim 后同内容再登记失败（空闲槽未复用）");
        XQ_CHECK_MSG(XBrush_texture(&stale) == NULL,
                     "槽位复用后旧世代句柄复活（ABA 未挡住）");
        XMemset(&got, 0, sizeof(got));
        XImage_init(&got);
        XPixmap_toImage(XBrush_texture(&brush), &got);
        XQ_EQ_I64(XImage_pixel(&got, 0, 0), 0xFF102030u);
        XQ_EQ_I64(XImage_pixel(&got, 2, 0), 0xFF405060u);
        XClassDeinit((XClass*)&got);
        XClassDeinit((XClass*)&src2);
        XClassDeinit((XClass*)&pm2);
        /* 收尾再 Trim：本用例自建的条目全部回收，泄漏复核遍零增长。 */
        XQ_CHECK(XBrush_texturePoolTrim() >= 1);
        XQ_CHECK(XBrush_texture(&brush) == NULL);
    }
}

/**
 * @brief ⑩ 借用型复制点不误增计数；XBrush_copy/deinit 成对记账（验收③）。
 * @details copy/release 契约下有两类句柄：
 *          - **借用**：结构体赋值 / XBrush_swap / 按值传参/返回 —— 不记账；
 *          - **所有者**：XBrush_copy（+1）/ XBrush_deinit（-1）。
 *          判据：
 *          ① 借用复制前后 copy/deinit 累计次数、持计数条目数与 refsSum
 *             完全不变，借用副本仍指向同一纹理；
 *          ② XBrush_copy 使 refsSum +1、XBrush_deinit 使其回到原值
 *             （副本命中同一去重条目，不新建条目）；
 *          ③ 无所有者（仅借用）的条目可被 Trim 回收，回收后借用句柄
 *             返回 NULL 而不悬垂。
 */
XQ_TEST(XBrushPool, borrowCopiesDoNotCount)
{
    XImage tile;
    XPixmap pm;
    XBrush b;
    XBrush c;
    XBrush d;
    XBrushTexturePoolStats st1;
    XBrushTexturePoolStats st2;

    XMemset(&tile, 0, sizeof(tile));
    XMemset(&pm, 0, sizeof(pm));
    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));
    XBrush_init(&b);
    XBrush_init(&c);
    XBrush_init(&d);
    XBrush_setTexture(&b, &pm);
    XQ_REQUIRE(XBrush_texture(&b) != NULL);

    st1 = XBrush_texturePoolStats();
    c = b;                 /* 生产代码同款隐式结构体赋值（借用）。 */
    XBrush_swap(&c, &d);   /* 交换句柄（借用，不记账）。 */
    XBrush_swap(&c, &d);   /* 换回：c 再次成为 b 的借用副本。 */
    XQ_CHECK_MSG(XBrush_texture(&b) == XBrush_texture(&c),
                 "借用副本未指向同一条目");
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_retainCalls == st1.m_retainCalls,
                 "借用复制误增 copy 记账：%llu→%llu",
                 (unsigned long long)st1.m_retainCalls,
                 (unsigned long long)st2.m_retainCalls);
    XQ_CHECK_MSG(st2.m_releaseCalls == st1.m_releaseCalls,
                 "借用复制误增 deinit 记账：%llu→%llu",
                 (unsigned long long)st1.m_releaseCalls,
                 (unsigned long long)st2.m_releaseCalls);
    XQ_CHECK_MSG(st2.m_retainedEntryCount == st1.m_retainedEntryCount,
                 "借用复制改变了持计数条目数：%d→%d",
                 st1.m_retainedEntryCount, st2.m_retainedEntryCount);
    XQ_CHECK_MSG(st2.m_refsSum == st1.m_refsSum,
                 "借用复制改变计数之和：%llu→%llu",
                 (unsigned long long)st1.m_refsSum,
                 (unsigned long long)st2.m_refsSum);

    /* ② 所有者入口：XBrush_copy +1，XBrush_deinit -1（同一去重条目）。 */
    XBrush_copy(&d, &b);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum - st1.m_refsSum == 1,
                 "XBrush_copy 后计数之和净增 %lld（应 +1）",
                 (long long)(st2.m_refsSum - st1.m_refsSum));
    XQ_CHECK_MSG(st2.m_entryCount == st1.m_entryCount,
                 "XBrush_copy 不应新建条目：%d→%d",
                 st1.m_entryCount, st2.m_entryCount);
    XBrush_deinit(&d);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum == st1.m_refsSum,
                 "XBrush_deinit 后计数之和未回到 %llu（现 %llu）",
                 (unsigned long long)st1.m_refsSum,
                 (unsigned long long)st2.m_refsSum);

    /* ③ 无所有者（仅借用）⇒ Trim 全收，借用句柄返回 NULL。 */
    XQ_CHECK(XBrush_texturePoolTrim() >= 1);
    XQ_CHECK(XBrush_texture(&b) == NULL);
    XQ_CHECK(XBrush_texture(&c) == NULL);
    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&tile);
}

/**
 * @brief ⑪ setStyle(非纹理) 释放纹理载荷；texture()/textureImage() 按样式门控。
 * @details 验收④，对齐 Qt 6.8：
 *          - `QBrush::setStyle`（qbrush.cpp:653-661）同值早退；
 *          - `QBrush::detach(newStyle)`（qbrush.cpp:550-600）切到非纹理
 *            样式时新建 QBrushData，纹理载荷被丢弃；
 *          - `QBrush::texture()/textureImage()`（qbrush.cpp:709-713、
 *            750-754）只在 TexturePattern 下返回载荷。
 */
XQ_TEST(XBrushPool, setStyleNonTextureDropsPayload)
{
    XImage tile;
    XImage img;
    XPixmap pm;
    XBrush b;

    XMemset(&tile, 0, sizeof(tile));
    XMemset(&img, 0, sizeof(img));
    XMemset(&pm, 0, sizeof(pm));
    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_imageToPixmap(&tile, &pm);
    XImage_init_ex(&img, 4, 4, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFF204060u);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    XBrush_init(&b);
    XBrush_setTexture(&b, &pm);
    XQ_CHECK_PTR(XBrush_texture(&b));
    XQ_EQ_I64(XBrush_style(&b), XBrushStyle_TexturePattern);
    /* 同值早退：仍是纹理（qbrush.cpp:653-661）。 */
    XBrush_setStyle(&b, XBrushStyle_TexturePattern);
    XQ_CHECK_MSG(XBrush_texture(&b) != NULL,
                 "setStyle(同值) 竟然丢弃了纹理载荷");

    /* 切非纹理：载荷丢弃（detach 语义）。 */
    XBrush_setStyle(&b, XBrushStyle_SolidPattern);
    XQ_EQ_I64(XBrush_style(&b), XBrushStyle_SolidPattern);
    XQ_CHECK_MSG(XBrush_texture(&b) == NULL,
                 "setStyle(SolidPattern) 后 texture() 仍返回纹理");
    XQ_CHECK_MSG(XBrush_textureImage(&b) == NULL,
                 "setStyle(SolidPattern) 后 textureImage() 仍返回图像");

    /* 渐变样式同口径；纹理图像槽同样被丢弃。 */
    XBrush_setTexture(&b, &pm);
    XBrush_setStyle(&b, XBrushStyle_LinearGradientPattern);
    XQ_CHECK_MSG(XBrush_texture(&b) == NULL,
                 "setStyle(渐变) 后 texture() 仍返回纹理");    XBrush_setTextureImage(&b, &img);
    XQ_CHECK_PTR(XBrush_textureImage(&b));
    XBrush_setStyle(&b, XBrushStyle_HorPattern);
    XQ_CHECK_MSG(XBrush_textureImage(&b) == NULL,
                 "setStyle(HorPattern) 后 textureImage() 仍返回图像");

    /* 渐变/纹理互斥（Qt detach 的样式族切换）：先设渐变再设纹理，gradient
     * 必须被丢弃——否则 applyToPainter 对 TexturePattern 会走渐变分支。 */
    {
        XLinearGradient lin;
        XLinearGradient_init_ex(&lin, 0.0, 0.0, 0.0, 8.0);
        XGradient_setColorAt((XGradient*)&lin, 0.0, 0xFFFF0000u);
        XGradient_setColorAt((XGradient*)&lin, 1.0, 0xFF0000FFu);
        XBrush_setGradient(&b, (const XGradient*)&lin);
        XQ_CHECK_PTR(XBrush_gradient(&b));
        XBrush_setTexture(&b, &pm);
        XQ_CHECK_MSG(XBrush_gradient(&b) == NULL,
                     "setTexture 后残留 gradient（Qt detach 应丢弃）");
        XBrush_setGradient(&b, (const XGradient*)&lin);
        XBrush_setStyle(&b, XBrushStyle_SolidPattern);
        XQ_CHECK_MSG(XBrush_gradient(&b) == NULL,
                     "setStyle(非渐变族) 后残留 gradient");
    }

    XQ_CHECK_MSG(XBrush_texturePoolTrim() >= 1,
                 "setStyle 丢弃载荷后 Trim 未回收到任何条目");
    XClassDeinit((XClass*)&img);
    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&tile);
}

/**
 * @brief ⑫ setTextureImage 改为拥有副本：释放源图像后笔刷纹理仍有效（验收⑤）。
 * @details 旧实现把调用方 XImage 裸指针存进池条目（借用槽）⇒ 源释放后
 *          条目悬垂。现改为池内 COW 拥有副本（XImage 像素数据引用计数），
 *          判据：
 *          ① XBrush_textureImage 返回的指针 ≠ 源（副本），内容等价；
 *          ② 同内容第二张图按内容指纹去重到同一条目；
 *          ③ 释放源图像后副本仍非空，且经 XGraphicsView 纹理图像路径
 *             绘制的像素与源存活时**逐格一致**（棋盘相位）。
 */
XQ_TEST(XBrushPool, textureImageOwnedSurvivesSourceFree)
{
    XGraphicsScene* scene = XGraphicsScene_create();
    XGraphicsView* view = XGraphicsView_create(NULL, 0);
    XImage tile;
    XImage twin;
    XImage img;
    XBrush brush;
    XBrush brush2;
    XBrush copy;
    const XImage* owned;
    XRectF r;

    XQ_REQUIRE(scene != NULL && view != NULL);
    r.x = 0.0f;
    r.y = 0.0f;
    r.width = 64.0f;
    r.height = 64.0f;
    XGraphicsScene_setSceneRect(scene, &r);
    XGraphicsView_setScene(view, scene);
    XWidget_resize((XWidget*)view, 64, 64);

    XMemset(&tile, 0, sizeof(tile));
    XMemset(&twin, 0, sizeof(twin));
    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_makeChecker(&twin, 4, 0xFFFF0000u, 0xFF0000FFu);
    XBrush_init(&brush);
    XBrush_init(&brush2);
    XBrush_setTextureImage(&brush, &tile);
    owned = XBrush_textureImage(&brush);
    XQ_REQUIRE(owned != NULL);
    XQ_CHECK_MSG(owned != &tile,
                 "纹理图像槽仍是调用方借用指针（未改为池内拥有副本）");
    XQ_CHECK_MSG(!XImage_isNull(owned), "池内纹理图像副本为空");
    /* ② 同内容去重到同一条目。 */
    XBrush_setTextureImage(&brush2, &twin);
    XQ_CHECK_MSG(XBrush_textureImage(&brush2) == owned,
                 "同内容纹理图像未按内容指纹去重");

    /* 源存活时的绘制基线（棋盘相位）。 */
    XGraphicsView_setBackgroundBrush(view, &brush);
    XQ_REQUIRE(xbp_renderView(view, &img));
    XQ_EQ_I64(XImage_pixel(&img, 0, 0), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 2, 0), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 0, 2), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 2, 2), 0xFFFF0000u);
    XClassDeinit((XClass*)&img);

    /* ③ 释放源图像：副本仍有效，绘制像素逐格不变。 */
    copy = brush;
    XClassDeinit((XClass*)&tile);
    XClassDeinit((XClass*)&twin);
    XQ_CHECK_MSG(XBrush_textureImage(&brush) != NULL,
                 "源图像释放后纹理图像副本失效（悬垂）");
    XQ_CHECK_MSG(XBrush_textureImage(&copy) != NULL,
                 "值副本的纹理图像在源释放后失效");
    XQ_REQUIRE(xbp_renderView(view, &img));
    XQ_EQ_I64(XImage_pixel(&img, 0, 0), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 2, 0), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 0, 2), 0xFF0000FFu);
    XQ_EQ_I64(XImage_pixel(&img, 2, 2), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(&img, 63, 63), XImage_pixel(&img, 3, 3));
    XClassDeinit((XClass*)&img);

    XGraphicsView_setBackgroundBrush(view, NULL);
    XQ_CHECK_MSG(XBrush_texturePoolTrim() >= 1,
                 "释放存储点后 Trim 未回收纹理图像条目");
    XClassDelete((XClass*)view);
    XClassDelete((XClass*)scene);
}

/**
 * @brief ⑬ XMdiArea 存储点：setBackground(const XBrush&)/deinit 的记账配对。
 * @details 复核补强（B5 key=brushcontract）：MdiArea 的 m_backgroundBrush
 *          是 copy/release 存储点的另一处生产接线，必须锁住
 *          ① setBackground(const XBrush&) 经 XBrush_copy 记账（refsSum +1）；
 *          ② 成员自赋值不改变计数（XBrush_copy 自赋值早退）；
 *          ③ setBackground(色) 覆盖时释放旧份额（refsSum 回基线）；
 *          ④ 持有纹理时直接析构区域（不先清空）由 deinit 释放份额，
 *             随后 Trim 才能回收——deinit 配对写错时本用例必红。
 */
XQ_TEST(XBrushPool, mdiAreaDeinitReleasesTexture)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XImage tile;
    XPixmap pm;
    XBrush brush;
    XBrushTexturePoolStats st0;
    XBrushTexturePoolStats st1;
    XBrushTexturePoolStats st2;

    XQ_REQUIRE(area != NULL);
    XMemset(&tile, 0, sizeof(tile));
    XMemset(&pm, 0, sizeof(pm));
    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));
    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);
    XQ_REQUIRE(XBrush_texture(&brush) != NULL);

    st0 = XBrush_texturePoolStats();
    XMdiArea_setBackground_2(area, &brush);
    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_refsSum - st0.m_refsSum == 1,
                 "XMdiArea_setBackground(画刷) 未 copy 记账：净 +%lld",
                 (long long)(st1.m_refsSum - st0.m_refsSum));
    XQ_CHECK_MSG(st1.m_retainedEntryCount - st0.m_retainedEntryCount == 1,
                 "XMdiArea 持计数条目净增 %d（应为 1）",
                 st1.m_retainedEntryCount - st0.m_retainedEntryCount);

    /* ② 成员自赋值：XBrush_copy 的 dest==src 早退，计数不变。 */
    XMdiArea_setBackground_2(area, XMdiArea_background_2(area));
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum == st1.m_refsSum,
                 "MdiArea 自赋值改变了计数：%llu→%llu",
                 (unsigned long long)st1.m_refsSum,
                 (unsigned long long)st2.m_refsSum);

    /* ③ 纯色覆盖：释放旧纹理份额。 */
    XMdiArea_setBackground(area, 0xFF112233u);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum == st0.m_refsSum,
                 "MdiArea 换纯色后未释放纹理份额：%llu（基线 %llu）",
                 (unsigned long long)st2.m_refsSum,
                 (unsigned long long)st0.m_refsSum);

    /* ④ 再持纹理后直接析构：deinit 释放份额，Trim 回收到该条目。 */
    XMdiArea_setBackground_2(area, &brush);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum - st0.m_refsSum == 1,
                 "MdiArea 二次设置纹理未记账：净 +%lld",
                 (long long)(st2.m_refsSum - st0.m_refsSum));
    XClassDelete((XClass*)area);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum == st0.m_refsSum,
                 "MdiArea 析构未释放纹理份额：%llu（基线 %llu）",
                 (unsigned long long)st2.m_refsSum,
                 (unsigned long long)st0.m_refsSum);
    XQ_CHECK_MSG(XBrush_texturePoolTrim() >= 1,
                 "MdiArea 析构释放后 Trim 未回收到纹理条目");

    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&tile);
}

/**
 * @brief ⑭ XGraphicsView 析构释放活纹理：不先清背景直接删视图。
 * @details 复核补强：⑧/⑫ 用例删除视图前都先 setBackgroundBrush(NULL)，
 *          抓不到 deinit 配对写错。本用例**不**清空背景就直接
 *          XClassDelete(view)，断言 VX_gview_deinit 的 XBrush_deinit
 *          把所有者份额释放（refsSum 回基线），随后 Trim 回收到条目且
 *          借用画刷返回 NULL。
 */
XQ_TEST(XBrushPool, graphicsViewDeinitReleasesTexture)
{
    XGraphicsScene* scene = XGraphicsScene_create();
    XGraphicsView* view = XGraphicsView_create(NULL, 0);
    XImage tile;
    XPixmap pm;
    XBrush brush;
    XBrushTexturePoolStats st0;
    XBrushTexturePoolStats st1;
    XRectF r;

    XQ_REQUIRE(scene != NULL && view != NULL);
    r.x = 0.0f;
    r.y = 0.0f;
    r.width = 64.0f;
    r.height = 64.0f;
    XGraphicsScene_setSceneRect(scene, &r);
    XGraphicsView_setScene(view, scene);
    XWidget_resize((XWidget*)view, 64, 64);

    XMemset(&tile, 0, sizeof(tile));
    XMemset(&pm, 0, sizeof(pm));
    xbp_makeChecker(&tile, 4, 0xFFFF0000u, 0xFF0000FFu);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));
    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);

    st0 = XBrush_texturePoolStats();
    XGraphicsView_setBackgroundBrush(view, &brush);
    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_refsSum - st0.m_refsSum == 1,
                 "视图存储背景笔刷未 copy 记账：净 +%lld",
                 (long long)(st1.m_refsSum - st0.m_refsSum));

    /* 不清背景，直接析构视图（走 VX_gview_deinit）。 */
    XClassDelete((XClass*)view);
    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_refsSum == st0.m_refsSum,
                 "视图析构未释放背景笔刷份额：%llu（基线 %llu）",
                 (unsigned long long)st1.m_refsSum,
                 (unsigned long long)st0.m_refsSum);
    XQ_CHECK_MSG(XBrush_texturePoolTrim() >= 1,
                 "视图析构释放后 Trim 未回收到纹理条目");
    XQ_CHECK_MSG(XBrush_texture(&brush) == NULL,
                 "Trim 后借用画刷仍返回已回收载荷");

    XClassDelete((XClass*)scene);
    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&tile);
}

/**
 * @brief ⑮ XPalette 存入的纹理画刷被钉住：Trim 后不退化（行为一致）。
 * @details 复核补强（B5 key=brushcontract）：XPalette 是值语义容器（随
 *          XStyleOption 整体结构体拷贝、无析构钩子，copy/release 的
 *          release 侧无法闭合），故 XPalette_setBrush 对纹理画刷
 *          「XBrush_copy 记账 + XBrush_texturePoolPinBrush 钉住」。
 *          判据：
 *          ① 存入后 copy 记账（refsSum +1）且条目被钉住（pinned ≥1）；
 *          ② Trim 后调色板读出的笔刷纹理仍有效、像素正确（不退化）；
 *          ③ 钉住条目免于回收：Trim 前后 pinnedEntryCount 不变、
 *             XBrush_texture 仍非 NULL。
 * @note       钉住不可撤销（条目常驻）——本用例有意不尝试回收，泄漏
 *             复核遍因内容确定性命中同一去重条目而零增长（[INIT]）。
 */
XQ_TEST(XBrushPool, paletteTexturePinnedSurvivesTrim)
{
    XPalette p = XPalette_create();
    XImage tile;
    XImage got;
    XPixmap pm;
    XBrush brush;
    XBrush out;
    XBrushTexturePoolStats st1;
    XBrushTexturePoolStats st2;

    XMemset(&tile, 0, sizeof(tile));
    XMemset(&pm, 0, sizeof(pm));
    /* 专用内容（与其它用例的红/蓝棋盘区分）：避免命中被本用例钉住的
     * 同内容条目，污染后续 Trim 用例的回收计数。 */
    xbp_makeChecker(&tile, 4, 0xFF00AA00u, 0xFF0000AAu);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));
    XBrush_init(&brush);
    XBrush_setTexture(&brush, &pm);
    XQ_REQUIRE(XBrush_texture(&brush) != NULL);

    st1 = XBrush_texturePoolStats();
    XPalette_setBrush(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Button, &brush);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum - st1.m_refsSum == 1,
                 "XPalette_setBrush 未 copy 记账：净 +%lld",
                 (long long)(st2.m_refsSum - st1.m_refsSum));
    XQ_CHECK_MSG(st2.m_pinnedEntryCount - st1.m_pinnedEntryCount == 1,
                 "XPalette_setBrush 未钉住纹理条目：净 +%d",
                 st2.m_pinnedEntryCount - st1.m_pinnedEntryCount);

    out = XPalette_brush(&p, XPaletteColorGroup_Active,
                         XPaletteColorRole_Button);
    XQ_CHECK_PTR(XBrush_texture(&out));

    /* ② 任意一次 Trim 后仍可读、像素正确（旧实现此处会退化）。 */
    (void)XBrush_texturePoolTrim();
    XQ_CHECK_MSG(XBrush_texture(&out) != NULL,
                 "调色板纹理笔刷在 Trim 后退化（条目被回收）");
    XMemset(&got, 0, sizeof(got));
    XImage_init(&got);
    XPixmap_toImage(XBrush_texture(&out), &got);
    XQ_EQ_I64(XImage_pixel(&got, 0, 0), 0xFF00AA00u);
    XQ_EQ_I64(XImage_pixel(&got, 2, 0), 0xFF0000AAu);
    XClassDeinit((XClass*)&got);

    /* ③ 钉住条目免于回收。 */
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_pinnedEntryCount >= 1,
                 "钉住计数丢失（%d）", st2.m_pinnedEntryCount);

    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&tile);
}

/* ==================== ⑯ B8：OpacityEffect 掩码存储点 retain→deinit→Trim 闭环 ==================== */

/**
 * @brief ⑯ XGraphicsOpacityEffect::m_opacityMask 长寿命存储点的完整所有权闭环。
 * @details 对应任务书「反复 set brush 后堆计数回基线、Trim 后归零对象被回收」：
 *          ① setOpacityMask(纹理画刷) 经 XBrush_copy 记账（refsSum +1）——
 *             存储点成为该纹理条目的唯一所有者；
 *          ② 反复交替 set（纹理↔纯色↔NoBrush）堆计数回基线、refsSum 不变
 *             ——释放旧份额 + retain 新份额成对，不误分配、不累积计数；
 *          ③ 所有者条目在 Trim 后仍可绘制（借用画刷纹理非空，不退化）；
 *          ④ 直接 XClassDelete 效果对象→VXGraphicsOpacityEffect_deinit 经
 *             XBrush_deinit 释放份额（refsSum 回基线）；
 *          ⑤ 随后 Trim 回收归零条目、原借用画刷纹理判失效（返回 NULL，
 *             绝不悬垂）、堆计数回落。
 * @note       纹理内容用专用定值（0xFFA0B0C0/0xFFC0D0E0），与其它用例及被
 *             ⑮ 永久钉住的内容都不碰撞，保证回收计数可判；栈资源全部自收，
 *             --leak-tolerance=0 复核遍因内容确定性零增长。
 */
#if XWIDGET_ON
XQ_TEST(XBrushPool, opacityEffectMaskRetainedThenTrimReclaims)
{
    XGraphicsOpacityEffect* effect;
    XImage tile;
    XPixmap pm;
    XBrush tex;
    XBrush solid;
    XBrush out;
    XBrushTexturePoolStats st0;
    XBrushTexturePoolStats st1;
    XBrushTexturePoolStats st2;
    size_t before;
    size_t after;
    int i;

    effect = XGraphicsOpacityEffect_create();
    XQ_REQUIRE(effect != NULL);
    XMemset(&tile, 0, sizeof(tile));
    XMemset(&pm, 0, sizeof(pm));
    xbp_makeChecker(&tile, 4, 0xFFA0B0C0u, 0xFFC0D0E0u);
    xbp_imageToPixmap(&tile, &pm);
    XQ_REQUIRE(!XPixmap_isNull(&pm));

    XBrush_init(&tex);
    XBrush_setTexture(&tex, &pm);
    XQ_REQUIRE(XBrush_texture(&tex) != NULL);
    solid = XBrush_create_color(XColor_create_argb(0xFF334455u),
                                XBrushStyle_SolidPattern);

    st0 = XBrush_texturePoolStats();
    /* ① set→copy 记账 +1（setter 按值接收 XBrush；内部 XBrush_copy 记账）。 */
    XGraphicsOpacityEffect_setOpacityMask(effect, tex);
    st1 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st1.m_refsSum - st0.m_refsSum == 1,
                 "setOpacityMask 未 copy 记账：refsSum 净 +%llu（应 +1）",
                 (unsigned long long)(st1.m_refsSum - st0.m_refsSum));

    /* 预热一次（吸收池首次懒初始化），此后反复 set 的堆增长必须为零。 */
    XGraphicsOpacityEffect_setOpacityMask(effect, solid);
    XGraphicsOpacityEffect_setOpacityMask(effect, tex);
    before = xbp_memNow();
    st1 = XBrush_texturePoolStats();
    for (i = 0; i < 20; ++i) {
        XGraphicsOpacityEffect_setOpacityMask(effect, solid);
        XGraphicsOpacityEffect_setOpacityMask(effect, XBrush_create());
        XGraphicsOpacityEffect_setOpacityMask(effect, tex);
    }
    after = xbp_memNow();
    st2 = XBrush_texturePoolStats();
    /* ② 反复 set 不分配堆、不累积计数（最终状态仍为纹理画刷持有一次）。 */
    XQ_CHECK_MSG(after <= before,
                 "反复 set 掩码堆增长 %+lld 字节（%zu→%zu）",
                 (long long)after - (long long)before, before, after);
    XQ_CHECK_MSG(st2.m_refsSum == st1.m_refsSum,
                 "反复 set 掩码后计数变化：%llu→%llu（应持平）",
                 (unsigned long long)st1.m_refsSum,
                 (unsigned long long)st2.m_refsSum);

    /* ③ 所有者条目免于 Trim：读回掩码的纹理仍非空。 */
    (void)XBrush_texturePoolTrim();
    out = XGraphicsOpacityEffect_opacityMask(effect);
    XQ_CHECK_PTR(XBrush_texture(&out));

    /* ④ 直接析构效果对象：deinit 释放份额，refsSum 回基线。 */
    XClassDelete((XClass*)effect);
    st2 = XBrush_texturePoolStats();
    XQ_CHECK_MSG(st2.m_refsSum == st0.m_refsSum,
                 "效果析构未释放掩码份额：%llu（基线 %llu）",
                 (unsigned long long)st2.m_refsSum,
                 (unsigned long long)st0.m_refsSum);

    /* ⑤ 归零条目被 Trim 回收：借用画刷失效、堆回落。 */
    {
        size_t atFree = xbp_memNow();
        XQ_CHECK_MSG(XBrush_texturePoolTrim() >= 1,
                     "掩码归零条目未被 Trim 回收");
        XQ_CHECK_MSG(XBrush_texture(&tex) == NULL,
                     "Trim 回收后借用画刷仍返回载荷（悬垂风险）");
        XQ_CHECK_MSG(xbp_memNow() <= atFree,
                     "Trim 回收后堆未回落（%zu）", atFree);
    }

    XBrush_deinit(&tex); /* XBrush 是 POD 值句柄，非 XClass；借用句柄 release 为空操作。 */
    XClassDeinit((XClass*)&pm);
    XClassDeinit((XClass*)&tile);
}
#endif /* XWIDGET_ON */

/* ==================== ⑰ B8：XPalette 66 格反复 set 零增长 ==================== */

/**
 * @brief ⑰ XPalette 全格 setColor/setBrush 反复调用堆零增长、读回一致。
 * @details 调色板是值语义容器（4 组×22 角色=88 格，其中有效格 66），随
 *          XStyleOption 整体按值拷贝、无析构钩子。其 66 格 brush 槽的
 *          copy/deinit 记账对**纯色刷**是空路径（无纹理条目、不钉住），
 *          故反复 set 既不分配堆、也不误钉条目：
 *          ① N 轮遍历所有组×角色 setColor + setBrush（纯色刷）堆计数零增长；
 *          ② 钉住条目数不变（纯色刷无可钉纹理，pin 为空操作）；
 *          ③ 任意格读回颜色与最后 set 的纯色刷一致。
 * @note       不设纹理画刷——那会走 ⑮ 的钉住常驻路径（有意为之，非本用例
 *              的零增长口径）。栈上调色板无堆资源，无需 delete。
 */
#if XPALETTE_ON
XQ_TEST(XBrushPool, paletteAllSlotsRepeatedSetZeroGrowth)
{
    XPalette p;
    XBrush solid;
    XColor c;
    XBrushTexturePoolStats st1;
    XBrushTexturePoolStats st2;
    size_t before;
    size_t after;
    int i;
    int g;
    int r;

    XPalette_init_default(&p);
    solid = XBrush_create_color(XColor_create_argb(0xFF334455u),
                                XBrushStyle_SolidPattern);

/* 一遍完整 set 循环：i/g/r 与下面实测段完全相同。首遍会新建这些颜色的
 * 画刷数据池条目（懒初始化），必须在取基线之前跑掉——运行器的 [INIT]
 * 只豁免它自己跨遍的堆差，不豁免用例内的 after<=before 断言。 */
#define XBP_PALETTE_SET_ROUNDS 20
#define XBP_PALETTE_SET_ONCE()                                                  \
    for (i = 0; i < XBP_PALETTE_SET_ROUNDS; ++i) {                              \
        for (g = 0; g < XPaletteColorGroup_NColorGroups; ++g) {                 \
            for (r = 0; r < XPaletteColorRole_NColorRoles; ++r) {               \
                if (r == XPaletteColorRole_NoRole) continue;                    \
                c = XColor_create_argb(0xFF000000u |                            \
                    (uint32_t)((i * 97 + g * 13 + r) & 0x00FFFFFFu));           \
                XPalette_setColor(&p, (XPaletteColorGroup)g,                    \
                                  (XPaletteColorRole)r, c);                     \
                XPalette_setBrush(&p, (XPaletteColorGroup)g,                    \
                                  (XPaletteColorRole)r, &solid);                \
            }                                                                   \
        }                                                                       \
    }

    XBP_PALETTE_SET_ONCE(); /* 预热：吸收画刷数据池的懒初始化。 */
    st1 = XBrush_texturePoolStats();
    before = xbp_memNow();

    XBP_PALETTE_SET_ONCE(); /* 实测遍：所有颜色已 intern，堆必须零增长。 */
    after = xbp_memNow();
    st2 = XBrush_texturePoolStats();

    XQ_CHECK_MSG(after <= before,
                 "XPalette 66 格反复 set 堆增长 %+lld 字节（%zu→%zu）",
                 (long long)after - (long long)before, before, after);
    XQ_CHECK_MSG(st2.m_pinnedEntryCount == st1.m_pinnedEntryCount,
                 "纯色刷 set 误钉住纹理条目：%d→%d",
                 st1.m_pinnedEntryCount, st2.m_pinnedEntryCount);

    /* ③ 读回：最后 set 的纯色刷颜色为 0xFF334455（setBrush 覆盖 setColor）。 */
    c = XPalette_color(&p, XPaletteColorGroup_Active, XPaletteColorRole_Window);
    XQ_EQ_I64((long long)XColor_rgba(&c), (long long)0xFF334455u);
    c = XPalette_color(&p, XPaletteColorGroup_Disabled, XPaletteColorRole_Text);
    XQ_EQ_I64((long long)XColor_rgba(&c), (long long)0xFF334455u);
}
#endif /* XPALETTE_ON */

#endif /* XGUI_ON && XPIXMAP_ON */
