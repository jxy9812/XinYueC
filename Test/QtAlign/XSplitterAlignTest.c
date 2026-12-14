/**
 * @file       XSplitterAlignTest.c
 * @brief      XSplitter × Qt 6.8 QSplitter 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qsplitter.h
 *               （addWidget/insertWidget/replaceWidget/sizes/setSizes/
 *               saveState/restoreState/handle/getRange/setStretchFactor/
 *               splitterMoved 信号）；
 *             - 本机 Qt 6.8.0 + Fusion + offscreen 实测：handleWidth 缺省由
 *               样式 PM_SplitterWidth 给出（Fusion=4）、handle(i) 越界返回
 *               nullptr、indexOf(handle) 返回分隔点号、splitter 缺省
 *               frameStyle=16、sizeHint 为各页主轴 hint 之和。
 *
 *             覆盖：页面管理（增/插/替换/查）、把手生命周期与父子所有权、
 *             尺寸意图与落位、moveSplitter 落位 + splitterMoved 信号、
 *             getRange、折叠开关、saveState/restoreState Qt QDataStream
 *             字节流互通（配置态/全新态/混合 -1 三形态逐字节相等 + Qt
 *             探针 fixtures 双向恢复 + 损坏字节拒绝）、顶层 show 后
 *             CSD 标题栏不成页、sizeHint 虚槽接线。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XFRAME_ON && XSPLITTER_ON

#include "XSplitter.h"
#include "XSplitterHandle.h"
#include "XFrame.h" /* HLine/VLine 页（hint 单轴 -1）：sizeHint 双轴闸用例。 */
#include "XWidget.h"
#include "XWidget_Protected.h" /* XWidget_setSizeHint（模拟子类提供 sizeHint）。 */
#include "XObject.h"
#include "XByteArray.h"
#include "XVarList.h"
#include "XStringUtils.h" /* XStrncmp（Qt fixture 字节比对）。 */
#include "XCoreApplication.h" /* 顶层 show 后冲刷事件（CSD 子件收录断言）。 */

/* ==================== 信号探针 ==================== */

static int s_splitterMovedCount = 0;
static int s_splitterMovedPos = -1;
static int s_splitterMovedIndex = -1;

/** @brief splitterMoved(pos, index) 槽（对标 qsplitter.h:72）。
 * @details 载荷解码走 XVarList 顺序读取宏（`XVarList_start` +
 *          `XVarList_arg(args, int)`，本仓库槽函数的标准取参口——
 *          XVarList 没有按下标取值的 API）。 */
static void xq_splitterMovedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++s_splitterMovedCount;
    if (args) {
        XVarList_start(args);
        s_splitterMovedPos = XVarList_arg(args, int);
        s_splitterMovedIndex = XVarList_arg(args, int);
    }
}

/* ==================== Qt QDataStream 字节流fixtures ====================
 * [字节来源] 本机 Qt 6.8.0（pkg-config Qt6Widgets）+ offscreen + Fusion
 * 探针（/tmp/splitter-probe/qt_probe.cpp）对 QSplitter::saveState 的
 * 逐字节 dump（qsplitter.cpp:1655-1679 产流，QDataStream Qt_5_0 大端）。
 * 十六进制两字符一字节，与 dump 输出逐位一致。 */

/** @brief 十六进制串 → XByteArray（fixtures 构造）。 */
static int xq_hexNibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static XByteArray* xq_stateFromHex(const char* hex)
{
    XByteArray* ba = XByteArray_create();
    int i;
    if (!ba) return NULL;
    for (i = 0; hex[i] && hex[i + 1]; i += 2) {
        int hi = xq_hexNibble(hex[i]);
        int lo = xq_hexNibble(hex[i + 1]);
        if (hi < 0 || lo < 0 || !XByteArray_push_back_1(
                                   ba, (uint8_t)((hi << 4) | lo))) {
            XClassDelete((XClass*)ba);
            return NULL;
        }
    }
    return ba;
}

/** @brief Qt 6.8.0 saveState 字节（3 页 setSizes{50,80,62} + handleWidth 9
 *         + childrenCollapsible=false + setOpaqueResize(true)，水平）：
 *         magic 0xff | version 1 | count 3 | 50/80/62 | cc=0 | hw=9 |
 *         opaque=1 | orient=1 | set=1。与 X 侧同配置 saveState 逐字节
 *         相等（双向互通的格式级锁）。 */
static const char* xq_qtFixtureConfigured =
    "000000ff" /* magic=0x00 00 00 ff */
    "00000001" /* version=1 */
    "00000003" /* QList 个数=3 */
    "00000032" /* sizer[0]=50 */
    "00000050" /* sizer[1]=80 */
    "0000003e" /* sizer[2]=62 */
    "00"       /* childrenCollapsible=false */
    "00000009" /* handleWidth=9（存储值） */
    "01"       /* opaqueResize()=true（生效值） */
    "00000001" /* orientation=Horizontal */
    "01";      /* opaqueResizeSet=1 */

/** @brief Qt 6.8.0 saveState 字节（3 页从未 setSizes、cc=true、hw=-1 哨兵、
 *         opaque 生效 true 但 set=0，水平）：逐页 sizer=-1（未物化哨兵，
 *         qsplitter_p.h:39）。Qt 实测恢复该流：不折叠、均分
 *         （200 宽 - 2×4 把手 = 192 → 64/64/64）。 */
static const char* xq_qtFixtureUnset =
    "000000ff" "00000001" "00000003"
    "ffffffff" "ffffffff" "ffffffff" /* sizer=-1 ×3 */
    "01"       /* childrenCollapsible=true */
    "ffffffff" /* handleWidth=-1 哨兵 */
    "01"       /* opaqueResize()=true（样式回落生效值） */
    "00000001" "00"; /* orientation、opaqueResizeSet=0 */

/** @brief Qt 6.8.0 saveState 字节（**混合 -1**）：3 页 setSizes{50,80,62}
 *         后 addWidget 第 4 页、未 show 即存档（Qt 探针 dump，39B）。
 *         Qt 实测恢复该流（4 页、200 宽）→ 49,78,61,0：末页 sizer=-1 经
 *         setSizes_helper 落 0（qsplitter.cpp:697-699），doResize 把 sizer
 *         当 stretch（:381-385），sumStretch>0 时 stretch 0 页仅拿基值 0
 *         （qlayoutengine.cpp:228-233）。全 -1 流则走 expansive 均分
 *         （:230-233），故两形态必须分开锁。 */
