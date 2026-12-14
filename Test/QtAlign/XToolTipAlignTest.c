/**
 * @file       XToolTipAlignTest.c
 * @brief      XToolTip × Qt 6.8 QToolTip 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtooltip.h
 *             与本机 Qt 6.8.3 源码
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/kernel/qtooltip.cpp。
 *             关键语义：
 *             - showText 的空文本分支等价 hideText（qtooltip.cpp:441-446）；
 *             - 已可见时复用判重逐条对齐 QTipLabel::tipChanged
 *               （qtooltip.cpp:402-414 + showText 复用分支 441-457）：
 *               文本相同 且 关联控件相同 且 新兴趣点 (x,y) 仍落在**已存**
 *               矩形内 ⇒ 不移动、不重启计时；已存矩形为空时只看文本+控件
 *               （原文「If the text is the same as the currently shown
 *               tooltip, the tip will not move」，qtooltip.cpp:433-434）。
 *               传入的新 rect 不参与该比较，只在重摆/新建时落库
 *               （setTipRect，qtooltip.cpp:453）；
 *               rect 为空按 QRect::isNull 口径（宽高同为 0）与 NULL 等价；
 *               **落位恒 = 兴趣点 (x,y) + 光标偏移 (2, 光标尺寸高)**，
 *               再按目标屏**屏幕几何**逐边收边（QTipLabel::placeTip，
 *               qtooltip.cpp:369-400：`QPoint p = pos;` ⇒ `p +=
 *               QPoint(2, cursorSize.height())` ⇒ 越右/下缘回退 ⇒ 钳左/上
 *               ⇒ 再收下/右缘；边界是 `screen->geometry()`
 *               （qtooltip.cpp:385），**含任务栏/面板**，不是可用几何）。
 *               **rect 在 placeTip 里零引用**——它只服务
 *               tipChanged 判重与 mouseMoveEvent 的移出隐藏
 *               （qtooltip.cpp:329-332/402-414），故 rect 改坐标/尺寸都
 *               **不影响落位**（用例 ⑤/⑧ 锁此语义）。探针口径（任务书/
 *               既有 Qt 6.8.3 offscreen 探针，800×800、缺省 16×16 光标、
 *               提示高 24）：pos(300,200) ⇒ 观察 y=218；pos(150,790) 越底
 *               ⇒ y=760——含 Qt 顶层提示窗 2px 帧边距的 +18/+4；
 *             - 提示控件是**全局单例**（QTipLabel::instance，qtooltip.cpp:150-151），
 *               首次 showText 惰性建立；
 *             - font/palette 是模块级静态状态，setFont/setPalette 立即
 *               作用于已存在的提示控件（qtooltip.cpp:558-573）；
 *             - msecShowTime 接入到期定时（QTipLabel::restartExpireTimer，
 *               qtooltip.cpp:167-176）；
 *             - hideText 走 QTipLabel::hideTip 的 300ms 延迟隐藏
 *               （qtooltip.cpp:251-255）：淡出期间 isVisible() 仍为 true、
 *               text() 仍可取，到点才隐藏并清空（本机 Qt 6.8 探针：
 *               hideText 后立即可见=1，350ms 后=0；gaps 211）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON

#include "XToolTip.h"
#include "XWidget.h"
#include "XString.h"
#include "XFont.h"
#include "XPalette.h"
#include "XColor.h"
#include "XClass.h"
#include "XThread.h"
#include "XCoreApplication.h"
#include "XGuiApplication.h" /* screenAt：自造屏被选中的守卫（防遗留屏污染）。 */
#include "XScreen.h"   /* rect 落位的屏幕边界翻转（构造受控假屏）。 */
#if XCURSOR_ON
#include "XCursor.h"   /* 落位光标偏移的高度源（内建箭头精灵尺寸）。 */
#endif

/** @brief Qt placeTip 的光标偏移 X 分量（qtooltip.cpp:378 的 `QPoint(2, …)`）。 */
#define XTIP_OFFSET_X 2

/** @brief Qt placeTip 的光标偏移 Y 分量 = 光标尺寸高（qtooltip.cpp:373-378：
 *         `const QSize cursorSize = …cursor()->size()`；
 *         `QPoint offset(2, cursorSize.height())`）。
 *  @details 来源边界：`XCursorPlatformBackend` **没有尺寸查询钩子**
 *           （只有查/移位置与窗口应用，见 XCursor.h:234-246），也没有 Qt 的
 *           platformTheme 主题提示通道 ⇒ 实现取框架现有光标值：内建经典
 *           箭头精灵高（XCURSOR_SW_ARROW_H=19，XCursor.h:301-302）；非正值 /
 *           XCURSOR_ON=0 回落 Qt 通用缺省 (16,16) 的高（qplatformcursor.cpp:101-104）。
 *           与 Qt/xcb 缺省 24（主题 MouseCursorSize，qxcbcursor.cpp:292-297）
 *           的 5px 差额是**已知边界**。测试按同一来源取期望值，再断言
 *           「偏移 Y 恰等于光标高」这一 Qt 公式语义。 */
static int xtip_cursorHeight(void)
{
#if XCURSOR_ON
    int h = XCursor_swArrowHeight();
    return h > 0 ? h : 16;
#else
    return 16;
#endif
}

/** @brief Qt 口径的期望落位（placeTip：pos + 光标偏移，再按边界收边）。
 *  @param x 兴趣点 x；y 兴趣点 y。
 *  @param bound 收边边界 = 目标屏**屏幕几何 screen->geometry()**
 *         （qtooltip.cpp:385，整屏含任务栏）；NULL 表示不做收边。
 *  @return 期望左上角（(x+2, y+光标高)，越界时按 Qt 公式收边）。 */
static XPoint xtip_expect(int x, int y, int tipW, int tipH,
                          const XRect* bound)
{
    XPoint p;
    p.x = x + XTIP_OFFSET_X;
    p.y = y + xtip_cursorHeight();
    if (bound && bound->width > 0) {
        if (p.x + tipW > bound->x + bound->width)
            p.x -= 4 + tipW;
        if (p.x + tipW > bound->x + bound->width)
            p.x = bound->x + bound->width - tipW;
        if (p.x < bound->x)
            p.x = bound->x;
    }
    if (bound && bound->height > 0) {
        if (p.y + tipH > bound->y + bound->height)
            p.y -= 24 + tipH;
        if (p.y < bound->y)
            p.y = bound->y;
        if (p.y + tipH > bound->y + bound->height)
            p.y = bound->y + bound->height - tipH;
    }
    return p;
}

/** @brief 等待淡出定时器到点（300ms hideTimer；上限 2s 防呆）。
 * @details 定时器挂在主线程时间轮上（XTimeWheelGroup_global_init 把全局
 *          组 moveToThread(mainThread)）⇒ 每步补一拍 processEvents 让
 *          到期回调真正派发，同时给墙钟时间前进。
 * @return 已不可见返回 true。 */
static bool xtip_waitHidden(int maxMs)
{
    int waited = 0;
    while (XToolTip_isVisible() && waited < maxMs) {
        XThread_msleep(10);
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        waited += 10;
    }
    return !XToolTip_isVisible();
}

