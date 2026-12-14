/**
 * @file       XGroupBoxAlignTest.c
 * @brief      XGroupBox × Qt 6.8 QGroupBox 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qgroupbox.h；
 *             - Qt 6.8.3 源码 qgroupbox.cpp：
 *               init（:172-186 align=AlignLeft、flat=false、checkable=false、
 *               内部 checked=true、sizePolicy Preferred/Preferred）、
 *               isChecked（:562-566 = checkable && checked）、
 *               setCheckable（:526-553 可勾选时 setChecked(true) 并取
 *               StrongFocus、updateGeometry）、
 *               setChecked（:606-620 同值/不可勾选早退，变化时同步子控件
 *               并 emit toggled(bool)）、
 *               childEvent（:362-391 新增子控件按 checkable/checked 同步
 *               启用位）、changeEvent（:647-664 仅在「被启用且未勾选」时
 *               禁子控件）、
 *               minimumSizeHint（:456-480 标题宽 + 空格，可勾选时再加
 *               PM_IndicatorWidth + PM_CheckBoxLabelSpacing、高取指示器高
 *               与字高较大者；**空标题也加空格宽**，非 flat 再经样式
 *               sizeFromContents(CT_GroupBox) 加 16，qcommonstyle.cpp:
 *               5016-5019）、setFlat/setAlignment 均 updateGeometry+update；
 *             - 本机 Qt 6.8.0 + Fusion + offscreen 实测：默认 isChecked()
 *               false、setCheckable(true) 后 checked=true 且 toggled 计数 0、
 *               setCheckable(false) **不**发 toggled、再 setCheckable(true)
 *               也不发（底层 checked 仍为 true）；setChecked(false) 后
 *               setCheckable(true) 则真迁移并发 toggled(true)；
 *               setAlignment(Right|VCenter) 后 alignment()==130、
 *               setAlignment(0x00FF) 后 ==255（原样存储）；
 *               标题 \"ABC\" 时 minHint 52x37、可勾选后 72x37（+20 =
 *               指示器 14 + 间距 6）。
 * @note       勾选框绘制走样式 CC_GroupBox → PE_IndicatorCheckBox
 *             （XCommonStyle.c:xcs_drawGroupBox），与 Qt 的
 *             SC_GroupBoxCheckBox 同位；无样式时的两段斜线只是退化回退。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XGROUPBOX_ON

#include "XGroupBox.h"
#include "XWidget.h"
#include "XWidget_Protected.h"
#include "XAlignment.h"
#include "XObject.h"
#include "XObject_Protected.h" /* XObject_event_base（事件注入路径） */
#include "XEvent.h"            /* XMouseEvent/XKeyEvent 构造与键码。 */
#include "XVarList.h"
#include "XString.h"
#include "XClass.h"
#include "XImage.h" /* XWidget_grab 的像素比对（勾选框绘制断言）。 */
#include "XStyle.h" /* XWidget_style（缺省样式恒非 NULL）。 */
#include "XPainter.h" /* XPainter_textWidth：最小尺寸提示按当前字体实测复算。 */
#if XWINDOWEVENT_ON
#include "XWindowEvent.h" /* [局部刷新 2026-11-22] XPaintEvent 注入。 */
#endif

/*
 * Qt 6.8 Qt::Key_Select = 0x01010000（QtCore/qnamespace.h:1016）。XEvent.h
 * 的 XKey 枚举尚未收录该项；按键码以 int 承载，测试按同值注入以锁定
 * ButtonPressKeys 第二项的语义（与 XAbstractButtonAlignTest 同口径）。
 */
#define XGB_KEY_SELECT 0x01010000

/** @brief toggled/clicked 计数。 */
static int g_xgbToggled;
static int g_xgbClicked;

static void xgb_toggledSlot(XObject* receiver, XVarList* args)
{
    XVarList_args_1(args, bool, on);
    (void)receiver;
    (void)on;
    ++g_xgbToggled;
}

static void xgb_clickedSlot(XObject* receiver, XVarList* args)
{
    XVarList_args_1(args, bool, on);
    (void)receiver;
    (void)on;
    ++g_xgbClicked;
}

/** @brief 向控件直发一次鼠标事件（坐标=控件本地坐标）。 */
static void xgb_mouse(XWidget* target, XEventType type, int x, int y,
                      XMouseButton button)
{
    XMouseEvent me;
    XPoint pos;

    if (!target)
        return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, button, 0, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}