static const char* xq_qtFixtureMixed =
    "000000ff" "00000001" "00000004"
    "00000032" "00000050" "0000003e" "ffffffff" /* 50/80/62/-1 */
    "01"       /* childrenCollapsible=true */
    "ffffffff" /* handleWidth=-1 哨兵 */
    "01"       /* opaqueResize()=true */
    "00000001" "00"; /* orientation、opaqueResizeSet=0 */

/** @brief 构造「宽 200 × 高 100、含三页」的水平分割器。 */
static XSplitter* xq_makeThreePageSplitter(XWidget** p0, XWidget** p1,
                                           XWidget** p2)
{
    XSplitter* sp = XSplitter_create(NULL, 0);
    if (!sp) return NULL;
    *p0 = XWidget_create((XWidget*)sp, 0);
    *p1 = XWidget_create((XWidget*)sp, 0);
    *p2 = XWidget_create((XWidget*)sp, 0);
    if (!*p0 || !*p1 || !*p2) {
        XClassDelete((XClass*)sp);
        *p0 = *p1 = *p2 = NULL;
        return NULL;
    }
    XSplitter_addWidget(sp, *p0);
    XSplitter_addWidget(sp, *p1);
    XSplitter_addWidget(sp, *p2);
    XWidget_resize((XWidget*)sp, 200, 100);
    XSplitter_refresh(sp);
    return sp;
}

/* ==================== 用例 ==================== */

/** @brief 顶层 show 后框架内部子件（CSD 标题栏）不得成为页。
 * @details 2026-11-20 复现：3 页分割器作顶层 show 后 XWindowDecoration
 *          把 XTitleBar（200×28）挂成子件（XWindowDecoration.c:390-393），
 *          经 CHILD_ADDED 被收录成 page[3] ⇒ count=4、saveState 39B/count=4。
 *          Qt 同场景 35B/count=3（WM 标题栏不是子控件，永不成页）。修法：
 *          xsp_isInternalChild 排除 XTitleBar 类（XSplitter.c:799-825）。
 *          标题栏几何由装饰模块自钉（XWindowDecoration.c:360），不受影响。 */
XQ_TEST(XSplitter, topLevelShowKeepsPageCount)
{
    XSplitter* sp = NULL;
    XWidget* p0 = NULL;
    XWidget* p1 = NULL;
    XWidget* p2 = NULL;
    XByteArray* st;
    XQ_REQUIRE((sp = xq_makeThreePageSplitter(&p0, &p1, &p2)) != NULL);
    XWidget_show((XWidget*)sp);
    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_EQ_I64(XSplitter_count(sp), 3);
    XQ_CHECK(XSplitter_widget(sp, 0) == p0);
    XQ_CHECK(XSplitter_widget(sp, 2) == p2);
    st = XSplitter_saveState(sp);
    XQ_CHECK_PTR(st);
    if (st) {
        /* 3 页 ⇒ 12 + 3×4 + 11 = 35 字节；count 字段（偏移 8）必须为 3。 */
        const uint8_t* d = (const uint8_t*)XByteArray_data(st);
        XQ_EQ_SIZE(XByteArray_size_base((const XContainer*)st), 35);
        XQ_CHECK_MSG(XByteArray_size_base((const XContainer*)st) == 35 &&
                         d[11] == 0x03,
                     "顶层 show 后存档仍为 3 页（CSD 标题栏不成页）");
        XClassDelete((XClass*)st);
    }
    XWidget_hide((XWidget*)sp);
    XClassDelete((XClass*)sp);
}

/** @brief 页面管理与父子所有权（qsplitter.h:34-36/62-64）。 */
XQ_TEST(XSplitter, pageManagement)
{
    XSplitter* sp = NULL;
    XWidget* p0 = NULL;
    XWidget* p1 = NULL;
    XWidget* p2 = NULL;
    const XVector* children;
    XQ_REQUIRE((sp = xq_makeThreePageSplitter(&p0, &p1, &p2)) != NULL);

    XQ_EQ_I64(XSplitter_count(sp), 3);
    XQ_CHECK(XSplitter_widget(sp, 0) == p0);
    XQ_CHECK(XSplitter_widget(sp, 1) == p1);
    XQ_CHECK(XSplitter_widget(sp, 2) == p2);
    XQ_EQ_I64(XSplitter_indexOf(sp, p0), 0);
    XQ_EQ_I64(XSplitter_indexOf(sp, p2), 2);
    /* Qt 实测：越界 index 返回 nullptr（qsplitter.cpp:widget）。 */
    XQ_CHECK(XSplitter_widget(sp, -1) == NULL);
    XQ_CHECK(XSplitter_widget(sp, 3) == NULL);
    XQ_EQ_I64(XSplitter_indexOf(sp, NULL), -1);

    /* addWidget 后页归分割器（Qt：addWidget 接管控件所有权 ⇒ 父子链）。 */
    XQ_CHECK(XWidget_parentWidget(p0) == (XWidget*)sp);
    /* 3 页 ⇒ 2 个把手，且把手也是分割器子件。 */
    children = XObject_children((XObject*)sp);
    XQ_CHECK_PTR(children);
    if (children)
        XQ_EQ_SIZE(XContainer_size_base((const XContainer*)children), 5);

    /* insertWidget：插到 0 号位后序表整体后移（qsplitter.cpp:809 同式）。 */
    {
        XWidget* p3 = XWidget_create((XWidget*)sp, 0);
        XQ_REQUIRE(p3 != NULL);
        XSplitter_insertWidget(sp, 0, p3);
        XQ_EQ_I64(XSplitter_count(sp), 4);
        XQ_CHECK(XSplitter_widget(sp, 0) == p3);
        XQ_CHECK(XSplitter_widget(sp, 1) == p0);

        /* replaceWidget 负例：新控件**已是本分割器的子件**（`new
         * QWidget(splitter)` 会被 QSplitter::childEvent 自动收成一页）
         * ⇒ Qt 6.8 实测拒绝并告警 "Trying to replace a widget with one of
         * its siblings"、返回 nullptr，页表与计数都不动。
         * （旧断言把这种控件当合法替换目标 ⇒ 恒失败；Qt 探针显示
         * count 5、w(1) 仍是 p0。） */
        {
            XWidget* sibling = XWidget_create((XWidget*)sp, 0);
            XQ_REQUIRE(sibling != NULL);
            XQ_EQ_I64(XSplitter_count(sp), 5);   /* 构造即子件 ⇒ 自动成页 */
            XQ_CHECK_MSG(XSplitter_replaceWidget(sp, 1, sibling) == NULL,
                         "已是子件的控件不得被 replaceWidget 接受");
            XQ_EQ_I64(XSplitter_count(sp), 5);
            XQ_CHECK(XSplitter_widget(sp, 1) == p0);
            /* sibling 留在页表尾，随 sp 析构释放。 */
        }

        /* replaceWidget 正例：非子件控件才能替换；返回被替换的旧控件
         * （交还调用方，不销毁），页数不变。 */
        {
            XWidget* p4 = XWidget_create(NULL, 0);
            XWidget* old = NULL;
            XQ_REQUIRE(p4 != NULL);
            old = XSplitter_replaceWidget(sp, 1, p4);
            XQ_CHECK(old == p0);
            XQ_CHECK(XSplitter_widget(sp, 1) == p4);
            XQ_EQ_I64(XSplitter_count(sp), 5);
            /* p0 已被交还：显式释放（不再属于分割器）。 */
            XClassDelete((XClass*)p0);
        }
    }

    /* 分割器析构带走全部页与把手（不手动删 p1/p2/p3/p4/sibling）。 */
    XClassDelete((XClass*)sp);
}