/** @brief 取 XToolTip_text() 的副本并释放，返回是否与期望串相等。 */
static bool xtip_textEquals(const char* expect)
{
    XString* text = XToolTip_text();
    const char* utf8;
    bool same;
    if (!text)
        return expect == NULL;
    utf8 = XString_toUtf8(text);
    same = (utf8 == NULL) ? (expect == NULL)
                          : (expect != NULL && strcmp(utf8, expect) == 0);
    XClassDelete((XClass*)text);
    return same;
}

/** @brief 空转 ms 毫秒：墙钟前进 + 每步补一拍事件派发（到期/淡出定时器
 *         必须经事件循环真正派发）。 */
static void xtip_pumpMs(int ms)
{
    int waited = 0;
    while (waited < ms) {
        XThread_msleep(10);
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        waited += 10;
    }
}

/** @brief 复位到「无提示」态（hideText 走 300ms 淡出，等它真正收起）。 */
static void xtip_reset(void)
{
    XToolTip_hideText();
    (void)xtip_waitHidden(2000);
}

/** @brief 当前全局提示控件（借用；尚未创建时为 NULL）。
 *  @note  X 扩展 XToolTip_tipWidget（QToolTip 无对应 API）：qt-align 宿主
 *         只建 XCoreApplication ⇒ XApplication_topLevelWidgets() 不可用，
 *         故用该入口观察落位（见 XToolTip.h 的同名声明注释）。 */
static XWidget* xtip_tip(void)
{
    return XToolTip_tipWidget();
}

/* ==================== ① 显示/隐藏生命周期 + 空文本语义 ==================== */

XQ_TEST(XToolTip, showHideLifecycle)
{
    /* 初始不可见、无文本。 */
    XQ_CHECK(!XToolTip_isVisible());
    XQ_CHECK(XToolTip_text() == NULL);

    /* showText 后可见、文本可回读。 */
    XToolTip_showText_2(10, 20, "提示文本", NULL, NULL, -1);
    XQ_CHECK(XToolTip_isVisible());
    XQ_CHECK(xtip_textEquals("提示文本"));

    /* 同文本同控件：复用分支（不改变可见性/文本）。 */
    XToolTip_showText_2(10, 20, "提示文本", NULL, NULL, -1);
    XQ_CHECK(XToolTip_isVisible());
    XQ_CHECK(xtip_textEquals("提示文本"));

    /* 换文本：可见性保持、文本更新。 */
    XToolTip_showText_2(30, 40, "另一条", NULL, NULL, 500);
    XQ_CHECK(XToolTip_isVisible());
    XQ_CHECK(xtip_textEquals("另一条"));

    /* 空文本 = hideText（qtooltip.cpp:441-446 text.isEmpty() 分支）。
     * hideText 走 300ms 延迟隐藏：淡出窗口内仍可见、文本仍可读
     * （Qt 的 QTipLabel 实例尚未 deleteLater；探针 hideText 后立即可见=1）。 */
    XToolTip_showText_2(30, 40, "", NULL, NULL, -1);
    XQ_CHECK(XToolTip_isVisible());
    XQ_CHECK(xtip_textEquals("另一条"));
    /* 到点（300ms）才真正隐藏并清空。 */
    XQ_CHECK(xtip_waitHidden(2000));
    XQ_CHECK(XToolTip_text() == NULL);

    /* XString 主版本；改文本复用会取消未决淡出。 */
    {
        XString* text = XString_create_utf8("再来");
        XQ_REQUIRE(text != NULL);
        XToolTip_showText(5, 6, text, NULL, NULL, -1);
        XQ_CHECK(XToolTip_isVisible());
        XQ_CHECK(xtip_textEquals("再来"));
        XClassDelete((XClass*)text);
    }
    /* hideText：立即仍可见（300ms 淡出），到点后隐藏且清空；已隐藏时
     * 重复调用无操作（Qt 的 instance 为空/定时器已停分支）。 */
    XToolTip_hideText();
    XQ_CHECK(XToolTip_isVisible());
    XQ_CHECK(xtip_textEquals("再来"));
    XQ_CHECK(xtip_waitHidden(2000));
    XQ_CHECK(XToolTip_text() == NULL);
    XToolTip_hideText();
    XQ_CHECK(!XToolTip_isVisible());
    XQ_CHECK(XToolTip_text() == NULL);
}

/* ==================== ② 字体/调色板静态状态 ==================== */

XQ_TEST(XToolTip, fontAndPaletteState)
{
    XFont font;
    XFont fetched;
    XPalette palette;
    XPalette fetchedPalette;
    uint32_t rgba;

    /* 默认字体可取值且可释放（值语义，调用方负责 XClassDeinit）。 */
    font = XToolTip_font();
    XQ_CHECK(XFont_pointSize(&font) >= 0);
    XClassDeinit(&font);

    /* setFont 深拷贝：改源字体不影响已存状态（qtooltip.cpp:570-573）。 */
    XFont_init(&font);
    XFont_setFamily(&font, "XinYueAlignFamily");
    XFont_setPointSize(&font, 17);
    XToolTip_setFont(&font);
    XFont_setPointSize(&font, 33); /* 改源：已存副本不应跟随 */
    fetched = XToolTip_font();
    XQ_EQ_I64(XFont_pointSize(&fetched), 17);
    XQ_CHECK(XFont_family(&fetched) != NULL);
    if (XFont_family(&fetched))
        XQ_EQ_STR(XFont_family(&fetched), "XinYueAlignFamily");
    XClassDeinit(&fetched);
    XClassDeinit(&font);

    /* setFont(NULL)：显式忽略、状态不变（头文件口径）。 */
    XToolTip_setFont(NULL);
    fetched = XToolTip_font();
    XQ_EQ_I64(XFont_pointSize(&fetched), 17);
    XClassDeinit(&fetched);

    /* 调色板往返：默认值可读；写入后回读一致（qtooltip.cpp:558-563）。 */
    palette = XToolTip_palette();
    XPalette_setColor(&palette, XPaletteColorGroup_Current,
                      XPaletteColorRole_ToolTipBase,
                      XColor_create_rgb(1, 2, 3, 255));
    XToolTip_setPalette(&palette);
    fetchedPalette = XToolTip_palette();
    {
        XColor base = XPalette_color(&fetchedPalette,
                                     XPaletteColorGroup_Current,
                                     XPaletteColorRole_ToolTipBase);
        rgba = XColor_rgba(&base);
    }
    XQ_EQ_I64((rgba >> 16) & 0xFF, 1);
    XQ_EQ_I64((rgba >> 8) & 0xFF, 2);
    XQ_EQ_I64(rgba & 0xFF, 3);

    /* 清理：隐藏提示，避免静态状态影响后续用例。 */
    XToolTip_hideText();
    XQ_CHECK(!XToolTip_isVisible());
}