/** @brief 向控件直发一次键盘事件（autoRepeat 可控）。 */
static void xgb_key(XWidget* target, XEventType type, int key, bool autoRepeat)
{
    XKeyEvent ke;

    if (!target)
        return;
    XKeyEvent_init(&ke, type, key, 0);
    XKeyEvent_setAutoRepeat(&ke, autoRepeat);
    XObject_event_base((XObject*)target, (XEvent*)&ke);
}

/* ==================== ① 缺省值 / 标题 / 对齐 / 最小尺寸提示 ============ */

XQ_TEST(XGroupBox, defaultsTitleAndMinHint)
{
    XGroupBox* box = XGroupBox_create(NULL, 0);
    XSize hint;
    XSize minEmpty;
    XSize minTitle;

    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, 200, 120);

    /* 缺省值（qgroupbox.cpp:172-186）：无标题、左对齐、非 flat、
     * 不可勾选、isChecked()=false（checkable && checked）。 */
    XQ_EQ_STR(XGroupBox_title(box), "");
    XQ_EQ_I64(XGroupBox_alignment(box), XAlignment_Left);
    XQ_CHECK(!XGroupBox_isFlat(box));
    XQ_CHECK(!XGroupBox_isCheckable(box));
    XQ_CHECK(!XGroupBox_isChecked(box));
    /* QGroupBox 不 override sizeHint（继承 QWidget 空尺寸）。 */
    hint = XWidget_sizeHint_base((XWidget*)box);
    XQ_CHECK(hint.width < 0 && hint.height < 0);

    /* 标题往返 + 最小尺寸提示含标题宽 + 一个空格（qgroupbox.cpp:462-464）。 */
    minEmpty = XWidget_minimumSizeHint_base((XWidget*)box);
    XGroupBox_setTitle(box, "网络设置");
    XQ_EQ_STR(XGroupBox_title(box), "网络设置");
    minTitle = XWidget_minimumSizeHint_base((XWidget*)box);
    XQ_CHECK(minTitle.width > minEmpty.width);
    XQ_EQ_I64(minTitle.height, minEmpty.height);

    /* flat / alignment 往返（setFlat 走 updateGeometry+update）。 */
    XGroupBox_setFlat(box, true);
    XQ_CHECK(XGroupBox_isFlat(box));
    XGroupBox_setFlat(box, false);
    XQ_CHECK(!XGroupBox_isFlat(box));
    XGroupBox_setAlignment(box, XAlignment_HCenter);
    XQ_EQ_I64(XGroupBox_alignment(box), XAlignment_HCenter);
    XGroupBox_setAlignment(box, XAlignment_Right);
    XQ_EQ_I64(XGroupBox_alignment(box), XAlignment_Right);
    /* Qt 原样存参（qgroupbox.cpp:259-264 `d->align = alignment;`）：垂直位
     * 与冲突位都保留，alignment() 原样返回；本机 Qt 6.8 实测
     * setAlignment(Right|VCenter) ⇒ 130、setAlignment(0x00FF) ⇒ 255。 */
    XGroupBox_setAlignment(box, XAlignment_Right | XAlignment_VCenter);
    XQ_EQ_I64(XGroupBox_alignment(box), XAlignment_Right | XAlignment_VCenter);
    XGroupBox_setAlignment(box, 0x00FF);
    XQ_EQ_I64(XGroupBox_alignment(box), 0x00FF);
    XGroupBox_setAlignment(box, XAlignment_Left);

    XClassDelete((XClass*)box);
}

/* ==================== ①b 最小尺寸提示：空标题含空格宽 + 非 flat +16 === */

/**
 * @brief QGroupBox::minimumSizeHint 的「空标题也加空格宽」与「非 flat +16」。
 * @details Qt 6.8 qgroupbox.cpp:456-473：
 *          `int baseWidth = metrics.horizontalAdvance(d->title) +
 *                          metrics.horizontalAdvance(u' ');`
 *          ——空标题 horizontalAdvance(QString()) 为 0，空格项**无条件**
 *          相加；随后 `style()->sizeFromContents(QStyle::CT_GroupBox,
 *          &option, QSize(baseWidth, baseHeight), this)`，QCommonStyle 在
 *          CT_GroupBox 分支对非 flat 加 `QSize(16, 0)`
 *          （qcommonstyle.cpp:5016-5019：
 *          `size += QSize(groupBoxOpt->features.testFlag(
 *                        QStyleOptionFrame::Flat) ? 0 : 16, 0);`）。
 *          旧实现：`if (title && title[0])` 才加标题+空格、从不加 16
 *          -> 空标题少一个空格宽，非 flat 少 16px。
 *          断言按**当前字体实测**（XPainter_textWidth，与实现同一度量源）
 *          精确复算，不硬编码像素。
 */