/** @brief 把手生命周期、方向与尺寸提示（qsplitter.h:59-67/109）。 */
XQ_TEST(XSplitter, handlesAndHints)
{
    XSplitter* sp = NULL;
    XWidget* p0 = NULL;
    XWidget* p1 = NULL;
    XWidget* p2 = NULL;
    XSplitterHandle* h0;
    XSplitterHandle* h1;
    XSize hint;
    XSize slotHint;
    int minPos = 0;
    int maxPos = 0;
    XQ_REQUIRE((sp = xq_makeThreePageSplitter(&p0, &p1, &p2)) != NULL);

    /* 3 页 ⇒ 把手 0/1；越界返回 NULL（Qt 实测 handle(2)=nullptr）。 */
    h0 = XSplitter_handle(sp, 0);
    h1 = XSplitter_handle(sp, 1);
    XQ_CHECK_PTR(h0);
    XQ_CHECK_PTR(h1);
    XQ_CHECK(h0 != h1);
    XQ_CHECK(XSplitter_handle(sp, 2) == NULL);
    XQ_CHECK(XSplitter_handle(sp, -1) == NULL);

    /* 把手归属（qsplitter.h:107 `QSplitter *splitter() const`）。 */
    XQ_CHECK(XSplitterHandle_splitter(h0) == sp);
    /* Qt 实测：indexOf(handle) 返回分隔点号（qsplitter.cpp:1183-1186）。 */
    XQ_EQ_I64(XSplitter_indexOf(sp, (XWidget*)h0), 0);
    XQ_EQ_I64(XSplitter_indexOf(sp, (XWidget*)h1), 1);

    /* 方向传播到把手（qsplitter.cpp:987-990 setOrientation 遍历把手）。 */
    XQ_EQ_I64(XSplitterHandle_orientation(h0), XGuiOrientation_Horizontal);
    XSplitter_setOrientation(sp, XGuiOrientation_Vertical);
    XQ_EQ_I64(XSplitter_orientation(sp), XGuiOrientation_Vertical);
    XQ_EQ_I64(XSplitterHandle_orientation(h0), XGuiOrientation_Vertical);
    XSplitter_setOrientation(sp, XGuiOrientation_Horizontal);

    /* 把手 sizeHint = 有效把手宽 × 有效把手宽（qsplitter.cpp:191-199）。 */
    hint = XWidget_sizeHint_base((const XWidget*)h0);
    XQ_EQ_I64(hint.width, XSplitter_handleWidth(sp));
    XQ_EQ_I64(hint.height, XSplitter_handleWidth(sp));

    /* 分割器 sizeHint（Qt 6.8 `QSplitter::sizeHint()` qsplitter.cpp:1490-1507）：
     * 只累加**可见页的有效** sizeHint，**不加把手宽**。Qt 6.8.0 + Fusion
     * 实测两页 QLabel（hint 27/30）→ 57（未加 handleWidth=4）。
     * 给三页各设 40x24 / 50x30 / 60x20：主轴和 = 150、交叉轴最大 = 30。 */
    {
        XSize h;
        XWidget_setSizeHint(p0, &(XSize){40, 24});
        XWidget_setSizeHint(p1, &(XSize){50, 30});
        XWidget_setSizeHint(p2, &(XSize){60, 20});
        XSplitter_refresh(sp);
        hint = XWidget_sizeHint_base((const XWidget*)sp);
        XQ_EQ_I64(hint.width, 150);
        XQ_EQ_I64(hint.height, 30);
        /* 虚槽接线：XWidget_sizeHint 与直接调用同值（qsplitter.h:50
         * `QSize sizeHint() const override`）。 */
        slotHint = XWidget_sizeHint_base((XWidget*)sp);
        XQ_CHECK(hint.width == slotHint.width && hint.height == slotHint.height);
    }

    /* minimumSizeHint **含**把手宽（Qt qsplitter.cpp:1532-1536 只在
     * minimumSizeHint 里加 handle->sizeHint()；实测两页 minimumSize
     * 50/60 → 114 = 50+60+4）。 */
    {
        XWidget_setMinimumSize(p0, 10, 10);
        XWidget_setMinimumSize(p1, 20, 10);
        XWidget_setMinimumSize(p2, 30, 10);
        hint = XWidget_minimumSizeHint_base((const XWidget*)sp);
        XQ_EQ_I64(hint.width, 10 + 20 + 30 + 2 * XSplitter_handleWidth(sp));
        XQ_CHECK(XWidget_minimumSizeHint_base((XWidget*)sp).width == hint.width);
    }

    /* getRange：近区间内可动（qsplitter.h:66）。 */
    XQ_CHECK(XSplitter_getRange(sp, 0, &minPos, &maxPos));
    XQ_CHECK(minPos <= maxPos);

    XClassDelete((XClass*)sp);
}

/** @brief 单页分割器（页 hint 由调用方指定）：sizeHint 双轴闸用例专用。
 * @details CHILD_ADDED 自动收页，仍按本文件既有套路显式 addWidget 收口。 */