/* ============ ③ 复用判重：兴趣点仍在已存矩形内 ⇒ 不移动、不重启计时 ======
 *
 * Qt 依据：QToolTip::showText 的复用分支（qtooltip.cpp:441-457）调
 * QTipLabel::tipChanged（qtooltip.cpp:402-414）：
 *   文本不同 ⇒ 变；控件不同 ⇒ 变；
 *   已存矩形非空 ⇒ `!rect.contains(pos)`；已存矩形为空 ⇒ 不变。
 * 注意比较的是 **已存** 矩形与 **新兴趣点**，传入的新 rect 不参与比较
 * （原文「If the text is the same as the currently shown tooltip, the
 * tip will not move」，qtooltip.cpp:433-434）。本框架 pos/rect 同为全局
 * 坐标（调用点约定），故直接 contains，不做控件局部映射。 */
XQ_TEST(XToolTip, sameRectKeyKeepsPositionAndExpireTimer)
{
    XWidget* w;
    XWidget* tip;
    XRect rect;
    int x0;
    int y0;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* 落位 = 兴趣点 + 光标偏移（Qt placeTip:378-383），与 rect 无关：
     * x = 100+2、y = 100+光标高（不再是「矩形下方」的 100+80+2）。 */
    XRect_init(&rect, 100, 100, 200, 80);
    XToolTip_showText_2(100, 100, "同键复用", w, &rect, 700);
    XQ_CHECK(XToolTip_isVisible());
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    x0 = XWidget_x(tip);
    y0 = XWidget_y(tip);
    XQ_EQ_I64(x0, 100 + XTIP_OFFSET_X);
    XQ_EQ_I64(y0, 100 + xtip_cursorHeight());
    XQ_CHECK_MSG(x0 != 100, "提示不得落在兴趣点原点（Qt 恒加光标偏移）");
    XQ_CHECK_MSG(y0 != 100, "提示 Y 含光标高偏移（qtooltip.cpp:378）");

    /* 新兴趣点 (150,150) 仍落在已存矩形（x 100..299、y 100..179）内 ⇒
     * tipChanged false ⇒ 复用早退，不移动。 */
    XToolTip_showText_2(150, 150, "同键复用", w, &rect, 700);
    XQ_EQ_I64(XWidget_x(tip), x0);
    XQ_EQ_I64(XWidget_y(tip), y0);

    /* 计时不重启：700ms 到点收起。若第二次同键调用重启了到期计时，
     * 累计 850ms 时提示仍会可见（400ms 处重启 ⇒ 到 1100ms 才收起）。 */
    xtip_pumpMs(400);
    XQ_CHECK_MSG(XToolTip_isVisible(), "400ms 时仍在 700ms 显示期内");
    XToolTip_showText_2(150, 150, "同键复用", w, &rect, 700); /* 复用早退 */
    XQ_EQ_I64(XWidget_x(tip), x0);
    XQ_EQ_I64(XWidget_y(tip), y0);
    xtip_pumpMs(450);
    XQ_CHECK_MSG(!XToolTip_isVisible(),
                 "同键重复 showText 不得重启到期计时（tipChanged 复用分支）");

    XClassDelete((XClass*)w);
}

/* ============ ④ 兴趣点离开已存矩形 ⇒ 变化（Qt A1/A2 探针） ==============
 *
 * 依据：QTipLabel::tipChanged 的 `!rect.contains(pos)` 分支只对**已存**
 * 矩形做包含判断。自建 Qt 6.8.3 offscreen 探针
 * /tmp/tiprect_review/probe2.cpp（w 在 (0,0)、pos 视作局部=全局）：
 *   A1 rect(100,100,200,80) pos(100,100) ⇒ geom QRect(104,118 17x24)
 *   A2 同 rect、pos(500,500)            ⇒ geom QRect(504,518 17x24)（重定位）
 * ——两次落位都只由 pos 决定（+4/+18 含 Qt 顶层帧边距），同一 rect 不产生
 * 任何回拉；变化体现在**位置跟随新兴趣点**与到期计时重启（reuseTip →
 * restartExpireTimer）。 */
XQ_TEST(XToolTip, posLeavingStoredRectRestartsExpire)
{
    XWidget* w;
    XWidget* tip;
    XRect rect;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    XRect_init(&rect, 100, 100, 200, 80);
    XToolTip_showText_2(100, 100, "离开锚区", w, &rect, 700);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    XQ_EQ_I64(XWidget_x(tip), 100 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 100 + xtip_cursorHeight());

    xtip_pumpMs(400);
    XQ_CHECK(XToolTip_isVisible());

    /* 新兴趣点 (500,500) 落在已存矩形外 ⇒ tipChanged true ⇒ 重摆 + 重启计时。
     * 位置跟随**新兴趣点**（x=502、y=500+光标高）——rect 仍是同一个，
     * 故「以 rect 为锚」的旧行为会留在 (100,182)，与 Qt 探针 A2 不符。 */
    XToolTip_showText_2(500, 500, "离开锚区", w, &rect, 700);
    XQ_EQ_I64(XWidget_x(tip), 500 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 500 + xtip_cursorHeight());
    XQ_CHECK_MSG(XWidget_x(tip) != 100 && XWidget_y(tip) != 100 + 80 + 2,
                 "rect 不参与落位：位置须跟随新兴趣点（Qt 探针 A2 同款）");
    xtip_pumpMs(450);
    XQ_CHECK_MSG(XToolTip_isVisible(),
                 "兴趣点离开已存矩形应判为变化并重启 700ms 计时（850ms 仍在显示期）");
    xtip_pumpMs(350);
    XQ_CHECK_MSG(!XToolTip_isVisible(), "重启后的 700ms 到期应收起（1150ms）");

    XClassDelete((XClass*)w);
}

/* ============ ⑤ rect 只做判重：落位恒为「兴趣点 + 光标偏移」 ============
 *
 * 依据：QToolTip::showText 只在 tipChanged 为真（或新建提示）时调
 * setTipRect（qtooltip.cpp:453）；复用分支直接 return，传进来的新 rect
 * 被丢弃。自建 Qt 6.8.3 offscreen 探针 /tmp/tiprect_review/probe2.cpp：
 *   B1 rect(100,100,200,80) pos(130,130) ⇒ geom QRect(134,148 16x24)
 *   B2 改传 rect(120,120,200,80)、pos 不变 ⇒ geom 仍 QRect(134,148 16x24)
 * 两处落位都 = pos + 光标偏移，**rect 原点的 100/120 从未出现在位置里**
 * ——placeTip 全文不读 rect（qtooltip.cpp:346-400）。 */