XQ_TEST(XGroupBox, minimumSizeHintSpaceAndFlatMargin)
{
    XGroupBox* box = XGroupBox_create(NULL, 0);
    XFont font;
    int spaceW;
    int titleW;

    XQ_REQUIRE(box != NULL);
    font = XWidget_font((XWidget*)box);
    spaceW = XPainter_textWidth(&font, " ");
    titleW = XPainter_textWidth(&font, "ABC");
    XQ_CHECK_MSG(spaceW > 0, "空格度量必须为正（实际 %d）", spaceW);

    /* 空标题 / 非 flat：空格宽 + 16（旧实现 0）。 */
    XQ_EQ_I64(XWidget_minimumSizeHint_base((XWidget*)box).width,
              spaceW + 16);

    /* flat：空格宽 + 0（旧实现 0）。 */
    XGroupBox_setFlat(box, true);
    XQ_CHECK(XGroupBox_isFlat(box));
    XQ_EQ_I64(XWidget_minimumSizeHint_base((XWidget*)box).width, spaceW);

    /* 有标题 / flat：标题宽 + 空格宽。 */
    XGroupBox_setTitle(box, "ABC");
    XQ_EQ_I64(XWidget_minimumSizeHint_base((XWidget*)box).width,
              titleW + spaceW);

    /* 有标题 / 非 flat：再 +16（旧实现缺这 16）。 */
    XGroupBox_setFlat(box, false);
    XQ_CHECK(!XGroupBox_isFlat(box));
    XQ_EQ_I64(XWidget_minimumSizeHint_base((XWidget*)box).width,
              titleW + spaceW + 16);

    /* 可勾选：再 + 指示器 12 + 间距 4（既有用例同口径）。 */
    XGroupBox_setCheckable(box, true);
    XQ_EQ_I64(XWidget_minimumSizeHint_base((XWidget*)box).width,
              titleW + spaceW + 16 + 16);

    /* 清空标题回空串：空格宽 + 非 flat 16 + 可勾选 16（标题宽项消失，
     * 其余项保留）。 */
    XGroupBox_setTitle(box, "");
    XQ_EQ_I64(XWidget_minimumSizeHint_base((XWidget*)box).width,
              spaceW + 16 + 16);

    XClassDeinit((XClass*)&font);
    XClassDelete((XClass*)box);
}

/* ==================== ② 可勾选：勾选态 ↔ 子控件启用 + 指示器入最小尺寸 == */

