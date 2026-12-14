/**
 * @file       XSplitter.c
 * @brief      分割器控件实现（对标 Qt 6.8 QSplitter 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 *             [部件模型 2026-10-18 第二阶段] m_pages 权威序表（页序与
 *             children 解耦）；把手经 EXSplitter_CreateHandle 工厂创建、
 *             m_index 槽位单点同步；页增删走 childEvent（CHILD_ADDED
 *             自动收录/CHILD_REMOVED 摘槽，m_blockChildAdd 护栏覆盖
 *             insertWidget/replaceWidget/setRubberBand）；farMin/farMax
 *             折叠迟滞（Threshold=40）+ m_collapsed 位；restoreState
 *             按实际页数钳位消费。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XGridLayout.h" /* XGuiOrientation 方向枚举。 */
#include "XSplitter.h"
#include "XSplitterHandle.h"
#include "XRubberBand.h"
#if XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
#include "XTitleBar.h" /* 内部子件判别：CSD 标题栏不得收录为页。 */
#endif
#include "XStyle.h"
#include "XStyleOption.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XPrintf.h" /* 越界/护栏告警（对标 qWarning）。 */
#include "XGuiConfig.h"

#include "XAlgorithm.h"
#include "XStringUtils.h"
#include "XObject.h"
#include "XVariant.h"
#include "XString.h"
#include "XWidget_Protected.h"

#if XWIDGET_ON && XFRAME_ON && XSPLITTER_ON

/* ==================== 页表与内部工具 ==================== */

#define XSPLITTER_MIN_SIZE 0

/* [Qt 对齐 2026-11-20] saveState/restoreState 产/解 **Qt QDataStream
   字节流**（双向互通）。取证：qsplitter.cpp:1642-1679（save）/ :1697-1735
   （restore）原文 + 本机 Qt 6.8.0 offscreen 探针逐字节 dump 实证
   （探针=QSplitter::saveState 直接十六进制 dump + restoreState 回读，
   临时源码验后已删；fixtures 十六进制固化在
   Test/QtAlign/XSplitterAlignTest.c 与本实现逐字节对锁）。编码
   （QDataStream::setVersion(Qt_5_0)，qdatastream.cpp:1209-1223 qint32
   大端 4 字节 / :1167-1175 qint8 1 字节，qdatastream.h:458-486
   QList 尺寸 quint32 单字段）：字段序 = magic(0xff) → version(1) →
   QList<int> 逐页 sizer → childrenCollapsible → handleWidth →
   opaqueResize() → orientation → opaqueResizeSet（qsplitter.cpp:
   1664-1677）。总长 = 12 + 4×页数 + 10 + (version>=1 ? 1 : 0)。 */
#define XSPLITTER_STATE_MAGIC 0xff
#define XSPLITTER_STATE_VERSION 1
#define XSPLITTER_STATE_HEAD 12      /* magic(4)+version(4)+页数(4) */
#define XSPLITTER_STATE_PAGE 4       /* 每页 qint32 */
#define XSPLITTER_STATE_TAIL 10      /* cc(1)+hw(4)+opaque(1)+orient(4) */
#define XSPLITTER_STATE_TAIL_SET 11  /* v>=1 再加 opaqueResizeSet(1) */

/* [迟滞] adjustPos 吸附阈值（对标 qsplitter.cpp:632 const int Threshold=40）。 */
#define XSPLITTER_ADJUST_THRESHOLD 40

static int xsp_childCount(const XSplitter* self)
{
    if (!self) return 0;
    return self->m_pagesCount;
}

static XWidget* xsp_childAt(const XSplitter* self, int index)
{
    if (!self || index < 0 || index >= self->m_pagesCount) return NULL;
    return self->m_pages ? self->m_pages[index] : NULL;
}

/** @brief 页在权威序表中的位置（indexOf/事件收录/替换共用）。 */
static int xsp_pageIndexOf(const XSplitter* self, const XWidget* widget)
{
    int i;
    if (!self || !widget) return -1;
    for (i = 0; i < self->m_pagesCount; ++i) {
        if (self->m_pages && self->m_pages[i] == widget) return i;
    }
    return -1;
}

/** @brief 现役把手数（=页数-1，页数 0 时 0；由页数推导防双真源漂移）。 */
static int xsp_handleCountOf(const XSplitter* self)
{
    if (!self || self->m_pagesCount <= 0) return 0;
    return self->m_pagesCount - 1;
}

/** @brief 折叠位查询（数组未就绪/越界=展开）。 */
static bool xsp_isCollapsed(const XSplitter* self, int index)
{
    if (!self || !self->m_collapsed || index < 0 ||
        index >= self->m_collapsedCap)
        return false;
    return self->m_collapsed[index] != 0;
}

static int xsp_horiz(const XSplitter* self)
{
    return self->m_orientation != 2; /* 非 Vertical 即水平 */
}

/** @brief 有效把手宽度（存储值 >=0 直接用；-1 哨兵回落样式
 *  PM_SplitterWidth，qsplitter.cpp:1614-1624 原文）。
 * @details Qt 缺省 `d->handleWidth = -1`，`handleWidth()` 现场查询
 *          `style()->pixelMetric(PM_SplitterWidth, nullptr, this)`。
 *          本机 Qt 6.8.0 + offscreen 实测：Fusion=4、Windows=4、
 *          QCommonStyle=0（QCommonStyle 未定义该度量，Qt 返回 0）。
 *          XCommonStyle 是 QCommonStyle 的逐值移植（同样返回 0），但
 *          X 的缺省样式就是它——若原样取 0，所有缺省分割器把手宽 0、
 *          既看不见也抓不住（Qt 的 QSplitterHandle::resizeEvent 还会为
 *          0/1 宽把手补抓取区，本框架无该补偿）。故样式度量 <=0 时按
 *          Qt 两个实际平台风格（Fusion/Windows）的一致值 4 兜底。
 *          显式 setHandleWidth(0) 仍得到 0（qsplitter.cpp:1626-1630 不
 *          钳位，实测 Qt setHandleWidth(0)→0）。 */
static int xsp_handleWidthEff(const XSplitter* self)
{
    int w;
    if (!self) return 0;
    w = self->m_handleWidth;
    if (w >= 0) return w;
#if XSTYLE_ON
    {
        XStyle* style = XWidget_style((const XWidget*)self);
        if (style) {
            w = XStyle_pixelMetric_base(style, XStylePM_SplitterWidth, NULL);
            return w > 0 ? w : 4;
        }
    }
#endif /* XSTYLE_ON */
    return 4;
}

/** @brief 槽位 index 之后是否保留一条把手条带（布局/把手可见性/
 *  contentLen 的唯一定义处，三处必须同口径）。
 *  @details [防死态设计 2026-10-18，⑥] 规则：**相邻两槽位之间恒有一条
 *           把手条带，仅当两侧同时为隐藏页时不留**（Qt :376-380 对隐藏
 *           页整条隐藏把手——第一个可见页的把手同样隐藏，收起一页后不
 *           留任何把手）。部件模型下本可照 Qt，但保留条带使「收起态
 *           可点、可拖、可展开」防死态设计延续（冒烟实证：照 Qt 隐藏后
 *           收起页无任何入口、点边缘 0/10 无法展开）；折叠页（collapsed
 *           位，非隐藏）按可见参与计数——其条带恒保留，收起入口在部件
 *           模型下重新落地。
 *  @note    隐藏页位于**末位槽**时条带由前一槽承接（落在控件内侧），
 *           否则可见页铺满全轴把条带顶出控件（右/下停靠收起死态）。 */
static bool xsp_bandAfter(const XSplitter* self, int index)
{
    XWidget* a;
    XWidget* b;
    if (!self || index < 0) return false;
    if (index + 1 >= xsp_childCount(self)) return false; /* 末槽之后无条带 */
    a = xsp_childAt(self, index);
    b = xsp_childAt(self, index + 1);
    if (!a || !b) return false;
    if (XWidget_isHidden(a) && XWidget_isHidden(b)) return false;
    return true;
}

/** @brief 预留把手条带总宽（轴向可分给页的长度 = 轴长 - 该值）。 */
static int xsp_reservedBandLen(const XSplitter* self)
{
    int count = xsp_childCount(self);
    int bands = 0;
    int i;
    for (i = 0; i < count; ++i) {
        if (xsp_bandAfter(self, i)) ++bands;
    }
    return bands * xsp_handleWidthEff(self);
}

static int xsp_contentLen(const XSplitter* self)
{
    int w = XWidget_width((XWidget*)self);
    int h = XWidget_height((XWidget*)self);
    int len = xsp_horiz(self) ? w : h;
    int reserved;
    if (!self) return 0;
    /* 隐藏页判据=isHidden（控件自身显式隐藏位）；折叠页非隐藏、其条带
       照计（见 xsp_bandAfter）。 */
    reserved = xsp_reservedBandLen(self);
    len -= reserved;
    if (len < 0) len = 0;
    return len;
}

/* ---- 页尺寸意图（对标 Qt QSplitterLayoutStruct::sizer）----
 * 意图 0=未设定或折叠；拖动/setSizes 落位后写入实际尺寸。容器缩放按
 * 已设定页的意图比例重排（doResize），全零=首次布局均分。 */

static int xsp_sizesAt(const XSplitter* self, int index)
{
    if (!self || !self->m_sizes || index < 0 || index >= self->m_sizesCap)
        return 0;
    return self->m_sizes[index];
}

static void xsp_setSizesAt(XSplitter* self, int index, int value)
{
    if (!self || index < 0 || value < 0) return;
    if (index >= self->m_sizesCap) {
        int newCap = index + 8;
        int* p = (int*)XRealloc_System(self->m_sizes,
                                       (size_t)newCap * sizeof(int));
        int i;
        if (!p) return;
        for (i = self->m_sizesCap; i < newCap; ++i) p[i] = 0;
        self->m_sizes = p;
        self->m_sizesCap = newCap;
    }
    self->m_sizes[index] = value;
}

static void xsp_setStretchAt(XSplitter* self, int index, int value)
{
    if (!self || index < 0 || value < 0) return;
    if (index >= self->m_stretchCap) {
        int newCap = index + 8;
        int* p = (int*)XRealloc_System(self->m_stretch,
                                       (size_t)newCap * sizeof(int));
        int i;
        if (!p) return;
        for (i = self->m_stretchCap; i < newCap; ++i) p[i] = 0;
        self->m_stretch = p;
        self->m_stretchCap = newCap;
    }
    self->m_stretch[index] = value;
}