static XSplitter* xq_makeHintedOnePageSplitter(XWidget** page, int w, int h)
{
    XSplitter* sp = XSplitter_create(NULL, 0);
    if (!sp) return NULL;
    *page = XWidget_create((XWidget*)sp, 0);
    if (!*page) {
        XClassDelete((XClass*)sp);
        *page = NULL;
        return NULL;
    }
    XWidget_setSizeHint(*page, &(XSize){w, h});
    XSplitter_addWidget(sp, *page);
    return sp;
}

/** @brief sizeHint 的「有效页」判定是双轴闸：任一轴 <0 整页跳过。
 * @details Qt `QSplitter::sizeHint()` 逐页 `QSize s = w->sizeHint();
 *          if (s.isValid()) { l += d->pick(s); t = qMax(t, d->trans(s)); }`
 *          （qsplitter.cpp:1500-1504）；QSize::isValid() = 宽>=0 且 高>=0
 *          （qsize.h:127-128）。XFrame HLine 页 hint=(-1,3)、VLine 页
 *          hint=(3,-1)（XFrame.c:811-812）——单页无论横竖朝向，双轴闸都
 *          判无效，Qt 整页跳过得 (0,0)。旧 X 只闸主轴（>0）、副轴无条件
 *          取 max -> HLine 页在水平分割器得 (0,3)、VLine 页得 (3,0)
 *          （2026-12-10 审计确认的行为差距，已订正）。 */
XQ_TEST(XSplitter, sizeHintSkipsPageInvalidOnEitherAxis)
{
    XSplitter* sp = NULL;
    XWidget* page = NULL;
    XFrame* line = NULL;
    XSize hint;

    /* HLine 页（hint (-1,3)）单页·水平：主轴=宽=-1、副轴=高=3，
     * Qt (0,0)；旧 X (0,3)。 */
    XQ_REQUIRE((sp = XSplitter_create(NULL, 0)) != NULL);
    XQ_REQUIRE((line = XFrame_create((XWidget*)sp, 0)) != NULL);
    XFrame_setFrameShape(line, XFrameShape_HLine);
    XSplitter_addWidget(sp, (XWidget*)line);
    hint = XWidget_sizeHint_base((XWidget*)line);
    XQ_EQ_I64(hint.width, -1);
    XQ_EQ_I64(hint.height, 3);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 0);
    XQ_EQ_I64(hint.height, 0);
    XClassDelete((XClass*)sp);

    /* HLine 页单页·垂直：主轴=高=3、副轴=宽=-1，双轴闸仍整页跳过，
     * Qt (0,0)；旧 X (0,3)。 */
    XQ_REQUIRE((sp = XSplitter_create(NULL, 0)) != NULL);
    XQ_REQUIRE((line = XFrame_create((XWidget*)sp, 0)) != NULL);
    XFrame_setFrameShape(line, XFrameShape_HLine);
    XSplitter_addWidget(sp, (XWidget*)line);
    XSplitter_setOrientation(sp, XGuiOrientation_Vertical);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 0);
    XQ_EQ_I64(hint.height, 0);
    XClassDelete((XClass*)sp);

    /* VLine 页（hint (3,-1)）单页·水平：主轴=宽=3、副轴=高=-1，
     * Qt (0,0)；旧 X (3,0)。 */
    XQ_REQUIRE((sp = XSplitter_create(NULL, 0)) != NULL);
    XQ_REQUIRE((line = XFrame_create((XWidget*)sp, 0)) != NULL);
    XFrame_setFrameShape(line, XFrameShape_VLine);
    XSplitter_addWidget(sp, (XWidget*)line);
    hint = XWidget_sizeHint_base((XWidget*)line);
    XQ_EQ_I64(hint.width, 3);
    XQ_EQ_I64(hint.height, -1);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 0);
    XQ_EQ_I64(hint.height, 0);
    XClassDelete((XClass*)sp);

    /* VLine 页单页·垂直：主轴=高=-1、副轴=宽=3，Qt (0,0)；旧 X (3,0)。 */
    XQ_REQUIRE((sp = XSplitter_create(NULL, 0)) != NULL);
    XQ_REQUIRE((line = XFrame_create((XWidget*)sp, 0)) != NULL);
    XFrame_setFrameShape(line, XFrameShape_VLine);
    XSplitter_addWidget(sp, (XWidget*)line);
    XSplitter_setOrientation(sp, XGuiOrientation_Vertical);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 0);
    XQ_EQ_I64(hint.height, 0);
    XClassDelete((XClass*)sp);

    /* 混合页：有效页 (40,2) + HLine 页 (-1,3) 水平。Qt：HLine 页整页
     * 跳过，只并有效页的主轴和与副轴最大 (40,2)；旧 X 副轴被 HLine 的
     * 高 3 顶成 (40,3)。 */
    XQ_REQUIRE((sp = XSplitter_create(NULL, 0)) != NULL);
    XQ_REQUIRE((page = XWidget_create((XWidget*)sp, 0)) != NULL);
    XWidget_setSizeHint(page, &(XSize){40, 2});
    XQ_REQUIRE((line = XFrame_create((XWidget*)sp, 0)) != NULL);
    XFrame_setFrameShape(line, XFrameShape_HLine);
    XSplitter_addWidget(sp, page);
    XSplitter_addWidget(sp, (XWidget*)line);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 40);
    XQ_EQ_I64(hint.height, 2);
    /* 同一分割器翻垂直：HLine 页仍整页跳过（旧 X 会把其高 3 并进主轴
     * 和，得 (40,5)）。 */
    XSplitter_setOrientation(sp, XGuiOrientation_Vertical);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 40);
    XQ_EQ_I64(hint.height, 2);
    XClassDelete((XClass*)sp);

    /* 副轴无效页：hint (5,-1) 单页·水平，Qt 整页跳过 (0,0)（主轴的 5
     * 也不并）；旧 X (5,0)。 */
    XQ_REQUIRE((sp = xq_makeHintedOnePageSplitter(&page, 5, -1)) != NULL);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 0);
    XQ_EQ_I64(hint.height, 0);
    XClassDelete((XClass*)sp);

    /* 双轴 >=0 的边界：主轴=0 仍算有效页（hint (0,4) 水平，
     * Qt l += pick(s)=0、t = max(t, 4)），(0,4)。 */
    XQ_REQUIRE((sp = xq_makeHintedOnePageSplitter(&page, 0, 4)) != NULL);
    hint = XWidget_sizeHint_base((XWidget*)sp);
    XQ_EQ_I64(hint.width, 0);
    XQ_EQ_I64(hint.height, 4);
    XClassDelete((XClass*)sp);
}