XQ_TEST(XGroupBox, checkableChildrenAndIndicator)
{
    XGroupBox* box = XGroupBox_create(NULL, 0);
    XWidget* child = XWidget_create(NULL, 0);
    XWidget* child2;
    XSize minPlain;
    XSize minCheckable;
    XWidgetFocusPolicy policy;

    XQ_REQUIRE(box != NULL);
    XQ_REQUIRE(child != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, 200, 120);
    XGroupBox_setTitle(box, "设备组");
    minPlain = XWidget_minimumSizeHint_base((XWidget*)box);

    g_xgbToggled = 0;
    g_xgbClicked = 0;
    XObject_connect((XObject*)box,
                      (size_t)XGroupBox_toggled_signal(NULL, false),
                      (XObject*)box, xgb_toggledSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)box,
                      (size_t)XGroupBox_clicked_signal(NULL, false),
                      (XObject*)box, xgb_clickedSlot,
                      XConnectionType_Direct);

    /* 开启可勾选：立即勾选（qgroupbox.cpp:533-535 `setChecked(true)`）、
     * 取 StrongFocus、最小尺寸加指示器宽与间距。
     * 信号口径（gap #179）：Qt 内部 checked 初值即 true（:178），
     * setChecked(true) 同值早退 ⇒ **不发** toggled；本机 Qt 6.8 实测
     * toggled 计数 0。 */
    XGroupBox_setCheckable(box, true);
    XQ_CHECK(XGroupBox_isCheckable(box));
    XQ_CHECK(XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 0);
    policy = XWidget_focusPolicy((XWidget*)box);
    XQ_CHECK((policy & XWidgetFocusPolicy_StrongFocus) != 0);
    minCheckable = XWidget_minimumSizeHint_base((XWidget*)box);
    XQ_EQ_I64(minCheckable.width - minPlain.width, 16); /* 12 框 + 4 间距 */
    XQ_CHECK(minCheckable.height >= minPlain.height);

    /* 新子控件在「已勾选」态加入 ⇒ 立即可用（qgroupbox.cpp:362-391）。 */
    XWidget_setParent(child, (XWidget*)box, 0);
    XQ_CHECK(XWidget_isEnabled(child));

    /* 取消勾选：子控件禁用 + 发 toggled(false)；重复设置同值不再发。 */
    XGroupBox_setChecked(box, false);
    XQ_CHECK(!XGroupBox_isChecked(box));
    XQ_CHECK(!XWidget_isEnabled(child));
    XQ_EQ_I64(g_xgbToggled, 1);
    XGroupBox_setChecked(box, false);
    XQ_EQ_I64(g_xgbToggled, 1);
    /* 程序化 setChecked 不发 clicked（Qt 文档：clicked 只由交互触发）。 */
    XQ_EQ_I64(g_xgbClicked, 0);

    /* 重新勾选：恢复子控件可用（并发 toggled(true)）。 */
    XGroupBox_setChecked(box, true);
    XQ_CHECK(XWidget_isEnabled(child));
    XQ_EQ_I64(g_xgbToggled, 2);

    /* setCheckable(false)：只恢复子控件可用、**不发** toggled，且底层
     * checked 位保留（gap #180；qgroupbox.cpp:541-548）。 */
    XGroupBox_setCheckable(box, false);
    XQ_CHECK(!XGroupBox_isCheckable(box));
    XQ_CHECK(!XGroupBox_isChecked(box)); /* checkable && checked */
    XQ_EQ_I64(g_xgbToggled, 2);
    XQ_CHECK(XWidget_isEnabled(child));
    /* 再开可勾选：底层 checked 仍为 true ⇒ setChecked(true) 同值早退，
     * 仍不发 toggled（本机 Qt 6.8 实测同）。 */
    XGroupBox_setCheckable(box, true);
    XQ_CHECK(XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 2);
    /* 用户先取消勾选、再重复 setCheckable(true)：真迁移并发 toggled(true)
     * （Qt 的 setCheckable(true) 无条件走 setChecked(true)）。 */
    XGroupBox_setChecked(box, false);
    XQ_EQ_I64(g_xgbToggled, 3);
    XGroupBox_setCheckable(box, true); /* 已可勾选 + 未勾选 */
    XQ_CHECK(XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 4);

    /* 已勾选态下新加入的子控件即便此前被禁用也应被恢复
     * （childEvent 的 `if (d->checked) w->setEnabled(true)` 分支）。 */
    child2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(child2 != NULL);
    XWidget_setEnabled(child2, false);
    XWidget_setParent(child2, (XWidget*)box, 0);
    XQ_CHECK(XWidget_isEnabled(child2));

    XClassDelete((XClass*)box); /* child/child2 随容器级联释放。 */
}

/* ==================== ③ 勾选框走样式原语（gap #182） ==================== */

XQ_TEST(XGroupBox, indicatorDrawnThroughStyle)
{
    XGroupBox* box = XGroupBox_create(NULL, 0);
    XImage* checkedShot;
    XImage* uncheckedShot;
    int diff = 0;
    int x;
    int y;

    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, 200, 120);
    XGroupBox_setTitle(box, "组");
    /* 缺省样式恒非 NULL（XWidget_style 回落 XStyle_defaultStyle）⇒
     * XGroupBox_drawControl 走 CC_GroupBox 分支，样式内用
     * PE_IndicatorCheckBox 绘制勾选框——与 Qt 的 SC_GroupBoxCheckBox
     * 同位（无样式时的两段斜线只是死回退）。 */
    XQ_CHECK_PTR((void*)XWidget_style((const XWidget*)box));

    XGroupBox_setCheckable(box, true); /* 勾选态 */
    checkedShot = XWidget_grab((XWidget*)box);
    XQ_REQUIRE(checkedShot != NULL);
    XGroupBox_setChecked(box, false); /* 未勾选态 */
    uncheckedShot = XWidget_grab((XWidget*)box);
    XQ_REQUIRE(uncheckedShot != NULL);

    /* 勾选态与未勾选态两幅图必须有像素差：勾选标记由绘制路径产生。
     * 全图扫描（不写死勾选框坐标，标题行高/样式度量变化后仍成立）。 */
    for (y = 0; y < 120; ++y) {
        for (x = 0; x < 200; ++x) {
            if (XImage_pixel(checkedShot, x, y) !=
                XImage_pixel(uncheckedShot, x, y))
                ++diff;
        }
    }
    XQ_CHECK_MSG(diff > 0, "勾选标记必须由绘制路径产生（差异像素 %d）", diff);

    XClassDelete((XClass*)checkedShot);
    XClassDelete((XClass*)uncheckedShot);
    XClassDelete((XClass*)box);
}