XQ_TEST(XToolTip, rectOnlyAffectsDedupNotPlacement)
{
    XWidget* w;
    XWidget* tip;
    XRect rect1;
    XRect rect2;
    XRect rect3;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    XRect_init(&rect1, 100, 100, 200, 80);
    XToolTip_showText_2(130, 130, "换矩形", w, &rect1, 60000);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    XQ_EQ_I64(XWidget_x(tip), 130 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 130 + xtip_cursorHeight());
    XQ_CHECK_MSG(XWidget_x(tip) != rect1.x && XWidget_y(tip) != rect1.y + rect1.height + 2,
                 "首次显示即不得以 rect 为锚（placeTip 不读 rect）");

    /* 传入 rect2，但兴趣点 (130,130) 仍落在已存 rect1 内 ⇒ 复用，不移动，
     * 且 rect2 **不落库**。 */
    XRect_init(&rect2, 120, 120, 200, 80);
    XToolTip_showText_2(130, 130, "换矩形", w, &rect2, 60000);
    XQ_EQ_I64(XWidget_x(tip), 130 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 130 + xtip_cursorHeight());

    /* 判别已存矩形仍是 rect1 而不是 rect2：点 (300,190) 在 rect1 外
     * （rect1 右开边界 x<300）但在 rect2 内（x 120..319、y 120..199）。
     * 若复用分支误把 rect2 落库，这一点会被判复用而不移动；按 Qt 口径
     * 它触发变化 ⇒ 按新兴趣点重摆到 (302, 190+光标高)。 */
    XToolTip_showText_2(300, 190, "换矩形", w, &rect2, 60000);
    XQ_EQ_I64(XWidget_x(tip), 300 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 190 + xtip_cursorHeight());

    /* rect 再换（rect3 原点 400,300）而兴趣点也换到 (400,300) ⇒ 变化 ⇒
     * 落位 (402, 300+光标高)：与 rect3 的「下方 300+80+2」不同。 */
    XRect_init(&rect3, 400, 300, 200, 80);
    XToolTip_showText_2(400, 300, "换矩形", w, &rect3, 60000);
    XQ_EQ_I64(XWidget_x(tip), 400 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 300 + xtip_cursorHeight());
    XQ_CHECK_MSG(XWidget_y(tip) != rect3.y + rect3.height + 2,
                 "rect 的底边不参与落位（旧矩形下方口径已废弃）");

    /* rect 非空但 widget == NULL：Qt setTipRect 告警并整体忽略
     * （qtooltip.cpp:265-270）⇒ widget 变已触发变化，rect 按无处理，
     * 落位取 (x,y)+光标偏移。 */
    XToolTip_showText_2(240, 260, "换矩形", NULL, &rect1, 60000);
    XQ_EQ_I64(XWidget_x(tip), 240 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 260 + xtip_cursorHeight());

    xtip_reset();
    XClassDelete((XClass*)w);
}

/* ============ ⑥ widget 变 ⇒ 重定位；NULL 与零尺寸 rect 等价 ============ */
XQ_TEST(XToolTip, widgetKeyChangeRepositionsAndNullRectEquivalence)
{
    XWidget* w1;
    XWidget* w2;
    XWidget* tip;
    XRect zeroRect;
    XRect realRect;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w1 = XWidget_create(NULL, 0);
    w2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(w1 != NULL);
    XQ_REQUIRE(w2 != NULL);
    XWidget_setGeometry(w1, 0, 0, 120, 60);
    XWidget_setGeometry(w2, 300, 0, 120, 60);

    /* rect 为空：落位 = (x,y) + 光标偏移（Qt 的 pos 参数语义，qtooltip.cpp:369-383）。 */
    XToolTip_showText_2(10, 20, "换控件", w1, NULL, 60000);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    XQ_EQ_I64(XWidget_x(tip), 10 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 20 + xtip_cursorHeight());

    /* 同 text+widget+空 rect、pos 不同：已存矩形为空 ⇒ tipChanged false
     * （Qt 的 `else return false` 分支），复用早退不移动。 */
    XToolTip_showText_2(60, 70, "换控件", w1, NULL, 60000);
    XQ_EQ_I64(XWidget_x(tip), 10 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 20 + xtip_cursorHeight());

    /* widget 变（rect 仍空）⇒ 重定位到新 pos + 光标偏移。 */
    XToolTip_showText_2(200, 220, "换控件", w2, NULL, 60000);
    XQ_EQ_I64(XWidget_x(tip), 200 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 220 + xtip_cursorHeight());

    /* 零宽零高矩形 = QRect::isNull（qrect.h:164-165，宽高同时为 0，与原点
     * 无关）⇒ 已存矩形仍为空、不参与判重 ⇒ 同键早退不移动。
     * pos 故意给不同值：若被当成「非空矩形」就会重定位。 */
    XRect_init(&zeroRect, 55, 66, 0, 0);
    XToolTip_showText_2(700, 700, "换控件", w2, &zeroRect, 60000);
    XQ_EQ_I64(XWidget_x(tip), 200 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 220 + xtip_cursorHeight());

    /* 已存矩形为空时，仅新增 rect（文本/控件同）不会触发变化（Qt 同）；
     * 文本变化才落库新 rect：落位仍 = 兴趣点 + 光标偏移，**rect 的原点
     * 44/55 与底边 95+2 都不出现在位置里**（rect 只做判重）。 */
    XRect_init(&realRect, 44, 55, 60, 40);
    XToolTip_showText_2(999, 999, "换控件带矩形", w2, &realRect, 60000);
    XQ_EQ_I64(XWidget_x(tip), 999 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 999 + xtip_cursorHeight());
    XQ_CHECK_MSG(XWidget_x(tip) != realRect.x,
                 "rect 落库后仍不得成为落位锚（placeTip 不读 rect）");

    xtip_reset();
    XClassDelete((XClass*)w1);
    XClassDelete((XClass*)w2);
}

/* ============ ⑦ placeTip 落位：pos+光标偏移 / 越底上翻 / 逐边收边 ========
 *
 * Qt 依据：QTipLabel::placeTip（qtooltip.cpp:369-400）恒以兴趣点落位——
 * `QPoint p = pos;` ⇒ `offset = QPoint(2, cursorSize.height())` ⇒ `p += offset`
 * ⇒ 越右缘 `p.rx() -= 4 + width`、越下缘 `p.ry() -= 24 + height` ⇒ 钳左/上缘
 * ⇒ 再收下/右缘。**收边边界是 `screen->geometry()`**（qtooltip.cpp:385，
 * 整屏含任务栏；另有 ⑩ 专测不被任务栏抬高）。rect 不在 placeTip 的任何
 * 一步里出现，故本用例对每条带 rect 的调用都断言「落位与 rect 无关」。
 * 探针口径（任务书/既有 Qt 6.8.3 offscreen 探针，800×800 屏、缺省 16×16
 * 光标、提示高 24）：pos(300,200) ⇒ 观察 y=218（=200+16+2 帧边距）；
 * pos(…,790) 越底 ⇒ 观察 y=760（=790+16+2−24−24）；方向与常量口径同此实现。 */