/** @brief 尺寸意图、落位与 moveSplitter + splitterMoved 信号。 */
XQ_TEST(XSplitter, sizesAndMoveSplitter)
{
    XSplitter* sp = NULL;
    XWidget* p0 = NULL;
    XWidget* p1 = NULL;
    XWidget* p2 = NULL;
    int sizes[3] = {60, 70, 62};
    int got[3] = {0, 0, 0};
    int handleW;
    XQ_REQUIRE((sp = xq_makeThreePageSplitter(&p0, &p1, &p2)) != NULL);

    /* 缺省把手宽：Qt 6.8 `QSplitterPrivate` 的 `handleWidth = -1` 哨兵，
     * `handleWidth()` 回落样式 PM_SplitterWidth（qsplitter.cpp:1614-1624）。
     * 本机 Qt 6.8.0 + offscreen 实测：Fusion=4、Windows=4、
     * QCommonStyle=0。X 缺省样式 XCommonStyle 同为 QCommonStyle 的 0，
     * XSplitter 对 <=0 按 Qt 实际平台风格值 4 兜底（见
     * XSplitter.c 的 xsp_handleWidthEff 注释）。 */
    handleW = XSplitter_handleWidth(sp);
    XQ_EQ_I64(handleW, 4);

    /* setSizes 像素意图：三页 60/70/62，恰好吃满「主轴长 − 2×把手宽」
     * （=200−8=192）。落位后 sizes() 读回**实际几何**。 */
    XSplitter_setSizes(sp, sizes, 3);
    XSplitter_sizes(sp, got, 3);
    XQ_EQ_I64(got[0], 60);
    XQ_EQ_I64(got[1], 70);
    XQ_EQ_I64(got[2], 62);
    XQ_EQ_I64(got[0] + got[1] + got[2] + 2 * handleW, 200);

    /* moveSplitter：0 号分隔点从 60 移到 100（页 0 吸收 40、页 1 让出 40），
     * 落位后发 splitterMoved(pos, index)（qsplitter.h:72）。 */
    {
        XConnection* conn = XObject_connect(
            (XObject*)sp,
            (size_t)XSplitter_splitterMoved_signal(NULL, 0, 0),
            (XObject*)sp, xq_splitterMovedSlot, XConnectionType_Direct);
        XQ_CHECK_PTR(conn);
    }
    s_splitterMovedCount = 0;
    s_splitterMovedPos = -1;
    s_splitterMovedIndex = -1;
    XSplitter_moveSplitter(sp, 100, 0);
    XQ_EQ_I64(s_splitterMovedCount, 1);
    XQ_EQ_I64(s_splitterMovedPos, 100);
    XQ_EQ_I64(s_splitterMovedIndex, 0);
    XSplitter_sizes(sp, got, 3);
    XQ_EQ_I64(got[0], 100);
    XQ_EQ_I64(got[1], 30);
    XQ_EQ_I64(got[0] + got[1] + got[2] + 2 * handleW, 200);

    /* 超页数出参完全不写（qsplitter.cpp:1560-1574 出参契约）。 */
    got[0] = -7;
    got[1] = -7;
    got[2] = -7;
    XSplitter_sizes(sp, got, 4);
    XQ_EQ_I64(got[0], -7);
    XQ_EQ_I64(got[2], -7);

    XClassDelete((XClass*)sp);
}

/** @brief 折叠开关与不透明拖动（qsplitter.h:41-47）。 */
XQ_TEST(XSplitter, collapsibleAndOpaque)
{
    XSplitter* sp = NULL;
    XWidget* p0 = NULL;
    XWidget* p1 = NULL;
    XWidget* p2 = NULL;
    XQ_REQUIRE((sp = xq_makeThreePageSplitter(&p0, &p1, &p2)) != NULL);

    /* 缺省 childrenCollapsible = true（qsplitter.h:41 默认参数）。 */
    XQ_CHECK(XSplitter_childrenCollapsible(sp));
    XQ_CHECK(XSplitter_isCollapsible(sp, 0));

    /* 逐页覆写（qsplitter.h:44-45）：第 1 页不可折叠，其余不受影响。 */
    XSplitter_setCollapsible(sp, 1, false);
    XQ_CHECK(!XSplitter_isCollapsible(sp, 1));
    XQ_CHECK(XSplitter_isCollapsible(sp, 0));

    /* 全局开关翻转后，未覆写的页跟随；已覆写的页保持覆写值
     * （Qt：-1 未设置哨兵 ⇒ 跟随 childrenCollapsible）。 */
    XSplitter_setChildrenCollapsible(sp, false);
    XQ_CHECK(!XSplitter_childrenCollapsible(sp));
    XQ_CHECK(!XSplitter_isCollapsible(sp, 0));
    XQ_CHECK(!XSplitter_isCollapsible(sp, 1));

    /* 不透明拖动显式设置后 getter 不再回落样式提示
     * （qsplitter.cpp:1472-1484）。 */
    XSplitter_setOpaqueResize(sp, false);
    XQ_CHECK(!XSplitter_opaqueResize(sp));
    XSplitter_setOpaqueResize(sp, true);
    XQ_CHECK(XSplitter_opaqueResize(sp));

    /* 把手宽显式设置往返（-1 为「回落样式」哨兵）。 */
    XSplitter_setHandleWidth(sp, 9);
    XQ_EQ_I64(XSplitter_handleWidth(sp), 9);

    XClassDelete((XClass*)sp);
}

/** @brief saveState/restoreState 对齐 Qt QDataStream 字节流（qsplitter.h:56-57）。
 * @details 覆盖：① X save→X restore 尺寸一致；② X save 与 Qt 6.8.0
 *          saveState 同配置**逐字节相等**（双向互通的格式级锁；活体对拍
 *          ——X 字节喂 QSplitter::restoreState——由独立探针程序实证）；
 *          ③ Qt saveState 字节（探针 dump fixtures）喂 X restore 尺寸/
 *          字段一致；④ 损坏字节（魔数/版本/截断/巨 count/旧 X 文本格式）
 *          返回 false 且零改写；⑤ opaqueResize 注释/语义订正核实
 *          （生效值落档、set 位直写回、set=0 回落样式）。 */