static int xsp_stretchAt(const XSplitter* self, int index)
{
    if (!self || !self->m_stretch || index < 0 || index >= self->m_stretchCap)
        return 0;
    return self->m_stretch[index];
}

/** @brief 折叠位数组扩容（补 0=展开哨兵）。 */
static void xsp_ensureCollapsedCap(XSplitter* self, int pages)
{
    if (pages <= self->m_collapsedCap) return;
    {
        int newCap = pages + 8;
        int8_t* p = (int8_t*)XRealloc_System(self->m_collapsed,
                                             (size_t)newCap * sizeof(int8_t));
        int i;
        if (!p) return;
        for (i = self->m_collapsedCap; i < newCap; ++i) p[i] = 0;
        self->m_collapsed = p;
        self->m_collapsedCap = newCap;
    }
}

static void xsp_ensureCollapsibleCap(XSplitter* self, int pages)
{
    if (pages <= self->m_collapsibleCap) return;
    {
        int newCap = pages + 8;
        int* p = (int*)XRealloc_System(self->m_collapsible,
                                       (size_t)newCap * sizeof(int));
        int i;
        if (!p) return;
        /* 新槽位补 -1（未覆写哨兵）：isCollapsible 以 <0 回退全局开关。 */
        for (i = self->m_collapsibleCap; i < newCap; ++i) p[i] = -1;
        self->m_collapsible = p;
        self->m_collapsibleCap = newCap;
    }
}

/* ==================== 布局 ==================== */

static void xsp_pageSizeRect(const XSplitter* self, int x, int y, int size,
                             XRect* r)
{
    if (xsp_horiz(self))
        XRect_init(r, x, 0, size, XWidget_height((XWidget*)self));
    else
        XRect_init(r, 0, y, XWidget_width((XWidget*)self), size);
}

/** @brief 把手定位（布局尾步与 moveSplitter 落位共用）：把手 i 几何=
 *  页 i 几何之后的条带（游标与页循环同口径推进），可见性随
 *  xsp_bandAfter（相邻两页全隐藏→隐藏；折叠页照留——防死态）。 */
static void xsp_placeHandles(XSplitter* self)
{
    int count = xsp_childCount(self);
    int eff = xsp_handleWidthEff(self);
    int hx = 0;
    int hy = 0;
    int i;
    for (i = 0; i < count; ++i) {
        XWidget* child = xsp_childAt(self, i);
        XWidget* hw;
        XRect hr;
        bool band = xsp_bandAfter(self, i);
        if (i >= xsp_handleCountOf(self) || !self->m_handles) continue;
        hw = (XWidget*)self->m_handles[i];
        if (!hw) continue;
        if (child && !XWidget_isHidden(child)) {
            if (xsp_horiz(self)) hx += XWidget_width(child);
            else hy += XWidget_height(child);
        }
        if (xsp_horiz(self))
            XRect_init(&hr, hx, 0, eff, XWidget_height((XWidget*)self));
        else
            XRect_init(&hr, 0, hy, XWidget_width((XWidget*)self), eff);
        if (XWidget_x(hw) != hr.x || XWidget_y(hw) != hr.y ||
            XWidget_width(hw) != hr.width ||
            XWidget_height(hw) != hr.height)
            XWidget_update(hw);
        XWidget_setGeometryRect(hw, &hr);
        if (band) {
            if (XWidget_isHidden(hw)) XWidget_setVisible(hw, true);
            if (xsp_horiz(self)) hx += eff;
            else hy += eff;
        } else {
            if (!XWidget_isHidden(hw)) XWidget_setVisible(hw, false);
        }
    }
}

/** @brief 布局四分支（对标 doResize + 折叠语义）：
 *  ① isHidden→零几何+意图保留+不计 unset；② collapsed→零几何+条带
 *  保留+不计 unset（与①互斥于③④——收起页不复活钉子）；③ sizer>0→
 *  按权重；④ 未设定→均分/stretch 池。末位可见页吸收余量。 */
static void xsp_layout(XSplitter* self)
{
    int count = xsp_childCount(self);
    int i;
    int len;
    int used = 0;
    int perPage;
    int x = 0;
    int y = 0;
    int curTotal = 0;
    int unset = 0;
    int weightLen;
    int stretchSum = 0;
    int visible = 0;
    int lastVisible = -1;
    bool zeroShare;
    bool geoChanged = false;
    if (!self || count <= 0) return;
    len = xsp_contentLen(self);
    for (i = 0; i < count; ++i) {
        XWidget* child = xsp_childAt(self, i);
        if (!child || XWidget_isHidden(child) || xsp_isCollapsed(self, i))
            continue; /* ①②均不入池 */
        ++visible;
        if (xsp_sizesAt(self, i) > 0) curTotal += xsp_sizesAt(self, i);
        else ++unset;
    }
    for (i = 0; i < count; ++i) {
        XWidget* child = xsp_childAt(self, i);
        if (!child || XWidget_isHidden(child) || xsp_isCollapsed(self, i))
            continue;
        if (xsp_sizesAt(self, i) <= 0 && xsp_stretchAt(self, i) > 0)
            stretchSum += xsp_stretchAt(self, i);
    }
    /* [Qt 混合尺寸口径 2026-11-20] Qt doResize 在「子控件未设 stretch」
       时把 sizer 当 stretch（qsplitter.cpp:381-385
       `a[j].stretch = s->getWidgetSize(orient)`），qGeomCalc 在
       sumStretch>0 时按 stretch 比例分配、stretch 0 的项只拿基值
       （qlayoutengine.cpp:228-233），于是**有正 sizer 页时 0/未设定页
       得 0 尺寸**；全部 sizer<=0 时 sumStretch=0 走 expansive 均分
       （qlayoutengine.cpp:230-233）。本机 Qt 6.8.0 offscreen 探针实测：
       存档 {50,-1,-1}→192,0,0；{-1,-1,-1}/{0,0,0}→64,64,64；
       {50,80,62,-1}→49,78,61,0。X 侧同规则 ⇒ 未设定页（m_sizes 0）在
       存在正意图页时零尺寸，否则均分。stretch 页保留 X 原有加权路径
       （stretchSum>0 时不启用本规则，避免与既有 stretch 语义互踩）。 */
    zeroShare = (curTotal > 0 && stretchSum == 0);
    perPage = visible > 0 ? len / visible : 0;
    weightLen = zeroShare ? len : len - unset * perPage;
    /* 余量吸收页：参与分配的最后一个可见页（zeroShare 时零尺寸页不吃
       余量，否则会把整段余量塞给一个应得 0 的页）。 */
    for (i = 0; i < count; ++i) {
        XWidget* child = xsp_childAt(self, i);
        int sz;
        if (!child || XWidget_isHidden(child) || xsp_isCollapsed(self, i))
            continue;
        sz = xsp_sizesAt(self, i);
        if (zeroShare && sz <= 0) continue;
        lastVisible = i;
    }
    for (i = 0; i < count; ++i) {
        XWidget* child = xsp_childAt(self, i);
        XRect r;
        int sizer;
        int size;
        int band;
        if (!child) continue;
        band = xsp_bandAfter(self, i) ? xsp_handleWidthEff(self) : 0;
        if (XWidget_isHidden(child)) {
            /* ① 隐藏页：零几何（意图保留），右缘=当前游标；条带按
               xsp_bandAfter 保留（防死态，见该函数注）。 */
            xsp_pageSizeRect(self, x, y, 0, &r);
            if (XWidget_x(child) != r.x || XWidget_y(child) != r.y ||
                XWidget_width(child) != r.width ||
                XWidget_height(child) != r.height)
                geoChanged = true;
            XWidget_setGeometryRect(child, &r);
            if (xsp_horiz(self)) x += band;
            else y += band;
            continue;
        }
        if (xsp_isCollapsed(self, i)) {
            /* ② 折叠页：零几何+条带保留+不入池（hysteresis#6；非隐藏
               故 bandAfter 照留——收起入口在部件模型下重建）。 */
            xsp_pageSizeRect(self, x, y, 0, &r);
            if (XWidget_x(child) != r.x || XWidget_y(child) != r.y ||
                XWidget_width(child) != r.width ||
                XWidget_height(child) != r.height)
                geoChanged = true;
            XWidget_setGeometryRect(child, &r);
            if (xsp_horiz(self)) x += band;
            else y += band;
            continue;
        }
        sizer = xsp_sizesAt(self, i);
        if (sizer > 0) {
            size = curTotal > 0
                ? (int)(((long long)weightLen * sizer) / curTotal)
                       : 0;
        } else if (stretchSum > 0) {
            int sf = xsp_stretchAt(self, i);
            size = (sf > 0)
                ? (int)(((long long)perPage * unset * sf) / stretchSum)
                : 0;
        } else if (zeroShare) {
            size = 0; /* Qt 混合口径：有正 sizer 页时未设定页零尺寸。 */
        } else {
            size = perPage;
        }
        if (i == lastVisible) size = len - used;   /* 末位可见页吸收余量。 */
        if (size < 0) size = 0;
        xsp_pageSizeRect(self, x, y, size, &r);
        if (XWidget_x(child) != r.x || XWidget_y(child) != r.y ||
            XWidget_width(child) != r.width ||
            XWidget_height(child) != r.height) {
            geoChanged = true;
            XWidget_update(child);
        }
        XWidget_setGeometryRect(child, &r);
        used += size;
        if (xsp_horiz(self)) x += size + band;
        else y += size + band;
    }
    xsp_placeHandles(self);
    if (geoChanged) XWidget_update((XWidget*)self);
}