XQ_TEST(XToolTip, placeTipAtPosWithCursorOffsetAndEdgeFlip)
{
    XScreen* screen;
    XWidget* w;
    XWidget* tip;
    XRect screenRect;
    XRect bound;
    XRect midRect;
    XRect lowRect;
    XRect rightRect;
    XPoint want;
    int tipW;
    int tipH;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    /* 受控假屏：0,0,1000,600（无 GUI 应用时 XGuiApplication_screenAt 仍
     * 经 XScreen_screens() 命中本屏；未设可用区时可用几何=几何）。
     * 收边边界取**屏幕几何**（Qt screen->geometry()，qtooltip.cpp:385）。 */
    screen = XScreen_create();
    XQ_REQUIRE(screen != NULL);
    XRect_init(&screenRect, 0, 0, 1000, 600);
    XScreen_setGeometry(screen, &screenRect);
    XQ_REQUIRE(XScreen_register(screen));
    bound = screenRect;
    /* 守卫：本用例的所有兴趣点都必须命中自造屏（XGuiApplication_screenAt
     * 取注册序首个包含点）。若别的用例遗留了屏幕且先命中，下面的常量
     * 期望会失真——此处显式报因，而不是让数值断言莫名变红。 */
    {
        XPoint probe;
        probe.x = 100;
        probe.y = 595;
        XQ_CHECK_MSG(XGuiApplication_screenAt(&probe) == screen,
                     "自造屏须被选中（否则屏幕注册表有遗留屏，常量期望失真）");
    }

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* ---- A 屏中部：落位 = 兴趣点 + 光标偏移，与 rect 无干 ---- */
    XRect_init(&midRect, 100, 100, 200, 100);
    XToolTip_showText_2(100, 100, "落位", w, &midRect, 60000);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    tipW = XWidget_width(tip);
    tipH = XWidget_height(tip);
    XQ_CHECK_MSG(tipW > 0 && tipH > 0, "提示控件应有正尺寸（sizeHint 已应用）");
    XQ_EQ_I64(XWidget_x(tip), 100 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 100 + xtip_cursorHeight());
    XQ_CHECK_MSG(XWidget_x(tip) == 102, "Qt: offset.x()==2（qtooltip.cpp:378）");
    XQ_CHECK_MSG(XWidget_y(tip) < midRect.y + midRect.height,
                 "提示落在兴趣点右下方（光标偏移），不再是矩形下方");

    /* Qt 探针同点复核：pos(300,200) ⇒ y=200+光标高（观察值再加 2px 帧）。 */
    XToolTip_showText_2(300, 200, "落位探针", w, &midRect, 60000);
    XQ_EQ_I64(XWidget_x(tip), 300 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 200 + xtip_cursorHeight());

    /* ---- B 贴底：pos(100,595) ⇒ 加偏移即越下缘 ⇒ `-= 24 + 提示高` 上翻 ---- */
    XRect_init(&lowRect, 100, 560, 200, 39);
    XToolTip_showText_2(100, 595, "落位", w, &lowRect, 60000);
    tipW = XWidget_width(tip);
    tipH = XWidget_height(tip);
    XQ_CHECK_MSG(595 + xtip_cursorHeight() + tipH > 600,
                 "前提：加光标偏移后下方放不下（否则验证不到上翻）");
    want = xtip_expect(100, 595, tipW, tipH, &bound);
    XQ_EQ_I64(XWidget_x(tip), want.x);
    XQ_EQ_I64(XWidget_y(tip), want.y);
    /* 上翻是「减 24+提示高」而不是「贴到点上缘」：y = pos.y+光标高−24−提示高。 */
    XQ_EQ_I64(want.y, 595 + xtip_cursorHeight() - 24 - tipH);
    XQ_CHECK_MSG(want.y < 595, "贴底须上翻到兴趣点之上（同 Qt 探针 790→760）");
    XQ_CHECK(XWidget_y(tip) >= 0 && XWidget_y(tip) + tipH <= 600);

    /* ---- C 越右缘：pos(985,100) ⇒ `-= 4 + 提示宽` 后再钳 ---- */
    XRect_init(&rightRect, 900, 100, 60, 40);
    XToolTip_showText_2(985, 100, "落位右缘", w, &rightRect, 60000);
    tipW = XWidget_width(tip);
    tipH = XWidget_height(tip);
    XQ_CHECK_MSG(985 + XTIP_OFFSET_X + tipW > 1000,
                 "前提：加偏移后右侧放不下（否则验证不到右缘回退）");
    want = xtip_expect(985, 100, tipW, tipH, &bound);
    XQ_EQ_I64(XWidget_x(tip), want.x);
    XQ_EQ_I64(XWidget_y(tip), 100 + xtip_cursorHeight());
    XQ_CHECK_MSG(XWidget_x(tip) >= 0 && XWidget_x(tip) + tipW <= 1000,
                 "提示右缘不得越出屏幕几何（placeTip 右缘回退）");

    /* ---- D rect=NULL 屏中部：光标偏移照加、不误钳 ---- */
    XToolTip_showText_2(10, 20, "落位显式点", w, NULL, 60000);
    XQ_EQ_I64(XWidget_x(tip), 10 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 20 + xtip_cursorHeight());

    /* ---- E rect=NULL 贴右下角 (990,590)：整块按 Qt 公式收进屏内 ---- */
    XToolTip_showText_2(990, 590, "落位收边", w, NULL, 60000);
    tipW = XWidget_width(tip);
    tipH = XWidget_height(tip);
    XQ_CHECK_MSG(tipW > 0 && tipH > 0, "收边判据依赖提示实际尺寸");
    want = xtip_expect(990, 590, tipW, tipH, &bound);
    XQ_EQ_I64(XWidget_x(tip), want.x);
    XQ_EQ_I64(XWidget_y(tip), want.y);
    XQ_CHECK_MSG(XWidget_x(tip) >= 0 && XWidget_x(tip) + tipW <= 1000,
                 "无 rect 时提示右缘不得越出屏幕几何（placeTip 收边）");
    XQ_CHECK_MSG(XWidget_y(tip) >= 0 && XWidget_y(tip) + tipH <= 600,
                 "无 rect 时提示下缘不得越出屏幕几何（placeTip 收边）");

    xtip_reset();
    XClassDelete((XClass*)w);
    XScreen_unregister(screen);
    XClassDelete((XClass*)screen);
}

/* ============ ⑧ rect 改坐标不影响落位（Qt：placeTip 不读 rect） ==========
 *
 * 终审差距（high verified）：X 旧实现在 rect 非空时以 `rect.bottom+2` 落位、
 * 把传入的 (x,y) 完全丢弃——而 QToolTipPrivate 的落位恒为
 * `QPoint p = pos; p += QPoint(2, cursorSize.height())`
 * （qtooltip.cpp:369-383），rect 只用于 tipChanged 判重
 * （qtooltip.cpp:402-414）与移出隐藏（329-332）。本用例锁「改 rect 的
 * 坐标（含换成完全不相交的矩形）⇒ 位置分毫不动」这一 Qt 语义。 */