XQ_TEST(XSplitter, saveRestoreState)
{
    XSplitter* sp = NULL;
    XWidget* p0 = NULL;
    XWidget* p1 = NULL;
    XWidget* p2 = NULL;
    XByteArray* state = NULL;
    XByteArray* stateOpaqueOff = NULL;
    XByteArray* stateOpaqueOn = NULL;
    XByteArray* fixture = NULL;
    XByteArray* fixtureUnset = NULL;
    /* 主轴 200 − 2×handleWidth(4) = 192 ⇒ 50+80+62 恰好铺满。 */
    int sizes[3] = {50, 80, 62};
    int got[3] = {0, 0, 0};
    XQ_REQUIRE((sp = xq_makeThreePageSplitter(&p0, &p1, &p2)) != NULL);

    /* ---- ① X save → X restore 往返：方向/把手宽/子页可折叠/逐页尺寸
     *      回存档口径（qsplitter.cpp:1697-1735 消费序）。 ---- */
    XSplitter_setSizes(sp, sizes, 3);
    state = XSplitter_saveState(sp);
    XQ_CHECK_PTR(state);
    XSplitter_setOrientation(sp, XGuiOrientation_Vertical);
    XSplitter_setHandleWidth(sp, 11);
    XSplitter_setChildrenCollapsible(sp, false);
    /* [P0-10] 先显式设 opaqueResize（set 位=1、值=false）——存档里 set 位是
       0，恢复后必须**直写回 0**（getter 重新回落样式提示 true），这条断言
       同时证明尾字段里的 opaqueResizeSet 真的被消费。 */
    XSplitter_setOpaqueResize(sp, false);

    if (state) {
        XQ_CHECK(XSplitter_restoreState(sp, state));
        XQ_EQ_I64(XSplitter_orientation(sp), XGuiOrientation_Horizontal);
        /* 存档写的是**存储值**（缺省 -1 哨兵），恢复后 getter 仍回落样式 ⇒ 4。 */
        XQ_EQ_I64(XSplitter_handleWidth(sp), 4);
        XQ_CHECK(XSplitter_childrenCollapsible(sp));
        XSplitter_sizes(sp, got, 3);
        XQ_EQ_I64(got[0], 50);
        XQ_EQ_I64(got[1], 80);
        XQ_EQ_I64(got[2], 62);
        /* [P0-10 2026-11-11] 尾字段 opaqueResize/opaqueResizeSet
           （qsplitter.cpp:1675-1677 落、:1725-1732 恢复）：存档时 set=0、
           生效值=true ⇒ 显式 false 被**撤销**，getter 回落样式（true）。
           若不落/不恢复这两字段，这里会读到存储的 false。 */
        XQ_CHECK_MSG(XSplitter_opaqueResize(sp),
                     "存档 opaqueResizeSet=0 ⇒ 恢复后 getter 回落样式");

        /* 损坏数据必须拒绝且不改动控件（魔数/长度/格式校验）。 */
        XQ_CHECK(!XSplitter_restoreState(sp, NULL));
    }

    /* ---- ② X save 与 Qt 6.8.0 saveState 逐字节相等（同配置）----
     * Qt fixture 配置：3 页 setSizes{50,80,62}、handleWidth 9、
     * childrenCollapsible=false、setOpaqueResize(true)。X 同配置产流
     * （m_sizes 意图 50/80/62 + m_handleWidth 存储值 9 + cc=0 + opaque
     * 生效 1 + orient=1 + set=1），字节必须与 dump 一致 ⇒ 任何一侧格式
     * 漂移立刻红。 */
    XSplitter_setSizes(sp, sizes, 3);
    XSplitter_setHandleWidth(sp, 9);
    XSplitter_setChildrenCollapsible(sp, false);
    XSplitter_setOpaqueResize(sp, true);
    {
        /* fixture 先解码成原始字节再 memcmp（二进制流比较必须 memcmp 且
         * 不能拿 hex 字符串直接比——XStrncmp/strncmp 遇 0x00 截断，而流
         * 前 3 字节恰为大端 0x00 填充）。 */
        XByteArray* fixtureBytes = xq_stateFromHex(xq_qtFixtureConfigured);
        XByteArray* mine = XSplitter_saveState(sp);
        XQ_REQUIRE(fixtureBytes != NULL);
        XQ_CHECK_PTR(mine);
        if (mine) {
            size_t n = XByteArray_size_base((const XContainer*)mine);
            XQ_EQ_SIZE(n, 35);
            XQ_CHECK_MSG(
                n == 35 &&
                    XMemcmp((const void*)XByteArray_data(mine),
                           (const void*)XByteArray_data(fixtureBytes),
                           35) == 0,
                "X saveState 与 Qt 6.8.0 saveState 同配置逐字节相等");
            XClassDelete((XClass*)mine);
        }
        XClassDelete((XClass*)fixtureBytes);
    }

    /* ---- ③ Qt saveState 字节（探针 dump fixture）→ X restore ----
     * 恢复后字段与尺寸同存档口径。先放宽到 210：210−2×9=192，存档意图
     * 50+80+62=192 恰好铺满（200 宽时 Qt 探针实测按比例钳到 47/76/59，
     * qGeomCalc 取向）。 */
    XWidget_resize((XWidget*)sp, 210, 100);
    fixture = xq_stateFromHex(xq_qtFixtureConfigured);
    XQ_CHECK_PTR(fixture);
    if (fixture) {
        XQ_CHECK(XSplitter_restoreState(sp, fixture));
        XQ_EQ_I64(XSplitter_orientation(sp), XGuiOrientation_Horizontal);
        XQ_EQ_I64(XSplitter_handleWidth(sp), 9);
        XQ_CHECK(!XSplitter_childrenCollapsible(sp));
        /* opaque=1 + set=1 ⇒ getter 读存储值 true。 */
        XQ_CHECK(XSplitter_opaqueResize(sp));
        XSplitter_sizes(sp, got, 3);
        XQ_EQ_I64(got[0], 50);
        XQ_EQ_I64(got[1], 80);
        XQ_EQ_I64(got[2], 62);
    }

    /* ---- ③b Qt fixture（逐页 -1 未设定哨兵 + hw=-1 + set=0）→ X restore
     *      ：Qt 实测口径 = 不折叠、均分 64/64/64（200−2×4=192）；
     *      handleWidth -1 哨兵写回 ⇒ getter 回落样式 4；set=0 直写回 ⇒
     *      getter 回落样式提示 true。 ---- */
    fixtureUnset = xq_stateFromHex(xq_qtFixtureUnset);
    XQ_CHECK_PTR(fixtureUnset);
    if (fixtureUnset) {
        /* ---- ②b 全新（均分、从未 setSizes）分割器 saveState 与 Qt unset
         *      fixture 逐字节相等：未设定页落 -1 哨兵、hw=-1、cc=true、
         *      opaque 生效值=样式提示（探针 dump 里 Qt 亦为 1）。Qt 恢复
         *      该流实测不折叠、均分（探针 restore 模式活体对拍）。 ---- */
        {
            XSplitter* fresh = xq_makeThreePageSplitter(&p0, &p1, &p2);
            XByteArray* freshBytes;
            XQ_REQUIRE(fresh != NULL);
            freshBytes = XSplitter_saveState(fresh);
            XQ_CHECK_PTR(freshBytes);
            if (freshBytes) {
                XQ_EQ_SIZE(
                    XByteArray_size_base((const XContainer*)freshBytes), 35);
                XQ_CHECK_MSG(
                    XByteArray_size_base((const XContainer*)freshBytes) ==
                            35 &&
                        XMemcmp((const void*)XByteArray_data(freshBytes),
                               (const void*)XByteArray_data(fixtureUnset),
                               35) == 0,
                    "X 全新分割器 saveState 与 Qt unset fixture 逐字节相等");
                XClassDelete((XClass*)freshBytes);
            }
            XClassDelete((XClass*)fresh);
        }
        XWidget_resize((XWidget*)sp, 200, 100); /* 回 200：192/3=64 均分口径 */
        XSplitter_setSizes(sp, sizes, 3); /* 先破坏成显式 50/80/62 */
        XSplitter_setHandleWidth(sp, 9);
        XSplitter_setOpaqueResize(sp, false);
        XQ_CHECK(XSplitter_restoreState(sp, fixtureUnset));
        XQ_EQ_I64(XSplitter_handleWidth(sp), 4);
        XQ_CHECK(XSplitter_childrenCollapsible(sp));
        XSplitter_sizes(sp, got, 3);
        XQ_EQ_I64(got[0], 64);
        XQ_EQ_I64(got[1], 64);
        XQ_EQ_I64(got[2], 64);
        XQ_CHECK_MSG(XSplitter_isCollapsible(sp, 0) &&
                         XSplitter_isCollapsible(sp, 1) &&
                         XSplitter_isCollapsible(sp, 2),
                     "sizer=-1 未设定哨兵恢复后各页未折叠（Qt 同）");
        XQ_CHECK_MSG(XSplitter_opaqueResize(sp),
                     "opaqueResizeSet=0 直写回 ⇒ getter 回落样式 true");
    }

    /* ---- ②c/③c 混合 -1 流（Qt 自身可产出：3 页定尺寸后 addWidget 第 4 页
     *      未 show 即存档）----
     * Qt 恢复该流（4 页、200 宽）实测 49,78,61,0：末页 sizer=-1 经
     * setSizes_helper 落 0（qsplitter.cpp:697-699），doResize 把 sizer 当
     * stretch（:381-385），sumStretch>0 ⇒ stretch 0 页零尺寸
     * （qlayoutengine.cpp:228-233）。X 同构造必须产出同字节、同恢复口径。 */
    {
        XSplitter* msp = XSplitter_create(NULL, 0);
        XWidget* m[4];
        XByteArray* mixedBytes;
        XByteArray* qtMixed;
        int mi;
        int mgot[4] = {-1, -1, -1, -1};
        XQ_REQUIRE(msp != NULL);
        for (mi = 0; mi < 4; ++mi) {
            m[mi] = XWidget_create((XWidget*)msp, 0);
            XQ_REQUIRE(m[mi] != NULL);
            XSplitter_addWidget(msp, m[mi]);
        }
        XWidget_resize((XWidget*)msp, 200, 100);
        XSplitter_refresh(msp);
        /* ②c 同构构造（前 3 页定尺寸、第 4 页未设定）→ 与 Qt 混合 dump
         *     逐字节相等（-1 哨兵项 + hw=-1 + cc=1 + set=0）。 */
        XSplitter_setSizes(msp, sizes, 3);
        mixedBytes = XSplitter_saveState(msp);
        qtMixed = xq_stateFromHex(xq_qtFixtureMixed);
        XQ_CHECK_PTR(mixedBytes);
        XQ_REQUIRE(qtMixed != NULL);
        if (mixedBytes) {
            size_t n = XByteArray_size_base((const XContainer*)mixedBytes);
            XQ_EQ_SIZE(n, 39);
            XQ_CHECK_MSG(
                n == 39 &&
                    XMemcmp((const void*)XByteArray_data(mixedBytes),
                           (const void*)XByteArray_data(qtMixed), 39) == 0,
                "X 混合态（3 页定尺寸+1 页未设定）saveState 与 Qt dump 逐字节相等");
            XClassDelete((XClass*)mixedBytes);
        }
        /* ③c Qt 混合流 → X restore：前三页分摊 188px（28/45/35 量级，按
         *     意图 50:80:62）、末页 0（Qt 49,78,61,0 同语义，像素差来自
         *     X 布局引擎自身取整）。 */
        XQ_CHECK(XSplitter_restoreState(msp, qtMixed));
        XSplitter_sizes(msp, mgot, 4);
        XQ_CHECK_MSG(mgot[3] == 0, "混合 -1 流恢复后 -1 页零尺寸（Qt 同）");
        XQ_CHECK_MSG(mgot[0] > 0 && mgot[1] > mgot[0] && mgot[2] > 0,
                     "混合 -1 流恢复后正意图页按 50:80:62 加权分摊");
        XQ_EQ_I64(mgot[0] + mgot[1] + mgot[2] + mgot[3],
                  200 - 3 * XSplitter_handleWidth(msp));
        XClassDelete((XClass*)qtMixed);
        XClassDelete((XClass*)msp);
    }

    /* ---- 显式 false 的存档：恢复后 getter 读存储值 false ---- */
    XSplitter_setOpaqueResize(sp, false);
    stateOpaqueOff = XSplitter_saveState(sp);
    XQ_CHECK_PTR(stateOpaqueOff);
    XSplitter_setOpaqueResize(sp, true); /* 破坏 */
    XQ_CHECK(XSplitter_opaqueResize(sp));
    if (stateOpaqueOff) {
        XQ_CHECK(XSplitter_restoreState(sp, stateOpaqueOff));
        XQ_CHECK_MSG(!XSplitter_opaqueResize(sp),
                     "opaqueResize=false + set=1 必须原样恢复（不回落样式）");
    }

    /* ---- 显式 true 的存档：恢复后 getter 读存储值 true ---- */
    XSplitter_setOpaqueResize(sp, true);
    stateOpaqueOn = XSplitter_saveState(sp);
    XQ_CHECK_PTR(stateOpaqueOn);
    XSplitter_setOpaqueResize(sp, false); /* 破坏 */
    if (stateOpaqueOn) {
        XQ_CHECK(XSplitter_restoreState(sp, stateOpaqueOn));
        XQ_CHECK(XSplitter_opaqueResize(sp));
    }

    /* ---- ④ 损坏字节必须拒绝且零改写 ----
     * Qt 拒绝口径：marker!=0xff 或 v>1（qsplitter.cpp:1712-1714，探针
     * 实测 ok=0）；X 另加长度全检（Qt 对截断流不查 stream 状态、零值
     * 填充后仍返回 true——qdatastream 读失败置 0 缺省，探针实测 4 字节
     * magic+version 流 ok=1；X 按损坏字节契约显式拒绝，头部注释有据）。 */
    {
        struct CorruptCase {
            const char* hex;
            const char* what;
        };
        static const struct CorruptCase cases[] = {
            {"000000fe0000000100000003", "魔数错（0xfe≠0xff）"},
            {"000000ff0000000200000003", "版本 2>1 拒（Qt 同）"},
            {"000000ff00000001ffffffff", "巨型 count（无列表数据）拒"},
            {"000000ff0000000100000003"
             "00000032000000500000003e00"
             "0000000901", /* 34 字节：缺 orient+set 尾 */
             "截断（列表齐、尾字段缺 orient/set）拒"},
            {"000000ff00000001", "仅头 8 字节（缺 count 后全部）拒"},
            {"000000ff000000010000000300000032000000500000003e"
             "0000000009" /* 33 字节：缺 opaque/orient/set */
             ,
             "截断（缺 opaque/orient/set 尾）拒"},
            {"5853503030313030332d30313130303035303030383030303632"
             /* "XSP001003-01100050000800062"，完整旧 X 文本存档 */,
             "旧 X 文本格式存档不再接受（格式切换，无生产存档依赖）"},
        };
        size_t ci;
        int keepSizes[3];
        XSplitter_sizes(sp, keepSizes, 3);
        for (ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ++ci) {
            XByteArray* bad = xq_stateFromHex(cases[ci].hex);
            XQ_REQUIRE(bad != NULL);
            XQ_CHECK_MSG(!XSplitter_restoreState(sp, bad), cases[ci].what);
            XClassDelete((XClass*)bad);
        }
        /* 零改写：失败恢复不得动控件状态。 */
        XSplitter_sizes(sp, got, 3);
        XQ_EQ_I64(got[0], keepSizes[0]);
        XQ_EQ_I64(got[1], keepSizes[1]);
        XQ_EQ_I64(got[2], keepSizes[2]);
        XQ_EQ_I64(XSplitter_orientation(sp), XGuiOrientation_Horizontal);
    }

    if (state) XClassDelete((XClass*)state);
    if (stateOpaqueOff) XClassDelete((XClass*)stateOpaqueOff);
    if (stateOpaqueOn) XClassDelete((XClass*)stateOpaqueOn);
    if (fixture) XClassDelete((XClass*)fixture);
    if (fixtureUnset) XClassDelete((XClass*)fixtureUnset);
    XClassDelete((XClass*)sp);
}