static void xsp_emitMoved(XSplitter* self, int pos, int index)
{
    XVarList* args = XVarList_Create(XVar(int, pos), XVar(int, index));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XSplitter_splitterMoved_signal, args,
                           NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* ==================== 拖动区间（近/远）与迟滞 ==================== */

/** @brief 单页在拖动方向上的 smartMin（max(minimumSize, minimumSizeHint)
 *  主轴分量）——setSizes 钳位与拖拽钳位共用的唯一口径（防闪烁）。 */
static int xsp_smartMin(const XSplitter* self, int index)
{
    XWidget* child = xsp_childAt(self, index);
    XSize ms;
    XSize mh;
    int minz;
    if (!child) return 0;
    ms = XWidget_minimumSize(child);
    mh = XWidget_minimumSizeHint_base(child);
    minz = xsp_horiz(self)
               ? (ms.width > mh.width ? ms.width : mh.width)
               : (ms.height > mh.height ? ms.height : mh.height);
    return minz > 0 ? minz : 0;
}

static int xsp_pageSize(const XSplitter* self, int index)
{
    XWidget* child = xsp_childAt(self, index);
    if (!child) return 0;
    return xsp_horiz(self) ? XWidget_width(child) : XWidget_height(child);
}

/** @brief 分隔点 b 的近/远区间（+hw·B_left 把手贡献修正）。
 *  nearMin'(b)=Σ_{i≤b,可见}smartMin(i)+hw·B_left(b)；
 *  nearMax'(b)=contentLen−Σ_{i>b,可见}smartMin(i)+hw·B_left(b)；
 *  farMin=nearMin−近邻首个可见可折叠页 smartMin；
 *  farMax=nearMax+近邻首个可见可折叠页 smartMin（qsplitter.cpp:545-571/
 *  :614-618；B_left=分隔点前条带数——Qt addContribution 把手宽计入
 *  min/max，XGui 现坐标（条带原点）漏计中间条带，本修正是其落地）。 */
static void xsp_rangeEx(const XSplitter* self, int b, int* nearMin,
                        int* nearMax, int* farMin, int* farMax)
{
    int count = xsp_childCount(self);
    int hw = xsp_handleWidthEff(self);
    int total = xsp_contentLen(self);
    int bLeft = 0;
    int mn = 0;
    int mx;
    int cB = 0;
    int cA = 0;
    int i;
    for (i = 0; i < b; ++i) {
        if (xsp_bandAfter(self, i)) ++bLeft;
    }
    for (i = 0; i <= b; ++i) {
        XWidget* ch = xsp_childAt(self, i);
        if (!ch || XWidget_isHidden(ch)) continue;
        mn += xsp_smartMin(self, i);
    }
    mx = total;
    for (i = b + 1; i < count; ++i) {
        XWidget* ch = xsp_childAt(self, i);
        if (!ch || XWidget_isHidden(ch)) continue;
        mx -= xsp_smartMin(self, i);
    }
    /* 交叉钳位（qsplitter.cpp:607-611）：区间不反向。 */
    if (mx < mn) {
        int over = mn - mx;
        for (i = b; i >= 0 && over > 0; --i) {
            XWidget* ch = xsp_childAt(self, i);
            int contrib;
            if (!ch || XWidget_isHidden(ch)) continue;
            contrib = xsp_smartMin(self, i);
            if (contrib > over) contrib = over;
            mn -= contrib;
            over -= contrib;
        }
        if (mx < mn) mx = mn;
    }
    mn += hw * bLeft;
    mx += hw * bLeft;
    if (mn < 0) mn = 0;
    if (mx < mn) mx = mn;
    /* 近邻首个可见可折叠页的 smartMin（smartMin=0 邻页→far≡near）。 */
    for (i = b; i >= 0; --i) {
        XWidget* ch = xsp_childAt(self, i);
        if (!ch || XWidget_isHidden(ch)) continue;
        if (XSplitter_isCollapsible(self, i)) cB = xsp_smartMin(self, i);
        break;
    }
    for (i = b + 1; i < count; ++i) {
        XWidget* ch = xsp_childAt(self, i);
        if (!ch || XWidget_isHidden(ch)) continue;
        if (XSplitter_isCollapsible(self, i)) cA = xsp_smartMin(self, i);
        break;
    }
    if (nearMin) *nearMin = mn;
    if (nearMax) *nearMax = mx;
    if (farMin) *farMin = mn - cB;
    if (farMax) *farMax = mx + cA;
}

/** @brief adjustPos（对标 qsplitter.cpp:630-659，Threshold=40）：近区间
 *  内原样；出近区间 delta>cSize/2 且 delta>=min(40,cSize)→吸附 far 端
 *  （折叠），否则弹回近端。 */
static int xsp_adjustPos(const XSplitter* self, int b, int pos)
{
    int nearMin, nearMax, farMin, farMax;
    xsp_rangeEx(self, b, &nearMin, &nearMax, &farMin, &farMax);
    if (pos >= nearMin && pos <= nearMax) return pos;
    if (pos < nearMin) {
        int delta = nearMin - pos;
        int cSize = nearMin - farMin;
        int threshold = cSize < XSPLITTER_ADJUST_THRESHOLD
                            ? cSize : XSPLITTER_ADJUST_THRESHOLD;
        if (cSize > 0 && delta > cSize / 2 && delta >= threshold)
            return farMin;
        return nearMin;
    }
    {
        int delta = pos - nearMax;
        int cSize = farMax - nearMax;
        int threshold = cSize < XSPLITTER_ADJUST_THRESHOLD
                            ? cSize : XSPLITTER_ADJUST_THRESHOLD;
        if (cSize > 0 && delta > cSize / 2 && delta >= threshold)
            return farMax;
        return nearMax;
    }
}

/** @brief 写回页状态：sizer=几何尺寸；尺寸 0 且可折叠→collapsed=1，
 *  尺寸>0→清 collapsed（拖 far 落 0/拖回复原，hysteresis#4/#5）。 */
static void xsp_storePageState(XSplitter* self, int index, int size)
{
    xsp_setSizesAt(self, index, size);
    xsp_ensureCollapsedCap(self, index + 1);
    if (!self->m_collapsed || index >= self->m_collapsedCap) return;
    if (size == 0)
        self->m_collapsed[index] =
            XSplitter_isCollapsible(self, index) ? 1 : 0;
    else
        self->m_collapsed[index] = 0;
}

/** @brief 落几何：页 b 吸收 move、页 b+1 让出（可负号双向），其后各页
 *  整体平移；随后 storeSizes+把手定位+splitterMoved（对标 doMove :757-791
 *  +setGeo+storeSizes :533-539；隐藏页自然跳传——其尺寸钳 0 不复活）。 */
static void xsp_applyMove(XSplitter* self, int b, int move, int posAdj)
{
    int count = xsp_childCount(self);
    XWidget* cur = xsp_childAt(self, b);
    XWidget* next = xsp_childAt(self, b + 1);
    int i;
    if (!cur || !next || move == 0) return;
    if (xsp_horiz(self)) {
        XRect r;
        int curW = XWidget_width(cur) + move;
        int nextX = XWidget_x(next) + move;
        int nextW = XWidget_width(next) - move;
        int trailing;
        if (curW < 0) curW = 0;
        if (nextW < 0) nextW = 0;
        XRect_init(&r, XWidget_x(cur), 0, curW, XWidget_height(cur));
        XWidget_setGeometryRect(cur, &r);
        XRect_init(&r, nextX, 0, nextW, XWidget_height(next));
        XWidget_setGeometryRect(next, &r);
        /* 后续页自 next 右缘重排（保持各自尺寸；对标 doMove 尾页处理
           ——next 右缘不变式使重排回原位，不产生缝隙/溢出）。 */
        trailing = nextX + nextW + xsp_handleWidthEff(self);
        for (i = b + 2; i < count; ++i) {
            XWidget* ch = xsp_childAt(self, i);
            if (!ch) continue;
            XRect_init(&r, trailing, 0, XWidget_width(ch),
                       XWidget_height(ch));
            XWidget_setGeometryRect(ch, &r);
            trailing += XWidget_width(ch) + xsp_handleWidthEff(self);
        }
    } else {
        XRect r;
        int curH = XWidget_height(cur) + move;
        int nextY = XWidget_y(next) + move;
        int nextH = XWidget_height(next) - move;
        int trailing;
        if (curH < 0) curH = 0;
        if (nextH < 0) nextH = 0;
        XRect_init(&r, 0, XWidget_y(cur), XWidget_width((XWidget*)self),
                   curH);
        XWidget_setGeometryRect(cur, &r);
        XRect_init(&r, 0, nextY, XWidget_width((XWidget*)self), nextH);
        XWidget_setGeometryRect(next, &r);
        trailing = nextY + nextH + xsp_handleWidthEff(self);
        for (i = b + 2; i < count; ++i) {
            XWidget* ch = xsp_childAt(self, i);
            if (!ch) continue;
            XRect_init(&r, 0, trailing, XWidget_width(ch),
                       XWidget_height(ch));
            XWidget_setGeometryRect(ch, &r);
            trailing += XWidget_height(ch) + xsp_handleWidthEff(self);
        }
    }
    /* storeSizes（qsplitter.cpp:533-539）：以现几何刷新全页意图+折叠位。 */
    for (i = 0; i < count; ++i)
        xsp_storePageState(self, i, xsp_pageSize(self, i));
    xsp_placeHandles(self);
    XWidget_update((XWidget*)self);
    xsp_emitMoved(self, posAdj, b);
}

void XSplitter_moveSplitter(XSplitter* self, int pos, int b)
{
    int count;
    int nearMin, nearMax, farMin, farMax;
    int oldPos, delta, posAdj;
    int curSize, nextSize, give;
    int collapseCur, collapseNext;
    XWidget* cur;
    XWidget* next;
    if (!self) return;
    count = xsp_childCount(self);
    if (b < 0 || b >= count - 1) return;
    cur = xsp_childAt(self, b);
    next = xsp_childAt(self, b + 1);
    if (!cur || !next) return;
    xsp_rangeEx(self, b, &nearMin, &nearMax, &farMin, &farMax);
    posAdj = xsp_adjustPos(self, b, pos);
    /* 旧把位 = 条带原点 = 页 b 右缘/下缘。 */
    oldPos = xsp_horiz(self)
        ? XWidget_x(cur) + XWidget_width(cur)
        : XWidget_y(cur) + XWidget_height(cur);
    delta = posAdj - oldPos;
    if (delta == 0) return;
    curSize = xsp_pageSize(self, b);
    nextSize = xsp_pageSize(self, b + 1);
    /* mayCollapse=collapsible && 越近端（吸附端）；隐藏页不参与折叠。 */
    collapseCur = (farMin < nearMin && posAdj <= farMin &&
                   !XWidget_isHidden(cur));
    collapseNext = (farMax > nearMax && posAdj >= farMax &&
                    !XWidget_isHidden(next));
    if (delta > 0) {
        /* 页 b 吸收、页 b+1 让出：折叠端可让到 0，否则钳 smartMin
           （隐藏页跳传：无钳——其几何恒 0）。 */
        int limit = collapseNext ? 0
                    : (XWidget_isHidden(next) ? 0 : xsp_smartMin(self, b + 1));
        give = nextSize - limit;
        if (give < 0) give = 0;
        if (give > delta) give = delta;
        if (give == 0) return;
        xsp_applyMove(self, b, give, posAdj);
    } else {
        int limit = collapseCur ? 0
                    : (XWidget_isHidden(cur) ? 0 : xsp_smartMin(self, b));
        give = curSize - limit;
        if (give < 0) give = 0;
        if (give > -delta) give = -delta;
        if (give == 0) return;
        xsp_applyMove(self, b, -give, posAdj);
    }
}

/** @brief 非透明拖动橡皮筋（对标 QSplitterPrivate::setRubberBand，
 *  qsplitter.cpp:1301-1327）：pos<0 摘除（deleteLater），否则创建/复用
 *  XRubberBand(Line) 子件定位显示。rBord=3 的 3px 内缩在 XRubberBand
 *  自绘路径无对应物，登记偏差。 */
void xsp_setRubberBand(XSplitter* self, int pos)
{
#if XRUBBERBAND_ON
    XRubberBand* rb;
    if (!self) return;
    rb = (XRubberBand*)self->m_rubberBand;
    if (pos < 0) {
        if (rb) {
            self->m_rubberBand = NULL;
            XObject_deleteLater((XObject*)rb);
        }
        return;
    }
    if (!rb) {
        /* 橡皮筋不收录为页；保存-恢复外层护栏（嵌套安全）。 */
        int wasBlocked = self->m_blockChildAdd;
        self->m_blockChildAdd = 1;
        rb = XRubberBand_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                   XRubberBandShape_Line, (XWidget*)self);
        self->m_blockChildAdd = wasBlocked;
        if (!rb) return;
        self->m_rubberBand = rb;
    }
    {
        XRect r;
        int hw = xsp_handleWidthEff(self);
        if (xsp_horiz(self))
            XRect_init(&r, pos, 0, hw, XWidget_height((XWidget*)self));
        else
            XRect_init(&r, 0, pos, XWidget_width((XWidget*)self), hw);
        XWidget_setGeometryRect((XWidget*)rb, &r);
        XWidget_setVisible((XWidget*)rb, true);
    }
#else
    (void)self;
    (void)pos;
#endif /* XRUBBERBAND_ON */
}