XQ_TEST(XToolTip, rectChangeDoesNotAnchorPlacement)
{
    XWidget* w;
    XWidget* tip;
    XRect rectA;
    XRect rectB;
    XRect rectC;
    int x0;
    int y0;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* 首帧就带一个与兴趣点无关的矩形：位置必须是 (x+2, y+光标高)，
     * 矩形原点 700/400 与底边 450+2 都不得出现在位置里。 */
    XRect_init(&rectA, 700, 400, 100, 50);
    XToolTip_showText_2(100, 100, "不锚矩形", w, &rectA, 60000);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    x0 = XWidget_x(tip);
    y0 = XWidget_y(tip);
    XQ_EQ_I64(x0, 100 + XTIP_OFFSET_X);
    XQ_EQ_I64(y0, 100 + xtip_cursorHeight());
    XQ_CHECK_MSG(x0 != rectA.x, "rect 的 x 不得成为落位锚（旧 X 口径 rect.y+高+2）");
    XQ_CHECK_MSG(y0 != rectA.y + rectA.height + 2,
                 "rect 的底边不得成为落位锚（旧 X 口径 rect.bottom+2）");

    /* 只改 rect 的坐标（换成另一个不相交矩形），兴趣点不变 ⇒ 位置不变。 */
    XRect_init(&rectB, 20, 300, 60, 40);
    XToolTip_showText_2(100, 100, "不锚矩形", w, &rectB, 60000);
    XQ_EQ_I64(XWidget_x(tip), x0);
    XQ_EQ_I64(XWidget_y(tip), y0);
    XQ_CHECK_MSG(XWidget_x(tip) != rectB.x && XWidget_y(tip) != rectB.y + rectB.height + 2,
                 "rect 改坐标后落位不得跟随（rect 只做判重）");

    /* 再改一次（换成与兴趣点不相交的矩形，原点 300/300）：位置仍不变；
     * 该矩形落库供下一步判重。 */
    XRect_init(&rectC, 300, 300, 100, 50);
    XToolTip_showText_2(100, 100, "不锚矩形", w, &rectC, 60000);
    XQ_EQ_I64(XWidget_x(tip), x0);
    XQ_EQ_I64(XWidget_y(tip), y0);
    XQ_CHECK_MSG(XWidget_x(tip) != rectC.x && XWidget_y(tip) != rectC.y + rectC.height + 2,
                 "换成不相交矩形后落位仍不得跟随（rect 只做判重）");

    /* 兴趣点变（离开已存 rectC）⇒ 位置只跟随兴趣点：(152, 150+光标高)，
     * 既非 rectC 原点也非其底边。 */
    XToolTip_showText_2(150, 150, "不锚矩形", w, &rectC, 60000);
    XQ_EQ_I64(XWidget_x(tip), 150 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 150 + xtip_cursorHeight());
    XQ_CHECK_MSG(XWidget_x(tip) != rectC.x && XWidget_y(tip) != rectC.y + rectC.height + 2,
                 "位置恒为兴趣点+光标偏移（placeTip:369-383）");

    xtip_reset();
    XClassDelete((XClass*)w);
}

/* ============ ⑨ rect=NULL 也加光标偏移（Qt 两条路径同一公式） ===========
 *
 * Qt 的 placeTip 与 rect 是否为空无关（qtooltip.cpp:369-400 不读 rect）⇒
 * rect=NULL 时**同样**是 `p = pos + QPoint(2, cursorSize.height())`。
 * X 旧实现 rect=NULL 时把 (x,y) 原样当左上角（零偏移），本用例锁偏移。 */
XQ_TEST(XToolTip, nullRectAlsoGetsCursorOffset)
{
    XWidget* w;
    XWidget* tip;
    XRect anyRect;
    int cursorH;

    cursorH = xtip_cursorHeight();
    XQ_CHECK_MSG(cursorH > 0 && cursorH <= 64,
                 "光标高须为框架有效值（Qt QPlatformCursor::size(), 缺省 16）");

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* rect=NULL：x+2 / y+光标高，两个分量都不得为 0 偏移。 */
    XToolTip_showText_2(150, 200, "空矩形偏移", w, NULL, 60000);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    XQ_EQ_I64(XWidget_x(tip), 150 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 200 + cursorH);
    XQ_CHECK_MSG(XWidget_x(tip) != 150, "rect=NULL 时 X 仍加 2（qtooltip.cpp:378）");
    XQ_CHECK_MSG(XWidget_y(tip) != 200,
                 "rect=NULL 时 Y 仍加光标高（qtooltip.cpp:373-383）");

    /* 换文本（同一兴趣点、rect 仍 NULL）⇒ 同一偏移口径。 */
    XToolTip_showText_2(150, 200, "空矩形偏移2", w, NULL, 60000);
    XQ_EQ_I64(XWidget_x(tip), 150 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 200 + cursorH);

    /* rect 非空但兴趣点相同 ⇒ 落位与 rect=NULL 完全一致（同一公式，
     * 偏移不由 rect 决定）。 */
    XRect_init(&anyRect, 600, 500, 80, 60);
    XToolTip_showText_2(150, 200, "空矩形偏移3", w, &anyRect, 60000);
    XQ_EQ_I64(XWidget_x(tip), 150 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip), 200 + cursorH);

    xtip_reset();
    XClassDelete((XClass*)w);
}

/* ====== ⑩ 贴屏底：按屏幕几何钳制，不被任务栏（可用几何）抬高 ==========
 *
 * Qt 依据：QTipLabel::placeTip 的收边矩形是 `screen->geometry()`
 * （qtooltip.cpp:385 `QRect screenRect = screen->geometry();`）——**整屏含
 * 任务栏/面板**，不是 QScreen::availableGeometry()。提示是 override-redirect
 * 顶层弹层，Qt 侧也只按整屏收边；旧 X 实现取可用几何 ⇒ 贴底时被任务栏再
 * 顶起一次，与 Qt 差一截（本次对齐收正）。
 * 锁：造一台「几何 600 高、可用区只剩 540 高（底部 60px 任务栏）」的假屏，
 * 在贴底兴趣点显示提示 ⇒ 落位必须按 600 收边（允许覆盖任务栏条），
 * 而**不是**按 540 再抬。 */