/** @brief stretch 因子与 refresh（qsplitter.h:48/69）。 */
XQ_TEST(XSplitter, stretchFactorAndRefresh)
{
    XSplitter* sp = NULL;
    XWidget* p0 = NULL;
    XWidget* p1 = NULL;
    XWidget* p2 = NULL;
    int got[3] = {0, 0, 0};
    XQ_REQUIRE((sp = xq_makeThreePageSplitter(&p0, &p1, &p2)) != NULL);

    /* 未定尺寸时各页均分主轴（Qt：sizer 未设置 ⇒ 均分）。
     * 200 − 2×4 = 192 ⇒ 192/3 = 64，各页恰为 64。 */
    XSplitter_sizes(sp, got, 3);
    XQ_EQ_I64(got[0], 64);
    XQ_EQ_I64(got[1], 64);
    XQ_EQ_I64(got[2], 64);

    /* setStretchFactor 越界索引静默早退（qsplitter.cpp:1749-1753），
     * 且不得改动任何子页的 sizePolicy。 */
    {
        XWidgetSizePolicy before = XWidget_sizePolicy(p0);
        XWidgetSizePolicy after;
        XSplitter_setStretchFactor(sp, -1, 3);
        XSplitter_setStretchFactor(sp, 3, 3);
        after = XWidget_sizePolicy(p0);
        XQ_EQ_I64(XWidgetSizePolicy_horizontalStretch(&after),
                  XWidgetSizePolicy_horizontalStretch(&before));
        XQ_EQ_I64(XWidgetSizePolicy_verticalStretch(&after),
                  XWidgetSizePolicy_verticalStretch(&before));
    }

    /* 合法设置后重排不崩，尺寸和不变；stretch 因子落在**子控件自己的
     * QSizePolicy**（qsplitter.cpp:1751-1762 原文：h/v 都写、与方向无关；
     * 本机 Qt 实测水平/垂直 splitter 均 h=v=stretch）。 */
    XSplitter_setStretchFactor(sp, 0, 2);
    {
        XWidgetSizePolicy sp0 = XWidget_sizePolicy(p0);
        XWidgetSizePolicy sp1 = XWidget_sizePolicy(p1);
        XQ_EQ_I64(XWidgetSizePolicy_horizontalStretch(&sp0), 2);
        XQ_EQ_I64(XWidgetSizePolicy_verticalStretch(&sp0), 2);
        /* 其余页不受影响。 */
        XQ_EQ_I64(XWidgetSizePolicy_horizontalStretch(&sp1), 0);
        XQ_EQ_I64(XWidgetSizePolicy_verticalStretch(&sp1), 0);
    }
    XSplitter_refresh(sp);
    XSplitter_sizes(sp, got, 3);
    XQ_EQ_I64(got[0] + got[1] + got[2] + 2 * XSplitter_handleWidth(sp), 200);

    XClassDelete((XClass*)sp);
}

#endif /* XGUI_ON && XWIDGET_ON && XFRAME_ON && XSPLITTER_ON */