/* ==================== 事件处理 ==================== */

static void VX_splitter_resizeEvent(XWidget* self, XEvent* event)
{
    xsp_layout((XSplitter*)self);
}

/** @brief STYLE_CHANGE→updateHandles（=重排+各把手重绘，qsplitter.cpp:
 *  1634-1640/:670-674）；其余事件走基类。 */
static void xsp_updateHandles(XSplitter* self)
{
    int i;
    int handles;
    xsp_layout(self);
    handles = xsp_handleCountOf(self);
    for (i = 0; i < handles; ++i) {
        if (self->m_handles && self->m_handles[i])
            XWidget_update((XWidget*)self->m_handles[i]);
    }
}

static void VX_splitter_changeEvent(XWidget* self, XEvent* event)
{
    if (self && event && XEvent_type(event) == XEVENT_TYPE_STYLE_CHANGE) {
        xsp_updateHandles((XSplitter*)self);
        XEvent_accept(event);
        return;
    }
    XEvent_accept(event);
}

/** @brief 内部子件判别（把手/橡皮筋/CSD 标题栏不收录为页——类虚表比对）。
 * @details CSD 标题栏（XTitleBar，XWindowDecoration.c:390-393 以宿主为
 *          父创建）在分割器作为**顶层控件**被 show 时经 CHILD_ADDED 到达
 *          ⇒ 若收录成页，页数多 1、saveState 多一个 -1 项（2026-11-20
 *          探针实测：3 页顶层 show 后 count=4、存档 39B/count=4；Qt 同
 *          场景 35B/count=3——Qt 的 WM 标题栏不是子控件，永不成页）。
 *          标题栏几何由装饰模块自钉（XWindowDecoration.c:360
 *          XWidget_setGeometry(bar,0,0,w,h)），排除后不受分割器布局影响。 */
static bool xsp_isInternalChild(const XObject* child)
{
    XVtable* vt;
    if (!child) return true;
    vt = XClassGetVtable((XObject*)child);
    if (vt == XSplitterHandle_class_init()) return true;
#if XRUBBERBAND_ON
    if (vt == XRubberBand_class_init()) return true;
#endif
#if XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    if (vt == XTitleBar_class_init()) return true;
#endif
    return false;
}

/** @brief EXObject_Event 重载（对标 QSplitter::event/childEvent 链）：
 *  CHILD_ADDED 自动收录（qsplitter.cpp:1263-1293）、CHILD_REMOVED 摘槽
 *  +deleteLater 把手、LAYOUT_REQUEST→重排（m_inLayout 防重入）、
 *  STYLE_CHANGE→updateHandles；CHILD_POLISHED 补 show（XWidget.c:9100-9107
 *  XWidget_ensurePolished 每子件向父发一次，是**类虚表已落定**的可靠
 *  时点——迟到归类的内部子件在此摘槽，见下）。 */
static void xsp_insertSlot(XSplitter* self, int index, XWidget* widget);
static void xsp_removeSlot(XSplitter* self, int index);

static bool VX_splitter_event(XObject* self, XEvent* event)
{
    XSplitter* sp = (XSplitter*)self;
    if (sp && event) {
        int type = XEvent_type(event);
        if (type == XEVENT_TYPE_CHILD_ADDED ||
            type == XEVENT_TYPE_CHILD_REMOVED ||
            type == XEVENT_TYPE_CHILD_POLISHED) {
            XChildEvent* ce = (XChildEvent*)event;
            XObject* child = XChildEvent_child(ce);
            if (child && child->m_is_widget) {
                int idx = xsp_pageIndexOf(sp, (const XWidget*)child);
                if (!sp->m_blockChildAdd && xsp_isInternalChild(child)) {
                    /* [迟到归类 2026-11-20] 子类构造把「挂父链」排在
                       「落本类虚表」之前（XTitleBar_init: XWidget_init(parent)
                       → XClassSetVtable(XTitleBar)），CHILD_ADDED 同步派发时
                       读到的是基类虚表 ⇒ 类别判别只能推迟到类已落定的
                       CHILD_POLISHED（XWidget_ensurePolished 向父发，
                       XWidget.c:9100-9107；装饰模块建条后立即 show ⇒ 必经）。
                       已在页表里的迟到内部子件此处摘槽（不销毁部件本身：
                       标题栏归装饰模块所有），几何由装饰模块自钉。 */
                    if (idx >= 0) {
                        xsp_removeSlot(sp, idx);
                        xsp_layout(sp);
                    }
                } else if (!sp->m_blockChildAdd) {
                    if (type == XEVENT_TYPE_CHILD_ADDED) {
                        if (idx < 0) {
                            xsp_insertSlot(sp, sp->m_pagesCount,
                                           (XWidget*)child);
                            xsp_layout(sp);
                        }
                    } else if (type == XEVENT_TYPE_CHILD_POLISHED) {
                        if (idx >= 0 && !XWidget_isHidden((XWidget*)child))
                            XWidget_setVisible((XWidget*)child, true);
                    } else if (idx >= 0) {
                        xsp_removeSlot(sp, idx);
                        xsp_layout(sp);
                    }
                }
            }
            XEvent_accept(event);
            return true;
        }
        if (type == XEVENT_TYPE_LAYOUT_REQUEST) {
            if (!sp->m_inLayout) {
                sp->m_inLayout = 1;
                xsp_layout(sp);
                sp->m_inLayout = 0;
            }
            XEvent_accept(event);
            return true;
        }
        if (type == XEVENT_TYPE_STYLE_CHANGE) {
            xsp_updateHandles(sp);
            XEvent_accept(event);
            return true;
        }
    }
    /* [基类调用定式 2026-10-18] XObject_event_base 内部走虚分派
       （XClassGetVirtualFunc(self, EXObject_Event)），从重载内调用即
       无限自递归（首跑 gdb 实证栈溢出）——基类调用必须取基类虚表
       条目。**父级必须取 XWidget 而非 XObject**：EXObject_Event 在
       XWidget 虚表=VXWidget_event（按 XEventType 分派到 RESIZE/MOUSE/
       ENTER 等 25 个 widget 事件槽），挂到 XObject（VXObject_event）
       会整层跳过 XWidget 派发——RESIZE 永远到不了 EXWidget_ResizeEvent
       → xsp_layout 在 resize 后永不重跑 → 分割条子级恒卡旧几何
       （10-18 实证：最大化/90→0 后中段不跟随，SPPROBE 零命中）。
       VXWidget_event 为静态函数，经 XClass_Parent 调用无自递归。 */
    return XClass_Parent(XWidget, EXObject_Event,
                         bool (*)(XObject*, XEvent*))(self, event);
}

/* ==================== 生命周期与虚表 ==================== */

static void VX_splitter_deinit(XSplitter* self)
{
    if (!self) return;
    /* 级联摘子的 CHILD_REMOVED 不回写：先摘权威序表/把手表/折叠位。 */
    self->m_blockChildAdd = 1;
    self->m_rubberBand = NULL; /* 橡皮筋为子件随级联析构。 */
    if (self->m_collapsible) {
        XFree_System(self->m_collapsible);
        self->m_collapsible = NULL;
        self->m_collapsibleCap = 0;
    }
    if (self->m_sizes) {
        XFree_System(self->m_sizes);
        self->m_sizes = NULL;
        self->m_sizesCap = 0;
    }
    if (self->m_stretch) {
        XFree_System(self->m_stretch);
        self->m_stretch = NULL;
        self->m_stretchCap = 0;
    }
    if (self->m_collapsed) {
        XFree_System(self->m_collapsed);
        self->m_collapsed = NULL;
        self->m_collapsedCap = 0;
    }
    if (self->m_pages) {
        XFree_System(self->m_pages);
        self->m_pages = NULL;
        self->m_pagesCap = 0;
    }
    self->m_pagesCount = 0;
    if (self->m_handles) {
        XFree_System(self->m_handles);
        self->m_handles = NULL;
        self->m_handlesCap = 0;
    }
    XClass_Deinit_Parent(XFrame, (XFrame*)self);
}

/** @brief 把手工厂默认实现（EXSplitter_CreateHandle）：new XSplitterHandle
 *  并回写 m_index；子类可重载定制把手。 */