XQ_TEST(XToolTip, placeTipClampsToScreenGeometryNotWorkArea)
{
    XScreen* screen;
    XWidget* w;
    XWidget* tip;
    XRect screenRect;
    XRect workRect;
    XPoint want;
    XPoint wantWork;
    int tipW;
    int tipH;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    /* 受控假屏：0,0,1000,600；工作区 0,0,1000,540（模拟 60px 任务栏）。 */
    screen = XScreen_create();
    XQ_REQUIRE(screen != NULL);
    XRect_init(&screenRect, 0, 0, 1000, 600);
    XScreen_setGeometry(screen, &screenRect);
    XRect_init(&workRect, 0, 0, 1000, 540);
    XScreen_setAvailableGeometry(screen, &workRect);
    XQ_REQUIRE(XScreen_register(screen));
    /* 前提：可用几何确实短于整屏几何（否则本用例测不到两者差别）。 */
    {
        XRect gotWork = XScreen_availableGeometry(screen);
        XRect gotGeom = XScreen_geometry(screen);
        XQ_CHECK_MSG(gotGeom.height == 600 && gotWork.height == 540,
                     "前提：假屏工作区(540)须短于整屏几何(600)");
    }
    /* 守卫：兴趣点必须命中自造屏（否则常量期望失真，见 ⑦ 同款守卫）。 */
    {
        XPoint probe;
        probe.x = 100;
        probe.y = 595;
        XQ_CHECK_MSG(XGuiApplication_screenAt(&probe) == screen,
                     "自造屏须被选中（否则屏幕注册表有遗留屏）");
    }

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* 贴底兴趣点 y=595（屏高 600）：加光标偏移后 p.y ≥ 611 > 600 ⇒ **无条件**
     * 走进 placeTip 的「越下缘」分支，与提示实际高矮无关。不能用「提示够高
     * 才越界」当前提（本机提示高仅 ~20px：旧写法 y=560 时 579+20=599 并未越界，
     * 那条前提断言是假红，2026-11-27 回归实抓）。 */
    XToolTip_showText_2(100, 595, "贴底不被任务栏抬高", w, NULL, 60000);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    tipW = XWidget_width(tip);
    tipH = XWidget_height(tip);
    XQ_CHECK_MSG(tipW > 0 && tipH > 0, "提示控件应有正尺寸（sizeHint 已应用）");
    XQ_CHECK_MSG(tipH < 400, "前提：提示高远小于屏高");

    want = xtip_expect(100, 595, tipW, tipH, &screenRect); /* Qt：geometry */
    wantWork = xtip_expect(100, 595, tipW, tipH, &workRect); /* 旧 X：可用几何 */
    /* 判别力前提：两种边界必须给出不同落位；且按 geometry 落位后提示下缘
     * 落在任务栏条内（>540）——否则下面的断言测不到「被任务栏抬高」。 */
    XQ_CHECK_MSG(want.x != wantWork.x || want.y != wantWork.y,
                 "前提：几何/工作区两种边界应给出不同落位（否则用例无判别力）");
    XQ_CHECK_MSG(want.y + tipH > 540,
                 "前提：按 geometry 落位须触及任务栏条（否则测不到「抬高」）");

    XQ_EQ_I64(XWidget_x(tip), want.x);
    XQ_EQ_I64(XWidget_y(tip), want.y);
    XQ_CHECK_MSG(XWidget_y(tip) != wantWork.y,
                 "贴底不得按可用几何（任务栏）抬高：Qt 用 screen->geometry()");
    /* 提示下缘允许越过工作区底（覆盖任务栏条）——被抬到 540 以内即偏差；
     * 但仍须在整屏几何内（placeTip 逐边钳入 geometry）。 */
    XQ_CHECK_MSG(XWidget_y(tip) + tipH > 540,
                 "提示可覆盖任务栏区域；被抬进工作区(≤540)即与 Qt 不符");
    XQ_CHECK_MSG(XWidget_y(tip) + tipH <= 600, "提示下缘不得越出屏幕几何");
    XQ_CHECK_MSG(XWidget_y(tip) >= 0, "提示上缘不得越出屏幕几何");

    xtip_reset();
    XClassDelete((XClass*)w);
    XScreen_unregister(screen);
    XClassDelete((XClass*)screen);
}

/* ====== ⑪ 光标偏移 Y = 框架光标尺寸来源（与光标形状/屏幕无关） ========
 *
 * Qt 依据：placeTip 的 Y 偏移恒为 `cursorSize.height()`（qtooltip.cpp:373-378：
 * `platformScreen->cursor()->size()` ⇒ `QPoint offset(2, cursorSize.height())`），
 * 与光标形状无关。
 * 本框架的来源边界：`XCursorPlatformBackend` 没有尺寸查询钩子
 * （XCursor.h:234-246 只有查/移位置与窗口应用），也没有 Qt 的 platformTheme
 * 主题提示通道 ⇒ 实现取内建箭头精灵高（XCURSOR_SW_ARROW_H=19，
 * XCursor.h:301-302）；XCURSOR_ON=0 / 非正值回落 QPlatformCursor::size()
 * 缺省 16（qplatformcursor.cpp:101-104）。Qt/xcb 缺省 24
 * （qxcbcursor.cpp:292-297）的差值是**已知边界**——本用例只锁「偏移与框架
 * 自身来源一致」，不把 19 当 Qt 数值。 */
XQ_TEST(XToolTip, cursorOffsetMatchesCursorSizeSource)
{
    XWidget* w;
    XWidget* tip;
    int cursorH;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    cursorH = xtip_cursorHeight();
#if XCURSOR_ON
    XQ_CHECK_MSG(XCursor_swArrowHeight() == XCURSOR_SW_ARROW_H,
                 "框架光标尺寸来源 = XCURSOR_SW_ARROW_H（XCursor.h:301-302）");
    XQ_CHECK_MSG(cursorH == XCURSOR_SW_ARROW_H,
                 "落位光标高须与框架光标尺寸来源一致");
#else
    XQ_CHECK_MSG(cursorH == 16,
                 "XCURSOR_ON=0 时回落 QPlatformCursor::size() 缺省 16");
#endif
    XQ_CHECK_MSG(cursorH > 0 && cursorH <= 64, "光标高须为有效正像素值");

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* 屏中部（不被收边干扰）：X 恒 +2、Y 偏移量恰等于来源值。 */
    XToolTip_showText_2(300, 200, "光标偏移来源", w, NULL, 60000);
    tip = xtip_tip();
    XQ_REQUIRE(tip != NULL);
    XQ_EQ_I64(XWidget_x(tip), 300 + XTIP_OFFSET_X);
    XQ_EQ_I64(XWidget_y(tip) - 200, cursorH);
    XQ_CHECK_MSG(XTIP_OFFSET_X == 2, "Qt: offset.x()==2（qtooltip.cpp:378）");

    /* 换兴趣点 ⇒ 偏移量不变（Qt 的 cursor()->size() 与位置/形状无关）。 */
    XToolTip_showText_2(620, 330, "光标偏移来源2", w, NULL, 60000);
    XQ_EQ_I64(XWidget_y(tip) - 330, cursorH);

    xtip_reset();
    XClassDelete((XClass*)w);
}

/* ====== ⑫ 鼠标移出已存 rect ⇒ 提示淡出收起（qtooltip.cpp:329-331） ======
 *
 * Qt 依据：QTipLabel::eventFilter 的 MouseMove 分支
 *   `if (o == widget && !rect.isNull()
 *        && !rect.contains(static_cast<QMouseEvent*>(e)->position()
 *                              .toPoint())) hideTip();`
 * （qtooltip.cpp:329-331），hideTip = 300ms hideTimer 淡出
 * （qtooltip.cpp:251-255）。文档同口径（qtooltip.cpp:422-424）：
 * "If you specify a non-empty rect the tip will be hidden as soon as you
 * move your cursor out of this area."。旧 X 行为：s_tooltipRect 只做判重、
 * 无移出收口 ⇒ 移出 rect 后提示残留到 msecShowTime 到期——下面
 * waitHidden 断言杀死旧行为（无收口时 60000ms 内恒可见）。
 * 锁三点（任务书注意点）：子矩形 rect 内移动不隐藏；移出（仍在锚控件上）
 * 立即淡出；过滤器挂锚期间到期隐藏不受影响。 */