/* ==================== ④ 空标题 + 可勾选：勾选框仍可点（P0-78） ========== */

XQ_TEST(XGroupBox, emptyTitleStillClickable)
{
    XGroupBox* box = XGroupBox_create(NULL, 0);
    XRect contents;

    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 80);
    XQ_EQ_STR(XGroupBox_title(box), "");
    XGroupBox_setCheckable(box, true);
    XQ_CHECK(XGroupBox_isChecked(box));

    /* 空标题但可勾选 ⇒ 标题带仍存在（勾选框画在带内）。Qt
     * QCommonStyle::subControlRect 的 CC_GroupBox 用
     * `if (text.size() || hasCheckBox) topHeight = ...` 保底，内容区随
     * 之下移；旧实现 titleHeight 只按文本判 ⇒ 勾选框被画到 y 负半轴、
     * 命中区也判不出来。P2-43：内容矩形走 XWidget_contentsRect
     * （setCheckable 真变化按 Qt calculateFrame 重写内容边距）。 */
    contents = XWidget_contentsRect(box);
    XQ_CHECK_MSG(contents.y > 1,
                 "空标题可勾选分组框必须保留标题带（contents.y=%d）",
                 contents.y);

    g_xgbToggled = 0;
    g_xgbClicked = 0;
    XObject_connect((XObject*)box,
                      (size_t)XGroupBox_toggled_signal(NULL, false),
                      (XObject*)box, xgb_toggledSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)box,
                      (size_t)XGroupBox_clicked_signal(NULL, false),
                      (XObject*)box, xgb_clickedSlot,
                      XConnectionType_Direct);

    /* 指示器矩形（x 6..18、y 3..15）内按下→释放：切换勾选 + clicked。
     * 旧实现 `!xgroupbox_titleText(self)[0] ⇒ false` ⇒ 空标题压根点不动。 */
    xgb_mouse((XWidget*)box, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 5,
              XMouseButton_LeftButton);
    XQ_EQ_I64(g_xgbToggled, 0);
    XQ_EQ_I64(g_xgbClicked, 0);
    xgb_mouse((XWidget*)box, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 5,
              XMouseButton_LeftButton);
    XQ_CHECK(!XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 1);
    XQ_EQ_I64(g_xgbClicked, 1);

    /* 再点一次切回勾选。 */
    xgb_mouse((XWidget*)box, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 5,
              XMouseButton_LeftButton);
    xgb_mouse((XWidget*)box, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 5,
              XMouseButton_LeftButton);
    XQ_CHECK(XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 2);
    XQ_EQ_I64(g_xgbClicked, 2);

    /* 空标题没有文本矩形 ⇒ 指示器以外的标题带不切换（对标 Qt：空文本时
     * SC_GroupBoxLabel 只有 1 个空格宽，只有勾选框能点）。 */
    xgb_mouse((XWidget*)box, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 120, 5,
              XMouseButton_LeftButton);
    xgb_mouse((XWidget*)box, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 120, 5,
              XMouseButton_LeftButton);
    XQ_CHECK(XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 2);
    XQ_EQ_I64(g_xgbClicked, 2);

    XClassDelete((XClass*)box);
}

/* ==================== ⑤ 键盘激活：Space/Select 切换勾选（P0-79） ======== */