static XSplitterHandle* VX_splitter_createHandle(XSplitter* self, int index)
{
    XSplitterHandle* h = XSplitterHandle_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, (XGuiOrientation)self->m_orientation,
        self, 0);
    if (h) h->m_index = (int16_t)index;
    return h;
}

/* SizeHint 族虚槽（`VX*` 槽体，业务定义在本文件尾部「尺寸提示」节；
 * 按《api命名风格》*_base 契约：业务逻辑只放 `VX*` 槽体，对外唯一入口
 * 是分派 `XWidget_sizeHint_base`）。 */
static XSize VXSplitter_sizeHint(const XWidget* self);
static XSize VXSplitter_minimumSizeHint(const XWidget* self);

XVtable* XSplitter_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XSplitter)
    XVTABLE_INHERIT_XCLASS(XFrame);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXSplitter_sizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXSplitter_minimumSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VX_splitter_event);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VX_splitter_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent, VX_splitter_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXSplitter_CreateHandle,
                             VX_splitter_createHandle);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_splitter_deinit);
    return XVTABLE_DEFAULT;
}

/* ==================== 槽位单点同步（页/把手序表维护） ==================== */

/** @brief 页插入槽：m_pages 插入 + 折叠位扩容 + 新分隔点把手（贴近新页
 *  插入，后移槽回写 m_index——单点同步真源）。须在 m_blockChildAdd
 *  护栏内调用（把手创建的 setParent 触发 CHILD_ADDED 被吞）。 */
static void xsp_insertSlot(XSplitter* self, int index, XWidget* widget)
{
    int i;
    int at;
    int handles;
    if (!self || !widget || index < 0 || index > self->m_pagesCount) return;
    if (self->m_pagesCount >= self->m_pagesCap || !self->m_pages) {
        int newCap = self->m_pagesCount + 8;
        XWidget** p = (XWidget**)XRealloc_System(
            self->m_pages, (size_t)newCap * sizeof(XWidget*));
        if (!p) return;
        self->m_pages = p;
        self->m_pagesCap = newCap;
    }
    for (i = self->m_pagesCount; i > index; --i)
        self->m_pages[i] = self->m_pages[i - 1];
    self->m_pages[index] = widget;
    self->m_pagesCount++;
    xsp_ensureCollapsedCap(self, self->m_pagesCount);
    handles = xsp_handleCountOf(self); /* 插页后把手数 */
    if (handles <= 0) return;
    if (handles > self->m_handlesCap || !self->m_handles) {
        int newCap = handles + 4;
        XSplitterHandle** p = (XSplitterHandle**)XRealloc_System(
            self->m_handles, (size_t)newCap * sizeof(XSplitterHandle*));
        if (!p) return;
        self->m_handles = p;
        self->m_handlesCap = newCap;
    }
    at = index < handles ? index : handles - 1;
    for (i = handles - 1; i > at; --i) {
        self->m_handles[i] = self->m_handles[i - 1];
        if (self->m_handles[i]) self->m_handles[i]->m_index = (int16_t)i;
    }
    {
        /* 把手 setParent 的 CHILD_ADDED 被吞；保存-恢复外层护栏
           （insertWidget 等调用方可能已置位，嵌套不得提前解除）。 */
        int wasBlocked = self->m_blockChildAdd;
        XSplitterHandle* h = NULL;
        self->m_blockChildAdd = 1;
        if (!XClassIsVtableNull(self)) {
            EXSplitter_CreateHandle_t fn = XClassGetVirtualFunc(
                self, EXSplitter_CreateHandle, EXSplitter_CreateHandle_t);
            if (fn) h = fn(self, at);
        }
        if (!h) {
            h = XSplitterHandle_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                          (XGuiOrientation)self->m_orientation,
                                          self, 0);
            if (h) h->m_index = (int16_t)at;
        }
        self->m_blockChildAdd = wasBlocked;
        self->m_handles[at] = h;
    }
}

/** @brief 页摘除槽：m_pages 摘除 + 分隔点把手摘除（deleteLater，定式
 *  XTableWidget.c:206）+ 后移槽回写 m_index。 */
static void xsp_removeSlot(XSplitter* self, int index)
{
    int i;
    int oldHandles;
    int newHandles;
    int removeAt;
    XSplitterHandle* h;
    if (!self || index < 0 || index >= self->m_pagesCount) return;
    oldHandles = self->m_pagesCount > 0 ? self->m_pagesCount - 1 : 0;
    for (i = index; i < self->m_pagesCount - 1; ++i)
        self->m_pages[i] = self->m_pages[i + 1];
    self->m_pagesCount--;
    newHandles = xsp_handleCountOf(self);
    if (oldHandles <= newHandles) return; /* 无把手可摘（防御） */
    if (!self->m_handles) return;
    removeAt = index < oldHandles - 1 ? index : oldHandles - 1;
    h = self->m_handles[removeAt];
    for (i = removeAt; i < newHandles; ++i) {
        self->m_handles[i] = self->m_handles[i + 1];
        if (self->m_handles[i]) self->m_handles[i]->m_index = (int16_t)i;
    }
    if (h) {
        XWidget_setParent((XWidget*)h, NULL, 0);
        XObject_deleteLater((XObject*)h);
    }
}

/** @brief 页移位槽（换边/换序）：仅平移 m_pages——把手数与分隔点号
 *  不变，把手与邻页关系随页序自然更新（修 XVector_move 不平移并行
 *  数组的错位隐患：权威序表自身即真源）。 */
static void xsp_moveSlot(XSplitter* self, int cur, int index)
{
    XWidget* w;
    int i;
    if (!self || cur < 0 || cur >= self->m_pagesCount || index < 0 ||
        index >= self->m_pagesCount || cur == index)
        return;
    w = self->m_pages[cur];
    if (cur < index) {
        for (i = cur; i < index; ++i) self->m_pages[i] = self->m_pages[i + 1];
    } else {
        for (i = cur; i > index; --i) self->m_pages[i] = self->m_pages[i - 1];
    }
    self->m_pages[index] = w;
}

/* 槽位函数的前置声明见事件处理节（VX_splitter_event 先用后定义）。 */

/* ==================== 生命周期 ==================== */

/** @brief 刷新尺寸缓存：直调本类 sizeHint/minimumSizeHint 虚槽业务
 *         （VXSplitter_sizeHint/VXSplitter_minimumSizeHint，前置声明见
 *         class_init 前；[统一口径 2026-11-02] 原先本函数另有一套实现，
 *         可见性判据用 XWidget_isVisible，与公开版（XWidget_isHidden ||
 *         折叠）结果不一致 → 同一控件两套首选尺寸。Qt 只有一套
 *         （QSplitter::sizeHint），此处对齐。注意 sizeHint 与
 *         minimumSizeHint 的**把手宽口径不同**：前者不加（Qt
 *         qsplitter.cpp:1490-1507），后者加（:1532-1536）。 */
static void xsplitter_updateSizeHint(XSplitter* self)
{
    XSize hint;
    if (!self) return;
    hint = VXSplitter_sizeHint((const XWidget*)self);
    XWidget_setSizeHint((XWidget*)self, &hint);
    hint = VXSplitter_minimumSizeHint((const XWidget*)self);
    XWidget_setMinimumSizeHint((XWidget*)self, &hint);
}

void XSplitter_init(XSplitter* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XFrame_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XSplitter);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_orientation = 1;   /* 水平（对标 Qt 默认 Horizontal）。 */
    /* 对标 Qt QSplitterPrivate 的缺省 `handleWidth = -1` 哨兵：
     * handleWidth() 现场回落样式 PM_SplitterWidth（qsplitter.cpp:
     * 1614-1624），Fusion/Windows=4、QCommonStyle=0；X 缺省样式为
     * XCommonStyle，xsp_handleWidthEff 对 <=0 的样式度量按 Qt 实际
     * 平台风格的 4 兜底（见该函数注释）。此前固定 5 是「哨兵回落会得
     * 0」的临时绕行，getter 永远读不到样式。
     * 必须先落哨兵再算 sizeHint/minimumSizeHint：后者含把手宽
     * （qsplitter.cpp:1532-1536），XMemset 的 0 会被当成显式 0 宽。 */
    self->m_handleWidth = -1;
    xsplitter_updateSizeHint(self);
    self->m_childrenCollapsible = true;
    self->m_opaqueResize = true;
    self->m_opaqueResizeSet = 0;
    /* [Qt 对齐 2026-10-18] 缺省 sizePolicy=双向 Expanding（对标 QSplitter
       构造 setSizePolicy(Expanding, Expanding)）：引入 sizeHint/
       minimumSizeHint 后若保持缺省 Preferred，盒式布局按 hint 落尺寸、
       余量留白——放大/最大化后中段不跟随（品牌/状态跟到满宽、分割条
       与页停在旧尺寸，10-18 真机实证）。 */
    XWidget_setSizePolicy((XWidget*)self,
                          XWidgetSizePolicy_Expanding,
                          XWidgetSizePolicy_Expanding);
}

void XSplitter_init_2(XSplitter* self, XGuiOrientation orientation,
                      XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XSplitter_init(self, parent, flags);
    self->m_orientation = (uint8_t)(int)orientation;
}