XQ_TEST(XToolTip, mouseLeavingRectFadesTip)
{
    XWidget* w;
    XRect rect;
    XMouseEvent me;
    XPoint local;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* 子矩形 rect：控件 (0,0,200,100) 内的 (0,0,100,50)（全局，w 在原点
     * 局部=全局）。Qt 文档口径：rect 是「移出即隐藏」的兴趣区域，可以
     * 小于控件本体（qtooltip.cpp:422-424）。 */
    XRect_init(&rect, 0, 0, 100, 50);
    XToolTip_showText_2(10, 10, "移出收提示", w, &rect, 60000);
    XQ_CHECK(XToolTip_isVisible());
    xtip_pumpMs(100);
    XQ_CHECK_MSG(XToolTip_isVisible(),
                 "前提：60000ms 到期前提示应一直可见（否则测不到移出收口）");

    /* rect 内移动（局部 (50,25) ⇒ 全局 (50,25) ∈ rect）：不得隐藏。
     * 泵 400ms（大于 300ms 淡出窗）：若此处被误判为移出并启动 hideTimer，
     * 泵完即已收起 ⇒ 断言变红（只泵几十毫秒锁不住「误隐藏」）。 */
    XPoint_init(&local, 50, 25);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton, 0,
                     local);
    (void)XCoreApplication_sendEvent((XObject*)w, (XEvent*)&me);
    xtip_pumpMs(400);
    XQ_CHECK_MSG(XToolTip_isVisible(),
                 "rect 内移动不得隐藏提示（qtooltip.cpp:331 contains 守卫；"
                 "泵过 300ms 淡出窗仍须可见）");

    /* 移出 rect（局部 (150,50)：仍在锚控件上、在 rect 外）：立即淡出。
     * 淡出口径同 hideText（300ms hideTimer）：当下仍可见、文本可读，
     * 到点才真正收起（hideTip 而非 hideTipImmediately，qtooltip.cpp:251-262）。 */
    XPoint_init(&local, 150, 50);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton, 0,
                     local);
    (void)XCoreApplication_sendEvent((XObject*)w, (XEvent*)&me);
    XQ_CHECK_MSG(XToolTip_isVisible(),
                 "移出 rect 走 hideTip 淡出（300ms 内仍可见，qtooltip.cpp:251-255）");
    XQ_CHECK(xtip_textEquals("移出收提示"));
    XQ_CHECK_MSG(xtip_waitHidden(2000),
                 "移出 rect 后提示必须收起（旧行为残留到 60000ms 到期）");
    XQ_CHECK(XToolTip_text() == NULL);

    /* 收起后再发移出事件：无提示（Qt 实例已销毁 ⇒ 无过滤器动作），
     * 不得复活、不得崩。 */
    XPoint_init(&local, 150, 50);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton, 0,
                     local);
    (void)XCoreApplication_sendEvent((XObject*)w, (XEvent*)&me);
    xtip_pumpMs(50);
    XQ_CHECK_MSG(!XToolTip_isVisible(), "无提示时移出事件不得复活提示");

    /* 到期路径不受过滤器影响：带 rect 重显、不发任何鼠标事件，700ms
     * 到期仍收起（对标 QTipLabel::timerEvent 的 expireTimer 分支，
     * qtooltip.cpp:275-280）。 */
    XToolTip_showText_2(10, 10, "到期仍收", w, &rect, 700);
    XQ_CHECK(XToolTip_isVisible());
    XQ_CHECK_MSG(xtip_waitHidden(2000),
                 "过滤器挂锚期间到期隐藏不受影响（expireTimer 照常收起）");

    XToolTip_hideText();
    XClassDelete((XClass*)w);
}

/* ====== ⑬ 鼠标离开锚控件 ⇒ 收提示；rect 空时移动不收（qtooltip.cpp:296-297/330） ==
 *
 * Qt 依据：eventFilter 的 `case QEvent::Leave: hideTip();`
 * （qtooltip.cpp:296-297——Qt 的过滤器装在 qApp 上对任意对象的 Leave 都
 * 收；本实现过滤器装在锚控件上，认锚自己的 Leave）；MouseMove 分支的
 * `!rect.isNull()` 守卫（qtooltip.cpp:330）——无 rect 时移出判定整体
 * 失效，移动不收提示，只有离开锚控件才收。
 * 旧行为：无过滤器 ⇒ Leave 与移动都不收，残留到 msecShowTime 到期。 */
XQ_TEST(XToolTip, leaveAnchorHidesTipNullRectMoveStays)
{
    XWidget* w;
    XRect rect;
    XMouseEvent me;
    XEvent leave;
    XPoint local;

    xtip_reset();
    XQ_REQUIRE(!XToolTip_isVisible());

    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XWidget_setGeometry(w, 0, 0, 200, 100);

    /* A rect=NULL：移动（任意远）不收（qtooltip.cpp:330 isNull 守卫）。
     * 泵 400ms 泵过淡出窗：误判移出会在泵完前收起 ⇒ 断言可红。 */
    XToolTip_showText_2(10, 10, "空矩形不因移动收", w, NULL, 60000);
    XQ_CHECK(XToolTip_isVisible());
    XPoint_init(&local, 500, 500);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton, 0,
                     local);
    (void)XCoreApplication_sendEvent((XObject*)w, (XEvent*)&me);
    xtip_pumpMs(400);
    XQ_CHECK_MSG(XToolTip_isVisible(),
                 "rect 为空时移动不得触发移出隐藏（qtooltip.cpp:330 守卫；"
                 "泵过 300ms 淡出窗仍须可见）");

    /* B Leave：离开锚控件收提示（qtooltip.cpp:296-297），淡出口径同 ⑫。 */
    XEvent_init(&leave, XEVENT_TYPE_LEAVE);
    (void)XCoreApplication_sendEvent((XObject*)w, &leave);
    XQ_CHECK_MSG(XToolTip_isVisible(),
                 "Leave 走 hideTip 淡出（当下仍可见，qtooltip.cpp:251-255）");
    XQ_CHECK_MSG(xtip_waitHidden(2000),
                 "离开锚控件后提示必须收起（旧行为残留到 60000ms 到期）");

    /* C 整控件 rect（生产调用点口径：XWidget ENTER 链传控件全局矩形）：
     * rect 内移动不收，Leave 收——现有悬停链行为由此收口。 */
    XRect_init(&rect, 0, 0, 200, 100);
    XToolTip_showText_2(10, 10, "整控件矩形", w, &rect, 60000);
    XQ_CHECK(XToolTip_isVisible());
    XPoint_init(&local, 100, 50);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton, 0,
                     local);
    (void)XCoreApplication_sendEvent((XObject*)w, (XEvent*)&me);
    xtip_pumpMs(400); /* 泵过淡出窗：rect 内移动误判隐藏在此变红。 */
    XQ_CHECK_MSG(XToolTip_isVisible(), "整控件 rect 内移动不得隐藏提示");
    XEvent_init(&leave, XEVENT_TYPE_LEAVE);
    (void)XCoreApplication_sendEvent((XObject*)w, &leave);
    XQ_CHECK_MSG(xtip_waitHidden(2000),
                 "Leave 后提示必须收起（整控件 rect 同口径，qtooltip.cpp:296-297）");

    /* 收起后重显（同锚）：过滤器复用不重装（避免重复 connect），语义不变。 */
    XToolTip_showText_2(10, 10, "重显仍收", w, &rect, 60000);
    XQ_CHECK(XToolTip_isVisible());
    XEvent_init(&leave, XEVENT_TYPE_LEAVE);
    (void)XCoreApplication_sendEvent((XObject*)w, &leave);
    XQ_CHECK_MSG(xtip_waitHidden(2000), "重显后 Leave 仍收提示（过滤器未重复安装）");

    XToolTip_hideText();
    XClassDelete((XClass*)w);
}

#endif /* XGUI_ON && XWIDGET_ON */