#if XABSTRACTBUTTON_ON /* 按压键集合由 XAbstractButton 提供（按钮族裁剪则无） */
XQ_TEST(XGroupBox, keyboardPressKeyTogglesCheckable)
{
    XGroupBox* box = XGroupBox_create(NULL, 0);

    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 80);
    XGroupBox_setTitle(box, "组");
    XGroupBox_setCheckable(box, true);
    XQ_CHECK(XGroupBox_isChecked(box));
    /* 可勾选后取 StrongFocus（qgroupbox.cpp:536）——键盘路径的前提。 */
    XQ_CHECK((XWidget_focusPolicy((XWidget*)box) &
              XWidgetFocusPolicy_StrongFocus) != 0);

    g_xgbToggled = 0;
    g_xgbClicked = 0;
    XObject_connect((XObject*)box,
                      (size_t)XGroupBox_toggled_signal(NULL, false),
                      (XObject*)box, xgb_toggledSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)box,
                      (size_t)XGroupBox_clicked_signal(NULL, false),
                      (XObject*)box, xgb_clickedSlot,
                      XConnectionType_Direct);

    /* Space 按下：只进入按下态，不切换不发信号
     * （qgroupbox.cpp:327-339 的 KeyPress 分支只 update 勾选框矩形）。 */
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_PRESS, XKey_Space, false);
    XQ_EQ_I64(g_xgbToggled, 0);
    XQ_EQ_I64(g_xgbClicked, 0);
    XQ_CHECK(XGroupBox_isChecked(box));
    /* Space 释放：切换 + clicked（qgroupbox.cpp:340-355）。 */
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_RELEASE, XKey_Space, false);
    XQ_CHECK(!XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 1);
    XQ_EQ_I64(g_xgbClicked, 1);

    /* Key_Select（ButtonPressKeys 第二项）同权：同一路径再切回勾选。 */
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_PRESS, XGB_KEY_SELECT, false);
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_RELEASE, XGB_KEY_SELECT, false);
    XQ_CHECK(XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 2);
    XQ_EQ_I64(g_xgbClicked, 2);

    /* 自动重复的按压键不进入按下态（Qt `!k->isAutoRepeat()`）⇒ 其释放
     * 不切换。 */
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_PRESS, XKey_Space, true);
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_RELEASE, XKey_Space, true);
    XQ_CHECK(XGroupBox_isChecked(box));
    XQ_EQ_I64(g_xgbToggled, 2);
    XQ_EQ_I64(g_xgbClicked, 2);

    /* 非按压键（Return）不切换。 */
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_PRESS, XKey_Return, false);
    xgb_key((XWidget*)box, XEVENT_TYPE_KEY_RELEASE, XKey_Return, false);
    XQ_EQ_I64(g_xgbToggled, 2);
    XQ_EQ_I64(g_xgbClicked, 2);

    XClassDelete((XClass*)box);
}
#endif /* XABSTRACTBUTTON_ON */

/* ==================== 展示型 setter 同值早退（2026-11-22） ============ */

/**
 * @brief setTitle 同值早退（qgroupbox.cpp:190-194 `if (d->title == title)
 *        return;`）。
 * @details 旧实现同值也重算 calculateFrame/尺寸提示、updateGeometry 并整
 *          控件标脏；推送每拍回填标题时形成脏区/布局风暴。断言：同值不
 *          标脏，变值仍走完整失效（标题文本、尺寸提示、脏区三处）。
 */
XQ_TEST(XGroupBox, setTitleSameValueNoDirty)
{
    XGroupBox* box = XGroupBox_create(NULL, 0);
    XSize hintShort;
    XSize hintLong;

    XQ_REQUIRE(box != NULL);
    XWidget_resize(box, 200, 120);
    XWidget_show(box);

    XGroupBox_setTitle(box, "标题");
    XQ_EQ_STR(XGroupBox_title(box), "标题");
    hintShort = XWidget_minimumSizeHint_base((XWidget*)box);

    /* 同值：不得标脏、不得改最小尺寸提示。 */
    XRegion_clear(&box->m_base.m_dirty);
    XGroupBox_setTitle(box, "标题");
    XQ_CHECK_MSG(XRegion_isEmpty(&box->m_base.m_dirty),
                 "同值 setTitle 不得标脏（Qt calculateFrame 也不重跑）");
    XQ_EQ_I64((long long)XWidget_minimumSizeHint_base((XWidget*)box).width,
              (long long)hintShort.width);

    /* 变值：完整失效仍保留（文本、最小尺寸提示、脏区）。 */
    XGroupBox_setTitle(box, "更长的标题文本");
    XQ_EQ_STR(XGroupBox_title(box), "更长的标题文本");
    XQ_CHECK_MSG(!XRegion_isEmpty(&box->m_base.m_dirty),
                 "标题变化必须标脏");
    {
        /* [局部刷新 2026-11-22] 标题带高度不变时标脏收窄到「标题带 ∪
         * 文本实测墨迹」（约顶部 18~24px），不再整控件 200×120。 */
        XRect dirtyRect;
        XRegion_boundingRect(&box->m_base.m_dirty, &dirtyRect);
        XQ_CHECK_MSG(dirtyRect.y + dirtyRect.height <= 24,
                     "标题变化只应标脏标题带（y=%d h=%d bottom=%d）",
                     dirtyRect.y, dirtyRect.height,
                     dirtyRect.y + dirtyRect.height);
        XQ_EQ_I64(dirtyRect.width, 200);
    }
    hintLong = XWidget_minimumSizeHint_base((XWidget*)box);
    XQ_CHECK_MSG(hintLong.width > hintShort.width,
                 "标题变长后 minimumSizeHint 必须重算（旧 %d，新 %d）",
                 hintShort.width, hintLong.width);

    /* NULL 与空串等价；清空后再次传 NULL 应同值早退。 */
    XGroupBox_setTitle(box, NULL);
    XQ_EQ_STR(XGroupBox_title(box), "");
    XRegion_clear(&box->m_base.m_dirty);
    XGroupBox_setTitle(box, "");
    XQ_CHECK_MSG(XRegion_isEmpty(&box->m_base.m_dirty),
                 "空标题重复设置不得标脏（NULL 归一为空串后比较）");

    XClassDelete((XClass*)box);
}