XSplitter* XSplitter_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags)
{
    XSplitter* self = (XSplitter*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XSplitter_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

XSplitter* XSplitter_create_ex_2(XMemoryType memory, XGuiOrientation orientation,
                                 XWidget* parent, XWidgetFlags flags)
{
    XSplitter* self = (XSplitter*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XSplitter_init_2(self, orientation, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 页面管理 ==================== */

void XSplitter_addWidget(XSplitter* self, XWidget* widget)
{
    if (!self || !widget) return;
    /* addWidget=insertWidget(count)（qsplitter.cpp:1079-1081 同式）。 */
    XSplitter_insertWidget(self, xsp_childCount(self), widget);
}

void XSplitter_insertWidget(XSplitter* self, int index, XWidget* widget)
{
    int cur;
    if (!self || !widget) return;
    /* [护栏] insertWidget_helper（Qt :809）：childEvent 增删被吞，槽位
       操作在护栏内单点完成。 */
    self->m_blockChildAdd = 1;
    XWidget_setParent(widget, (XWidget*)self, 0);
    /* [Qt 对齐 show 语义] shouldShowWidget（qsplitter.cpp:709-713,810）：
       仅当页未被**显式**隐藏才 show。[构造位甄别 2026-11-05] 本库 init
       对顶层构造置 Hidden 构造位（XWidget.c「顶层=Hidden」），栈上
       构造后经 setParent 收页的动态 UI 常态下 isHidden()==true 但从未
       显式 hide——以 m_explicitShow 甄别（对标 Qt WA_WState_Explicit
       ShowHide / isExplicitlyHidden qwidget_p.h:388：该位仅 setVisible
       显式调用置位，构造 Hidden 位不算显式隐藏）：explicitShow==0 即
       从未显式 show/hide，照常 show 并入均分布局。显式 hide 过的页
       （explicitShow==1 且 Hidden==1）仍跳过，与 Qt 同。 */
    if (!XWidget_isHidden(widget) || !widget->m_explicitShow)
        XWidget_setVisible(widget, true);
    cur = xsp_pageIndexOf(self, widget);
    if (cur < 0) {
        xsp_insertSlot(self, self->m_pagesCount, widget); /* 追加尾 */
        cur = self->m_pagesCount - 1;
    }
    if (index < 0 || index > self->m_pagesCount - 1)
        index = self->m_pagesCount - 1;
    if (cur != index)
        xsp_moveSlot(self, cur, index);
    self->m_blockChildAdd = 0;
    xsp_layout(self);
}

XWidget* XSplitter_widget(const XSplitter* self, int index)
{
    return xsp_childAt(self, index);
}

int XSplitter_count(const XSplitter* self)
{
    return xsp_childCount(self);
}

int XSplitter_indexOf(const XSplitter* self, const XWidget* widget)
{
    int i;
    int handles;
    if (!self || !widget) return -1;
    for (i = 0; i < self->m_pagesCount; ++i) {
        if (self->m_pages && self->m_pages[i] == widget) return i;
    }
    /* [对齐] 扩把手匹配（qsplitter.cpp:1183-1186）：命中把手 i 返回
       分隔点 i。 */
    handles = xsp_handleCountOf(self);
    for (i = 0; i < handles; ++i) {
        if (self->m_handles && (const XWidget*)self->m_handles[i] == widget)
            return i;
    }
    return -1;
}

XWidget* XSplitter_replaceWidget(XSplitter* self, int index, XWidget* widget)
{
    XWidget* current;
    XRect geom;
    bool wasVisible;
    if (!self || !widget) return NULL;
    /* [Qt 对齐] 越界告警（qsplitter.cpp:1127-1149 qWarning 分支）。 */
    if (index < 0 || index >= xsp_childCount(self)) {
        XPrintf("[XSplitter] replaceWidget: index %d out of range\n", index);
        return NULL;
    }
    current = xsp_childAt(self, index);
    if (!current || current == widget) return NULL;
    /* Qt 护栏：新控件已是本分割器子页（兄弟）时不替换。 */
    if (xsp_pageIndexOf(self, widget) >= 0) {
        XPrintf("[XSplitter] replaceWidget: widget is already a child\n");
        return NULL;
    }
    /* [护栏序 2026-10-18] 护栏→读 geom/wasHidden→先换 m_pages[i]→
       current 摘父（CHILD_REMOVED 到达时查无→把手存活）→新页挂父
       （CHILD_ADDED 被护栏吞）→解除→重排（qsplitter.cpp:1149）。 */
    self->m_blockChildAdd = 1;
    geom = XWidget_geometry(current);
    /* 以 isHidden（显式显隐位）继承可见性（headless 不随父链波动）。 */
    wasVisible = !XWidget_isHidden(current);
    self->m_pages[index] = widget;
    XWidget_setParent(current, NULL, 0);
    XWidget_setParent(widget, (XWidget*)self, 0);
    self->m_blockChildAdd = 0;
    /* 继承被替换控件的几何与可见状态（对标 Qt）。 */
    XWidget_setGeometryRect(widget, &geom);
    XWidget_setVisible(widget, wasVisible);
    /* [Qt 对齐 2026-11-05] 旧控件摘父=交还调用方并隐藏：Qt setParent_sys
     * （qwidget.cpp:11017-11018）对 newparent==NULL 一律置回 Hidden 位，
     * 故 Qt replaceWidget 交还的旧控件 isHidden()==true。本库 setParent
     * 无同款置位，此前靠页的构造 Hidden 位碰巧满足；insertWidget 改按
     * m_explicitShow 甄别构造位后页会被 show，此处显式补齐隐藏。 */
    XWidget_setVisible(current, false);
    xsp_layout(self);
    return current;
}

XSplitterHandle* XSplitter_handle(const XSplitter* self, int index)
{
    if (!self || index < 0) return NULL;
    if (index >= xsp_handleCountOf(self)) return NULL;
    if (!self->m_handles) return NULL;
    /* 把手为真实子部件：矩形经 XWidget_geometry(把手) 读回（=页 index
       几何之后的把手宽条带，布局直配，见 xsp_placeHandles）。 */
    return self->m_handles[index];
}

bool XSplitter_getRange(const XSplitter* self, int index, int* min, int* max)
{
    int count;
    int nearMin;
    int nearMax;
    if (!self) return false;
    count = xsp_childCount(self);
    if (index < 0 || count < 2 || index >= count - 1) return false;
    xsp_rangeEx(self, index, &nearMin, &nearMax, NULL, NULL);
    if (min) *min = nearMin;
    if (max) *max = nearMax;
    return true;
}

/* ==================== 属性 ==================== */

void XSplitter_setOrientation(XSplitter* self, XGuiOrientation orientation)
{
    int orient = (int)orientation;
    int i;
    int handles;
    if (!self || self->m_orientation == orient) return;
    self->m_orientation = (uint8_t)orient;
    /* 遍历把手传播（qsplitter.cpp:987-990）：方向光标/自绘横竖随之切换。 */
    handles = xsp_handleCountOf(self);
    for (i = 0; i < handles; ++i) {
        if (self->m_handles && self->m_handles[i])
            XSplitterHandle_setOrientation(self->m_handles[i], orientation);
    }
    xsp_layout(self);
}

XGuiOrientation XSplitter_orientation(const XSplitter* self)
{
    if (!self) return XGuiOrientation_Horizontal;
    return (XGuiOrientation)self->m_orientation;
}

void XSplitter_setChildrenCollapsible(XSplitter* self, bool collapsible)
{
    if (!self) return;
    self->m_childrenCollapsible = collapsible;
}

bool XSplitter_childrenCollapsible(const XSplitter* self)
{
    return self ? self->m_childrenCollapsible : false;
}

void XSplitter_setCollapsible(XSplitter* self, int index, bool collapsible)
{
    if (!self) return;
    /* [Qt 对齐] 越界告警+早退（qsplitter.cpp:1040-1043）。 */
    if (index < 0 || index >= xsp_childCount(self)) {
        XPrintf("[XSplitter] setCollapsible: index %d out of range\n",
                index);
        return;
    }
    xsp_ensureCollapsibleCap(self, index + 1);
    if (!self->m_collapsible || index >= self->m_collapsibleCap) return;
    self->m_collapsible[index] = collapsible ? 1 : 0;
}

bool XSplitter_isCollapsible(const XSplitter* self, int index)
{
    if (!self || index < 0) return false;
    if (!self->m_collapsible || index >= self->m_collapsibleCap)
        return self->m_childrenCollapsible;
    if (self->m_collapsible[index] < 0)
        return self->m_childrenCollapsible;
    return self->m_collapsible[index] != 0;
}

void XSplitter_setOpaqueResize(XSplitter* self, bool opaque)
{
    if (!self) return;
    self->m_opaqueResize = opaque;
    self->m_opaqueResizeSet = 1; /* 此后 getter 不再回落样式（:1472-1484）。 */
}

bool XSplitter_opaqueResize(const XSplitter* self)
{
    if (!self) return false;
    if (self->m_opaqueResizeSet) return self->m_opaqueResize != 0;
#if XSTYLE_ON
    {
        XStyle* style = XWidget_style((const XWidget*)self);
        if (style)
            return XStyle_styleHint_base(style, XStyleSH_Splitter_OpaqueResize,
                                         NULL, NULL) != 0;
    }
#endif /* XSTYLE_ON */
    return true;
}

int XSplitter_handleWidth(const XSplitter* self)
{
    if (!self) return 0;
    if (self->m_handleWidth >= 0) return self->m_handleWidth;
    return xsp_handleWidthEff(self);
}

void XSplitter_setHandleWidth(XSplitter* self, int width)
{
    if (!self || width < -1) return;
    self->m_handleWidth = (int16_t)width;
    xsp_layout(self);
}

void XSplitter_setStretchFactor(XSplitter* self, int index, int stretch)
{
    XWidget* page;
    XWidgetSizePolicy policy;
    if (!self) return;
    /* 越界索引早退（qsplitter.cpp:1749-1753 `if (index <= -1 || index >=
     * d->list.size()) return;`）。 */
    if (index < 0 || index >= xsp_childCount(self)) return;
    if (stretch < 0) stretch = 0; /* QSizePolicy 的 stretch 为无符号存储，
                                     qGeomCalc 对负值按 0 处理。 */
    /* 对标 Qt 6.8 `QSplitter::setStretchFactor`（qsplitter.cpp:
     * 1751-1762 原文）：
     *   QSizePolicy sp = widget->sizePolicy();
     *   sp.setHorizontalStretch(stretch);
     *   sp.setVerticalStretch(stretch);
     *   widget->setSizePolicy(sp);
     * 即 stretch 因子落在**子控件自己的 QSizePolicy** 上（横竖都写，
     * 与分割器方向无关；本机 Qt 实测水平/垂直 splitter 均 h=v=stretch）。
     * 此前只存 m_stretch 逐页数组，XWidget_sizePolicy(child) 读不到，
     * 任何按子件 sizePolicy 排布的容器（盒式布局/嵌套 splitter）看到
     * 的仍是旧值。m_stretch 保留作本分割器几何解算的加速副本。 */
    page = xsp_childAt(self, index);
    if (page) {
        policy = XWidget_sizePolicy(page);
        XWidgetSizePolicy_setHorizontalStretch(&policy, stretch);
        XWidgetSizePolicy_setVerticalStretch(&policy, stretch);
        XWidget_setSizePolicyFull(page, &policy);
    }
    xsp_setStretchAt(self, index, stretch);
    xsp_layout(self);
}

void XSplitter_refresh(XSplitter* self)
{
    xsp_layout(self);
}

/* ==================== 尺寸提示（qsplitter.cpp:1490-1541 逐式） ==================== */

/** @brief SizeHint 基类默认实现（`VX*` 槽体，注册虚表默认槽）。按
 *         《api命名风格》约束：业务逻辑只放 `VX*` 槽体；对外唯一入口
 *         是分派 `XWidget_sizeHint_base`（头文件别名
 *         `XSplitter_sizeHint_base`）；子类槽内回落父类实现用
 *         `XClass_Parent(XWidget, EXWidget_SizeHint, ...)`。 */
static XSize VXSplitter_sizeHint(const XWidget* self)
{
    XSize out;
    int len = 0;
    int trans = 0;
    int count;
    int i;
    const XSplitter* sp = (const XSplitter*)self;
    if (!sp) {
        XSize_init(&out, 0, 0);
        return out;
    }
    /* 对标 Qt 6.8 `QSplitter::sizeHint()`（qsplitter.cpp:1490-1507）：
     * 逐页取**有效**sizeHint，主轴求和、横向取最大；**不加把手宽**
     * （Qt 原文只在 minimumSizeHint 里加 `s->handle->sizeHint()`，
     * qsplitter.cpp:1532-1536 与 sizeHint 的对照）。
     * Qt 6.8.0 + Fusion 实测：两页 QLabel（hint 27/30）→ sizeHint=57
     * （=27+30，未加 handleWidth=4）；两页仅设 minimumSize 的空控件 →
     * sizeHint=0x0（无效 hint 不计）。故此前「+ 可见把手宽」的口径
     * 与 Qt 相反，已删去。
     * 「有效」= `s.isValid()`——QSize::isValid() 是**双轴闸**：宽>=0 且
     * 高>=0（qsize.h:127-128），任一轴 <0 整页跳过，主轴、副轴都**不**
     * 并入（qsplitter.cpp:1500-1504 原文：`QSize s = w->sizeHint();
     * if (s.isValid()) { l += d->pick(s); t = qMax(t, d->trans(s)); }`）。
     * 此前 X 只闸主轴（>0）、副轴无条件取 max ⇒ XFrame HLine 页（hint
     * (-1,3)）在水平分割器里 Qt=(0,0)、X=(0,3)，已按 Qt 订正（副轴无效
     * 的页同理整页跳过）。双轴 >=0 与框架 `XSize_isValid`
     * （XGeometry.c:196-199）逐值同语义，直接复用。 */
    count = xsp_childCount(sp);
    for (i = 0; i < count; ++i) {
        XWidget* ch = xsp_childAt(sp, i);
        XSize sh;
        if (!ch || XWidget_isHidden(ch) || xsp_isCollapsed(sp, i)) continue;
        sh = XWidget_sizeHint_base(ch);
        if (!XSize_isValid(&sh)) continue; /* 双轴闸：整页跳过。 */
        if (xsp_horiz(sp)) {
            len += sh.width;
            if (sh.height > trans) trans = sh.height;
        } else {
            len += sh.height;
            if (sh.width > trans) trans = sh.width;
        }
    }
    if (xsp_horiz(sp)) XSize_init(&out, len, trans);
    else XSize_init(&out, trans, len);
    return out;
}

/** @brief MinimumSizeHint 基类默认实现（`VX*` 槽体；命名契约同
 *         VXSplitter_sizeHint）。 */
static XSize VXSplitter_minimumSizeHint(const XWidget* self)
{
    XSize out;
    int len = 0;
    int trans = 0;
    int bands = 0;
    int count;
    int i;
    const XSplitter* sp = (const XSplitter*)self;
    if (!sp) {
        XSize_init(&out, 0, 0);
        return out;
    }
    count = xsp_childCount(sp);
    for (i = 0; i < count; ++i) {
        XWidget* ch = xsp_childAt(sp, i);
        XSize mh;
        if (xsp_bandAfter(sp, i)) ++bands;
        if (!ch || XWidget_isHidden(ch) || xsp_isCollapsed(sp, i)) continue;
        mh = XWidget_minimumSizeHint_base(ch);
        len += xsp_smartMin(sp, i);
        if (xsp_horiz(sp)) {
            if (mh.height > trans) trans = mh.height;
        } else {
            if (mh.width > trans) trans = mh.width;
        }
    }
    len += bands * xsp_handleWidthEff(sp);
    if (xsp_horiz(sp)) XSize_init(&out, len, trans);
    else XSize_init(&out, trans, len);
    return out;
}

/* ==================== 尺寸与状态 ==================== */

void XSplitter_sizes(const XSplitter* self, int* outSizes, int count)
{
    int i;
    int n;
    if (!self || !outSizes || count <= 0) return;
    n = xsp_childCount(self);
    /* 出参契约（qsplitter.cpp:1560-1574）：超页数完全不写。 */
    if (count > n) return;
    for (i = 0; i < count; ++i) {
        XWidget* child = xsp_childAt(self, i);
        if (!child) continue;
        outSizes[i] = xsp_horiz(self) ? XWidget_width(child)
                                      : XWidget_height(child);
    }
}

/* [restoreState 支路] setSizes 的掩码泛化：unsetMask 非空时，置位页走
   「未设定池」——意图清 0、清折叠位，**不参与**钳位/比例回落/折叠重建
   （对应 Qt 存档值 -1=sizer 未物化哨兵 qsplitter_p.h:39；Qt restore 走
   setSizes_helper(list,false)：-1 落 else 分支，`sizer < smartMinSize`
   时被钳到 smartMin（普通控件为 0，qsplitter.cpp:697-699），collapsed
   **保持 false**（折叠判定只对 sizer==0 且 smartMin>0 的分支 :690-693）。
   随后 doResize 的 sizer 即 stretch：全 -1（sumStretch 0）走 expansive
   均分、混合（有正 sizer 页）时 -1 页零尺寸——两种结果由 xsp_layout 的
   zeroShare 规则复刻，本机 Qt 6.8.0 offscreen 探针逐形态实测，见该处
   注释）。XSplitter_setSizes 公开语义不变（传 NULL 全量参与）。 */
static void xsp_applySizesImpl(XSplitter* self, const int* sizes, int count,
                               const unsigned char* unsetMask)
{
    int i;
    int n;
    int rawSum = 0;
    int clampedSum = 0;
    int rawIndexes[64];
    int clampedIndexes[64];
    int rawCount = 0;
    int clampedCount = 0;
    if (!self || !sizes || count <= 0) return;
    n = xsp_childCount(self);
    if (n > 64) n = 64;   /* 探针数组定长上限。 */
    /* sizer=像素意图（setSizes_helper，qsplitter.cpp:676-702）：负值钳 0、
       正值下限钳 smartMin；交 xsp_layout 按意图权重分配。 */
    for (i = 0; i < count && i < n; ++i) {
        if (unsetMask && unsetMask[i]) {
            xsp_setSizesAt(self, i, 0);
            xsp_ensureCollapsedCap(self, i + 1);
            if (self->m_collapsed && i < self->m_collapsedCap)
                self->m_collapsed[i] = 0;
            continue;
        }
        XWidget* child = xsp_childAt(self, i);
        int s = sizes[i];
        int raw = s;
        int minz = 0;
        if (s < 0) s = 0;
        if (child && s > 0) {
            minz = xsp_smartMin(self, i);
            if (minz > 0 && s < minz) s = minz;
        }
        rawSum += raw;
        clampedSum += s;
        xsp_setSizesAt(self, i, s);
        if (minz > 0 && s != raw) clampedIndexes[clampedCount++] = i;
        else rawIndexes[rawCount++] = i;
    }
    /* [空间不足回落] 意图被顶起后总和超可用长度→按调用方原始意图比例
       落位（qlayoutengine.cpp:80-136 取向），常态路径钳位仍生效。 */
    if (clampedCount > 0 && rawSum > 0 && clampedSum > xsp_contentLen(self)) {
        for (i = 0; i < rawCount; ++i)
            xsp_setSizesAt(self, rawIndexes[i], sizes[rawIndexes[i]] > 0
                                               ? sizes[rawIndexes[i]] : 0);
        for (i = 0; i < clampedCount; ++i) {
            int idx = clampedIndexes[i];
            xsp_setSizesAt(self, idx, sizes[idx] > 0 ? sizes[idx] : 0);
        }
    }
    /* [折叠重建] setSizes_helper XGui 版（qsplitter.cpp:690-694 无「可见」
       门）：sizer==0→可折叠 collapsed=1 / 不可折叠钳 smartMin（smartMin=0
       落④未设定池，Qt 留 0，登记偏差）；sizer>0→清 collapsed。
       unsetMask 置位页已在上一步强制「意图 0 + 未折叠」，跳过本步
       （否则意图 0 会被折叠重建重新置折叠位）。 */
    for (i = 0; i < count && i < n; ++i) {
        int s;
        if (unsetMask && unsetMask[i]) continue;
        s = xsp_sizesAt(self, i);
        xsp_ensureCollapsedCap(self, i + 1);
        if (!self->m_collapsed || i >= self->m_collapsedCap) continue;
        if (s == 0) {
            if (XSplitter_isCollapsible(self, i)) {
                self->m_collapsed[i] = 1;
            } else {
                int minz = xsp_smartMin(self, i);
                if (minz > 0) xsp_setSizesAt(self, i, minz);
            }
        } else {
            self->m_collapsed[i] = 0;
        }
    }
    xsp_layout(self);
}

void XSplitter_setSizes(XSplitter* self, const int* sizes, int count)
{
    xsp_applySizesImpl(self, sizes, count, NULL);
}

#if XByteArray_ON

/* ---- QDataStream 编码原语（QDataStream::setVersion(Qt_5_0) 口径）----
 * qint32/quint32 = 4 字节大端（qdatastream.cpp:1209-1223 写 / :845-871
 * 读）；qint8/bool = 1 字节（:1167-1175 / :789-799 / :898-905）。承载走
 * XByteArray 逐字节 push_back_1（写失败=扩容失败，整体失败）。 */

static bool xsp_statePut8(XByteArray* out, uint8_t v)
{
    return XByteArray_push_back_1(out, v);
}

static bool xsp_statePut32(XByteArray* out, int32_t v)
{
    uint32_t u = (uint32_t)v;
    return XByteArray_push_back_1(out, (uint8_t)((u >> 24) & 0xffu)) &&
           XByteArray_push_back_1(out, (uint8_t)((u >> 16) & 0xffu)) &&
           XByteArray_push_back_1(out, (uint8_t)((u >> 8) & 0xffu)) &&
           XByteArray_push_back_1(out, (uint8_t)(u & 0xffu));
}

/** @brief 大端读 qint32（QDataStream operator>>(qint32) 同编码）。 */
static int32_t xsp_stateGet32(const uint8_t* data, size_t pos)
{
    return (int32_t)((((uint32_t)data[pos]) << 24) |
                     (((uint32_t)data[pos + 1]) << 16) |
                     (((uint32_t)data[pos + 2]) << 8) |
                     ((uint32_t)data[pos + 3]));
}

XByteArray* XSplitter_saveState(const XSplitter* self)
{
    XByteArray* out;
    int i;
    int count;
    if (!self) return NULL;
    out = XByteArray_create();
    if (!out) return NULL;
    count = xsp_childCount(self);
    /* 字段序逐项对齐 qsplitter.cpp:1655-1679：magic → version →
       QList<int>（quint32 个数 + 逐项 qint32，qdatastream.h:371-380
       writeArrayBasedContainer + :471-486 writeQSizeType——值 <
       ExtendedSize 时尺寸即单个 quint32）→ childrenCollapsible →
       handleWidth → opaqueResize() → orientation → opaqueResizeSet。 */
    if (!xsp_statePut32(out, (int32_t)XSPLITTER_STATE_MAGIC) ||
        !xsp_statePut32(out, XSPLITTER_STATE_VERSION) ||
        !xsp_statePut32(out, (int32_t)count))
        goto fail;
    for (i = 0; i < count; ++i) {
        /* 逐页落 QSplitterLayoutStruct::sizer 的 X 等价物：
           折叠页=0（拖折叠落位后 storeSizes 得 0，qsplitter.cpp:533-539
           与 xsp_storePageState 同构）；未设定页=-1（Qt sizer 未物化
           哨兵，qsplitter_p.h:39 `QSplitterLayoutStruct() : sizer(-1)`）；
           已设定页=m_sizes 意图值（拖动/setSizes 后与实际几何同步）。
           restore 侧 -1 走「未设定池」（Qt：不折叠；全 -1 均分、混合时
           零尺寸——见 xsp_layout 的 zeroShare 与上游 setSizes_helper
           注释）。 */
        int v = xsp_sizesAt(self, i);
        if (xsp_isCollapsed(self, i))
            v = 0;
        else if (v <= 0)
            v = -1;
        if (!xsp_statePut32(out, (int32_t)v)) goto fail;
    }
    if (!xsp_statePut8(out, XSplitter_childrenCollapsible(self) ? 1u : 0u))
        goto fail;
    /* 把手宽落**存储值**（Qt `stream << qint32(d->handleWidth)`，
       qsplitter.cpp:1673——-1 哨兵原样，非 getter 回落值）。 */
    if (!xsp_statePut32(out, (int32_t)self->m_handleWidth)) goto fail;
    /* opaqueResize 落**生效值**（未显式设置时=样式提示，Qt opaqueResize()
       qsplitter.cpp:1472-1476 同口径）；opaqueResizeSet 区分「显式 set
       过」与「回落样式」（qsplitter.cpp:1675-1677 两字段都落）。 */
    if (!xsp_statePut8(out, XSplitter_opaqueResize(self) ? 1u : 0u) ||
        !xsp_statePut32(out, (int32_t)self->m_orientation) ||
        !xsp_statePut8(out, self->m_opaqueResizeSet ? 1u : 0u))
        goto fail;
    return out;
fail:
    XClassDelete((XClass*)out);
    return NULL;
}

bool XSplitter_restoreState(XSplitter* self, const XByteArray* state)
{
    const uint8_t* data;
    size_t len;
    size_t pos = 0;
    size_t off;
    size_t listBytes;
    size_t tailLen;
    int32_t magic;
    int32_t version;
    int32_t handleWidth;
    int32_t orientation;
    uint32_t savedCount;
    uint8_t childrenCollapsible = 0;
    uint8_t opaque = 0;
    uint8_t opaqueSet = 0;
    int actual;
    int i;
    int* sizes = NULL;
    unsigned char* unsetMask = NULL;
    if (!self || !state) return false;
    /* [告警消解] XByteArray.h:455 constData 为 data 的非 const 别名宏，
       调用点显式转型，容器头不动。 */
    data = (const uint8_t*)XByteArray_data((XByteArray*)state);
    len = XByteArray_size_base((const XContainer*)state);
    if (!data || len < (size_t)XSPLITTER_STATE_HEAD) return false;
    magic = xsp_stateGet32(data, pos);
    pos += 4;
    version = xsp_stateGet32(data, pos);
    pos += 4;
    /* Qt：`if (marker != SplitterMagic || v > version) return false;`
       （qsplitter.cpp:1712-1714）。 */
    if (magic != (int32_t)XSPLITTER_STATE_MAGIC) return false;
    if (version > XSPLITTER_STATE_VERSION) return false;
    savedCount = (uint32_t)xsp_stateGet32(data, pos);
    pos += 4;
    /* QList<int> 尺寸：Qt_5_0（<Qt_6_7）下 writeQSizeType/readQSizeType
       直接取 quint32（qdatastream.h:458-486 无扩展长度分支）。 */
    if (savedCount > 0x3FFFFFFFu) return false; /* 巨型 count 防算术越界 */
    listBytes = (size_t)savedCount * (size_t)XSPLITTER_STATE_PAGE;
    tailLen = (version >= 1) ? (size_t)XSPLITTER_STATE_TAIL_SET
                             : (size_t)XSPLITTER_STATE_TAIL;
    /* 长度校验：列表 + 尾字段必须齐——短包/截断/巨 count 一律 false
       （Qt readArrayBasedContainer 会按 count reserve 巨量内存，qdatastream.h:
       287-313；X 不复刻该弱点。截断流 Qt 因不查 stream 状态仍返回 true，
       qsplitter.cpp:1697-1735——X 按损坏字节契约显式拒绝）。尾部多出的
       字节同 Qt 忽略。 */
    if (listBytes + tailLen > len - pos) return false;
    /* 先纯读后应用：任何字段非法都不得改写控件状态。 */
    actual = xsp_childCount(self);
    if (actual > 0) {
        sizes = (int*)XMalloc_System((size_t)actual * sizeof(int));
        unsetMask =
            (unsigned char*)XMalloc_System((size_t)actual *
                                           sizeof(unsigned char));
        if (!sizes || !unsetMask) {
            if (sizes) XFree_System(sizes);
            if (unsetMask) XFree_System(unsetMask);
            return false;
        }
        for (i = 0; i < actual; ++i) {
            /* Qt 钳位消费（qsplitter.cpp:1715-1716 setSizes_helper(list,
               false)）：页数多于存档的尾部补 value()=0（折叠重建路径）；
               存档值 -1 = sizer 未设定哨兵（qsplitter_p.h:39），落
               「未设定池」（意图清 0 + 不折叠；布局按 Qt 的
               stretch=sizer 规则：有正 sizer 页时该页零尺寸，全 -1 时
               均分——见 xsp_layout 的 zeroShare 注释与探针实测）。 */
            int32_t v = 0;
            if (i < (int)savedCount)
                v = xsp_stateGet32(data,
                                   pos + (size_t)i * XSPLITTER_STATE_PAGE);
            sizes[i] = (int)v;
            unsetMask[i] = (v == -1) ? 1u : 0u;
        }
    }
    off = (size_t)XSPLITTER_STATE_HEAD + listBytes;
    childrenCollapsible = data[off];
    handleWidth = xsp_stateGet32(data, off + 1);
    opaque = data[off + 5];
    orientation = xsp_stateGet32(data, off + 6);
    if (version >= 1)
        opaqueSet = data[off + 10];
    /* 方向只认 1/2（损坏流拒绝；Qt setOrientation 任意值照收——X 收窄，
       与旧存档口径一致）。把手宽 <-1 钳 0（旧存档口径；X setHandleWidth
       对 <-1 静默拒绝，qsplitter.cpp:1626-1630 同款）。 */
    if (orientation != 1 && orientation != 2) {
        if (sizes) XFree_System(sizes);
        if (unsetMask) XFree_System(unsetMask);
        return false;
    }
    if (handleWidth < -1) handleWidth = 0;
    /* 应用（Qt 消费序 qsplitter.cpp:1715-1732：list → cc → hw →
       opaque → orient → set）：
       ① 逐页尺寸（-1 页走未设定池，不折叠；页数多于存档尾部补 0 走
          折叠重建——Qt `sizes.value(j++)` 缺省 0，qsplitter.cpp:684）。 */
    if (actual > 0)
        xsp_applySizesImpl(self, sizes, actual, unsetMask);
    /* ② childrenCollapsible / handleWidth / opaqueResize+set（Qt 直写
       d->opaqueResizeSet 不经 setter，X 用对称 setter 后直写回 set 位，
       存档 set=0 时 getter 继续回落样式提示，qsplitter.cpp:1725-1732
       逐字段同构）。 */
    XSplitter_setChildrenCollapsible(self, childrenCollapsible != 0);
    XSplitter_setHandleWidth(self, (int)handleWidth);
    XSplitter_setOpaqueResize(self, opaque != 0);
    if (version >= 1)
        self->m_opaqueResizeSet = opaqueSet ? 1u : 0u;
    /* ③ 方向最后落（经对称 API：把手传播 + 重排，对标 Qt restoreState
       尾部 setOrientation + d->doResize()）。 */
    XSplitter_setOrientation(self, (XGuiOrientation)orientation);
    if (sizes) XFree_System(sizes);
    if (unsetMask) XFree_System(unsetMask);
    return true;
}
#endif /* XByteArray_ON */

/* ==================== 信号 ==================== */

void* XSplitter_splitterMoved_signal(XSplitter* self, int pos, int index)
{
    (void)self;
    (void)pos;
    (void)index;
    return (void*)(size_t)XSplitter_splitterMoved_signal;
}

void* XSplitter_handleClicked_signal(XSplitter* self, int index,
                                     int doubleClick)
{
    (void)self;
    (void)index;
    (void)doubleClick;
    return (void*)(size_t)XSplitter_handleClicked_signal;
}

#endif /* XWIDGET_ON && XFRAME_ON && XSPLITTER_ON */

#endif /* XGUI_ON */