/* ==================== 局部刷新：PAINT 矩形消费 ==================== */

#if XWINDOWEVENT_ON && XPAINTER_CLIP_ON

/** @brief 把分组框的一帧画到调用方画布（dirty=NULL 表示整控件）。
 *  @details 与 XTreeWidgetAlignTest.c / XScrollBarAlignTest.c 的
 *           `*_testPaintInto` 同式：把画布挂成本控件的离屏重定向目标后
 *           直派 paintEvent，PAINT 事件携带指定脏区（生产路径是单矩形
 *           脏区）。 */
static void xgb_testPaintInto(XGroupBox* box, XImage* image,
                              const XRect* dirty)
{
    XWidget* w = (XWidget*)box;
    XImage* savedTarget;
    XPoint savedOrigin;
    XRect full;
    XRegion region;
    XPaintEvent pe;
    if (!box || !image) return;
    XRect_init(&full, 0, 0, XWidget_width(w), XWidget_height(w));
    XRegion_init(&region);
    XRegion_addRect(&region, dirty ? dirty : &full);
    XPaintEvent_init(&pe, XEVENT_TYPE_PAINT, &region);
    savedTarget = w->m_offscreenTarget;
    savedOrigin = w->m_offscreenOrigin;
    w->m_offscreenTarget = image;
    w->m_offscreenOrigin.x = 0;
    w->m_offscreenOrigin.y = 0;
    XWidget_paintEvent_base(w, (XEvent*)&pe);
    w->m_offscreenTarget = savedTarget;
    w->m_offscreenOrigin = savedOrigin;
    XClassDeinit((XClass*)&pe);
    XRegion_deinit(&region);
}

/** @brief 新建画布并整体填底色（ARGB32 预乘）。 */
static XImage* xgb_testCanvas(int w, int h, uint32_t fill)
{
    XImage* img;
    if (w <= 0 || h <= 0) return NULL;
    img = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!img) return NULL;
    if (!XImage_reinit_ex(img, w, h, XImageFormat_ARGB32_Premultiplied)) {
        XClassDelete((XClass*)img);
        return NULL;
    }
    XImage_fillRect(img, NULL, fill);
    return img;
}

/** @brief 两画布同尺寸时，rect 内逐像素差异数（越界部分按裁剪计）。 */
static int xgb_testDiffInRect(const XImage* a, const XImage* b,
                              const XRect* rect)
{
    int x;
    int y;
    int x0;
    int y0;
    int x1;
    int y1;
    int diff = 0;
    if (!a || !b || !rect) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    x0 = rect->x < 0 ? 0 : rect->x;
    y0 = rect->y < 0 ? 0 : rect->y;
    x1 = rect->x + rect->width;
    y1 = rect->y + rect->height;
    if (x1 > XImage_width(a)) x1 = XImage_width(a);
    if (y1 > XImage_height(a)) y1 = XImage_height(a);
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
        }
    }
    return diff;
}

/** @brief rect 外与底色 fill 不同的像素数（脏区外不落墨的判据）。 */
static int xgb_testPixelsOutside(const XImage* img, const XRect* rect,
                                 uint32_t fill)
{
    int x;
    int y;
    int diff = 0;
    if (!img || !rect) return -1;
    for (y = 0; y < XImage_height(img); ++y) {
        for (x = 0; x < XImage_width(img); ++x) {
            if (rect->x <= x && x < rect->x + rect->width &&
                rect->y <= y && y < rect->y + rect->height)
                continue;
            if (XImage_pixel(img, x, y) != fill) ++diff;
        }
    }
    return diff;
}

/** @brief 部分 PAINT 矩形 == 整幅绘制（脏区内逐像素、脏区外不落墨）。
 *  @details 锁定 XGroupBox paintEvent 的局部刷新契约：
 *           ① PAINT 矩形经 setClipRect 收口；
 *           ② 框线/指示器/标题按各自矩形与脏区相交决定是否落墨（回退
 *              路径）；样式路径整段绘制、只由裁剪收口（QSS 样式会给整
 *              m_rect 上背景，不能按边框带门禁）；
 *           ③ 多档脏区（标题带整条 / 指示器小块 / 上框线 / 下框线 /
 *              内容区纯脏 / 整幅）与整幅绘制逐像素一致。
 *           缺省样式（XCommonStyle）下走样式分支；无样式回退分支由同一
 *           像素契约实现（绘制顺序/参数不变 + 裁剪收口），本锁锁定的是
 *           两路共用的 PAINT 裁剪/像素不变契约。 */
XQ_TEST(XGroupBox, partialPaintConsumesPaintRect)
{
    const uint32_t kSentinel = 0xFF123456u;
    const int W = 200;
    const int H = 120;
    XGroupBox* box = XGroupBox_create(NULL, 0);
    XImage* full;
    XImage* part;
    XRect dirty;
    XRect sub;

    XQ_REQUIRE(box != NULL);
    XWidget_resize((XWidget*)box, W, H);
    XGroupBox_setTitle(box, "设备组");
    XGroupBox_setCheckable(box, true); /* 指示器 + 对勾进同一标题带。 */

    /* ① 基线：整幅绘制（dirty=NULL）。 */
    full = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(full != NULL);
    xgb_testPaintInto(box, full, NULL);

    /* ② 标题带整条（setTitle/setAlignment/setChecked 的标脏来源）。 */
    XRect_init(&dirty, 0, 0, W, 20);
    part = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xgb_testPaintInto(box, part, &dirty);
    XQ_EQ_I64(xgb_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xgb_testPixelsOutside(part, &dirty, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ③ 指示器/标题文本小块（跨标题带上下边界，样式指示器 13px）。 */
    XRect_init(&sub, 4, 1, 34, 16);
    part = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xgb_testPaintInto(box, part, &sub);
    XQ_EQ_I64(xgb_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xgb_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ④ 上框线挖空段（标题文本两侧，整条 y=8..10）。 */
    XRect_init(&sub, 0, 8, W, 3);
    part = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xgb_testPaintInto(box, part, &sub);
    XQ_EQ_I64(xgb_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xgb_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ⑤ 下框线右段 + 右框线下段（跨界小块）。 */
    XRect_init(&sub, W - 40, H - 6, 40, 6);
    part = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xgb_testPaintInto(box, part, &sub);
    XQ_EQ_I64(xgb_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xgb_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ⑥ 内容区纯脏（缺省样式不在内容区落墨；样式路径整段绘制被裁剪
     *    收口 ⇒ 脏区外仍为底稿）。 */
    XRect_init(&sub, 60, 50, 70, 40);
    part = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xgb_testPaintInto(box, part, &sub);
    XQ_EQ_I64(xgb_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xgb_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ⑦ 左框线整条（1px 宽窄脏区）。 */
    XRect_init(&sub, 0, 0, 1, H);
    part = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xgb_testPaintInto(box, part, &sub);
    XQ_EQ_I64(xgb_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xgb_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ⑧ 整幅全脏：与基线逐像素一致（裁剪到整控件不改变结果）。 */
    XRect_init(&dirty, 0, 0, W, H);
    part = xgb_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xgb_testPaintInto(box, part, &dirty);
    XQ_EQ_I64(xgb_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xgb_testPixelsOutside(part, &dirty, kSentinel), 0);
    XClassDelete((XClass*)part);

    XClassDelete((XClass*)full);
    XClassDelete((XClass*)box);
}

#endif /* XWINDOWEVENT_ON && XPAINTER_CLIP_ON */

#endif /* XGUI_ON && XWIDGET_ON && XGROUPBOX_ON */
