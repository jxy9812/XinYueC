/**
 * @file       XComboBox.c
 * @brief      XComboBox 下拉组合框控件实现（对标 Qt 6.8 QComboBox）。
 * @details    内部结构：文本项存于 XString* 对象数组（每项为独立拥有
 *             的 XString 对象；项数据/图标为平行的 XString* 数组）。
 *             显示区绘制当前项文本 + 下拉箭头按钮；左键点击弹出项
 *             列表（popupVisible 状态内嵌绘制——选中高亮跟随鼠标）；
 *             可编辑模式内嵌 XLineEdit 占内容区（当前项带图标时行编辑
 *             让出 iconSize+4 的图标带——对标 Qt updateLineEditGeometry；
 *             编辑文本经 editTextChanged/InsertPolicy 插入语义）。
 *             补全（可编辑 + completerMode）：输入前缀经内嵌行编辑子类
 *             （XComboEdit）拦截键盘，textEdited 驱动复用下拉弹层的
 *             前缀过滤（XListView 行隐藏承载，大小写不敏感，对标
 *             QCompleter PopupCompletion）；Enter 采纳高亮补全，Esc
 *             收起弹层不改文本，Up/Down/PageUp/PageDown 移动高亮。
 *             插入策略（对标 Qt 6.8 QComboBoxPrivate::returnPressed/
 *             editingFinished）：可编辑文本在 Enter（returnPressed）
 *             与失焦（editingFinished）结算 insertPolicy；NoInsert 不
 *             插入；duplicates 关闭且文本已存在仅置当前项；
 *             InsertAtCurrent 以编辑文本替换当前项文本（无当前项时
 *             AtCurrent/After/Before 不动作，对标 Qt）；Enter 结算
 *             后发射 activated/textActivated。
 *             信号语义对标 Qt：activated 在用户选择时发射；
 *             currentIndexChanged/currentTextChanged 在当前项变化时
 *             发射；editTextChanged 仅可编辑模式编辑变化时发射。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "CXinYueConfig.h"
#if XGUI_ON
#include "XStringUtils.h"

#include "XAlgorithm.h"
#if XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON

#include "XComboBox.h"
#include "XCompleter.h"
#include "XCommonStyle.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XString.h"
#include "XWidget_Protected.h"
#include "XListView.h"
#include "XAbstractItemModel.h"
#include "XAbstractItemView.h"
#include "XIcon.h"     /* 项图标解码（XTabBar 页签图标同款先例，P3-56）。 */
#include "XRegularExpressionValidator.h" /* §B10 输入校验：框架现成正则校验器
                                          * （对标 Qt QRegularExpressionValidator；
                                          * 铁律 4「框架有的绝不手搓」）。 */
#include "XRegularExpression.h"          /* findText/findData 的
                                          * MatchRegularExpression /
                                          * MatchWildcard 分支（Qt 6.8
                                          * QAbstractItemModel::match 的
                                          * 正则/通配维度；框架现成引擎）。 */
#include "XStringView.h"                 /* 通配模式 → 正则所需的 UTF-16
                                          * 非拥有视图（fromWildcard 入参）。 */
#include "XCompare.h"                    /* Xint_compare：itemData_3/
                                          * setItemData_3 的单条角色表
                                          * （XMap<int,const XString*>）比较器
                                          * （与 XAbstractItemModel.c 的
                                          * itemData 族同源）。 */
#include "XPixmap.h"
#include "XImage.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XHoverEvent.h" /* 悬停事件族：QComboBox::event 的 Hover* 分支
                          * （qcombobox.cpp:3121-3126）。 */
#include "XWindow.h"
#include "XCoreApplication.h"
#include "XGuiApplication.h"
#include "XScreen.h" /* availableGeometry（弹层屏幕适配）。 */
#if XGUI_ON && XPLATFORM_FBDEV_ON
#include "XPlatformDisplayDriver.h" /* 屏缺席时面板框回退（XWindow.c xwin_screenRect 同源口径；XWindowDecoration.c 同层先例）。 */
#endif
#include "XColor.h"
#include "XPrintf.h" /* setItemDelegate(NULL) 的告警（对标 Qt qWarning，
                      * qcombobox.cpp:2000-2008；先例 XSplitter.c）。 */

/* 弹出列表几何常量 */
#define XCOMBOBOX_BUTTON_W  16
#define XCOMBOBOX_ITEM_H    20

/* ==================== 前向声明 ==================== */
static void  VXComboBox_paintEvent(XWidget* self, XEvent* event);
static void  VXComboBox_showEvent(XWidget* self, XEvent* event);
static void  VXComboBox_resizeEvent(XWidget* self, XEvent* event);
static void  VXComboBox_mousePressEvent(XWidget* self, XEvent* event);
static void  VXComboBox_mouseMoveEvent(XWidget* self, XEvent* event);
static void  VXComboBox_mouseReleaseEvent(XWidget* self, XEvent* event);
static void  VXComboBox_enterEvent(XWidget* self, XEvent* event);
static void  VXComboBox_leaveEvent(XWidget* self, XEvent* event);
static void  VXComboBox_changeEvent(XWidget* self, XEvent* event);
static void  VXComboBox_copy(XComboBox* self, const XComboBox* other);
static void  VXComboBox_move(XComboBox* self, XComboBox* other);
static int   VXComboBox_popupWidth(const XComboBox* self);
static void  VXComboBox_timerEvent(XObject* object, XTimerEvent* event);
static void  xcombo_releaseGrab(XComboBox* self);
static void  xcombo_completionRefresh(XComboBox* self, const char* prefix);
static void  xcombo_completionAccept(XComboBox* self);
static void  xcombo_completionNavigate(XComboBox* self, int step);
static void  xcombo_changeCurrentIndex(XComboBox* self, int index);
static void  xcombo_updateSizeHint(XComboBox* self);
static bool  xcombo_hasExternalModel(const XComboBox* self);
static int   xcombo_countInternal(const XComboBox* self);
static void  xcombo_mirrorModel(XComboBox* self);
/** 〔SP-03 复核修·medium〕把 combo 根转发给弹层视图：combo 以 (0,0)/负坐标
 *  承载「全量根」哨兵，而视图的无效根是 (-1,-1)——(0,0) 直接下发会被视图
 *  当成真实叶根（rowCount=0 ⇒ 下拉空）。本助手统一翻译后转发。 */
static void  xcombo_applyViewRoot(const XComboBox* self, XListView* view);
static void  xcombo_detachModelSignals(XComboBox* self);
/* [2026-11-26 角色维度] 条目索引 → 模型索引的角色通道（定义在文件后段
 * 「项数据的 role 维度」段）：setItemIcon/setItemText/镜像都要用同一份
 * 「镜像读的是哪个索引，写就落在哪个索引」口径（Qt 的
 * `model->index(index, modelColumn, d->root)`），故先声明。
 * 〔2026-12-05 SP-03〕改为返回完整 XModelIndex（含 internalId），子节点
 * 数据按节点通道读写，不再把父内行号当平面格坐标。 */
static bool  xcombo_roleIndexAt(const XComboBox* self, int index,
                                XModelIndex* outIndex);
static XAbstractItemModel* xcombo_roleModelWrite(XComboBox* self);
static bool  xcombo_roleWriteAt(XComboBox* self, int index, int role,
                                const XString* data);
static const XString* xcombo_roleReadAt(const XComboBox* self, int index,
                                        int role);
/** [2026-11-26 角色维度] 把图标路径落到本控件的平行图标数组/解码缓存/
 *  弹层装饰（**不写模型**）：外部模型镜像读 DecorationRole 后走它，
 *  否则「写模型 → dataChanged → 镜像再写模型」自激。 */
static void  xcombo_applyItemIconLocal(XComboBox* self, int index,
                                       const XString* path);
#if XTABLEWIDGET_ON
static void  xcombo_completerActivatedSlot(XObject* receiver, XVarList* args);
static void  xcombo_completerActivatedIndexSlot(XObject* receiver,
                                                XVarList* args);
#endif /* XTABLEWIDGET_ON */

/* ==================== 内部辅助 ==================== */

static uint32_t xcombo_color(const XComboBox* self, XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)self);
    XColor c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)self;
    (void)role;
    return 0xFF000000u;
#endif /* XPALETTE_ON */
}

/**
 * @brief 按**颜色组**取调色板颜色。
 * @details [Qt 对齐] 禁用控件走 QPalette::Disabled 组（灰显）——Qt 的
 *          QComboBox 禁用态用 Disabled 组的文字色，"不可点"一眼可见；
 *          本组合框此前恒用 Current 组，禁用态与可用态**像素无差**，
 *          用户无从分辨控件已锁（现场反馈「点不动也不像锁」）。 */
static uint32_t xcombo_colorGroup(const XComboBox* self,
                                  XPaletteColorGroup group,
                                  XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)self);
    XColor c = XPalette_color(&palette, group, role);
    return XColor_rgba(&c);
#else
    (void)self;
    (void)group;
    (void)role;
    return 0xFF000000u;
#endif /* XPALETTE_ON */
}

/* ==================== 悬停子控件（§B3） ==================== */

/** @brief 按控件本地坐标刷新悬停子控件（实现见头文件契约）。
 *  @details 命中几何与 xcs_drawComboBox 的实绘块同源：箭头块 = 右端
 *           XCOMBOBOX_BUTTON_W(16) 整列、满高（该常量同时是控件侧行
 *           编辑让位与文本裁剪的基准，见 xcombo_syncLineEditGeometry）。
 *           Qt 对照：QComboBoxPrivate::newHoverControl 走
 *           `style()->hitTestComplexControl(CC_ComboBox, ...)`
 *           （qcombobox.cpp:306-316，命中性写在 :312；外层
 *           updateHoverControl 在 :291-304）；本框架的样式 subControlRect 对
 *           箭头块用 bmarg=2 内缩口径（VXCommonStyle_subControlRect），
 *           与实绘块不是同一块，故不复用它——命中区必须恒等于实绘区
 *           （XSpinBox 步进列的同一纪律）。 */
void XComboBox_updateHoverControl(XComboBox* self, int x, int y)
{
    uint32_t hover = 0;
    int w;
    int h;
    if (!self) return;
    w = XWidget_width((XWidget*)self);
    h = XWidget_height((XWidget*)self);
    if (w > 0 && h > 0 && x >= 0 && y >= 0 && x < w && y < h) {
        if (x >= w - XCOMBOBOX_BUTTON_W)
            hover = (uint32_t)XStyleSC_ComboBoxArrow;
        else if (!self->m_editable)
            hover = (uint32_t)XStyleSC_ComboBoxEditField;
        /* 可编辑：编辑区由内嵌行编辑承载，Qt 可编辑分支不画编辑区悬停
         * （qfusionstyle.cpp:2608-2614 只把面板按钮裁到箭头块）⇒ 记 0。 */
    }
    if (hover != self->m_hoverSubControl) {
        self->m_hoverSubControl = hover;
        XWidget_update((XWidget*)self);
    }
}

uint32_t XComboBox_hoverControl(const XComboBox* self)
{
    if (!self) return 0;
    /* 悬停子控件完全由悬停事件族驱动（VXComboBox_event 的 HOVER_* 分支，
     * 与 Qt 同构）。B3 批的「内嵌行编辑 UnderMouse」权宜闸已撤除：框架
     * 在指针移动派发路径上按 WA_Hover 父链扇出 HoverMove
     * （XWidget.c xwidget_dispatchHoverMove，对标 Qt 6.8.3
     * qapplication.cpp:2788-2806），指针落在内嵌行编辑上时组合框照样
     * 收到带坐标的悬停更新，不再需要借用子编辑框的 UnderMouse 推断
     * 「组合框是否仍被悬停」。 */
    return self->m_hoverSubControl;
}

/* ==================== 项图标解码缓存（P3-56） ====================
 * 对标 Qt 的 DecorationRole 图标：闭态 CE_ComboBoxLabel 与弹层装饰按
 * iconSize 预缩放绘制。解码走页签条先例（XTabBar.c xtabbar_drawTabIcon：
 * XIcon_init_file_2 → XIcon_pixmap → XPixmap_toImage），缓存 XImage 归
 * 组合框自持（装饰接口借用指针，弹层 paint 期读取，须活到下一次失效）。 */

/** @brief 取第 index 项的解码图标（懒解码缓存；无图标/解码失败 NULL）。
 * @note  m_itemImages 与条目平行（insertItem/removeItem/clear 同步搬运）；
 *        setItemIcon/setIconSize 失效对应缓存，下次取用重解码。 */
static XImage* xcombo_itemImageAt(XComboBox* self, int index)
{
    const char* path;
    XIcon icon;
    XPixmap pixmap;
    XImage image;
    XImage* out;
    if (!self || index < 0 || index >= self->m_itemCount ||
        !self->m_itemIcons || !self->m_itemIcons[index])
        return NULL;
    path = XString_toUtf8(self->m_itemIcons[index]);
    if (!path || !path[0]) return NULL;
    if (self->m_itemImages && self->m_itemImages[index])
        return self->m_itemImages[index];
    /* QSize 口径：按宽、高分别解码（Qt QIcon::pixmap(size) 同口径）。 */
    XIcon_init_file_2(&icon, path);
    if (XIcon_isNull(&icon)) {
        XClassDeinit((XClass*)&icon);
        return NULL;
    }
    XPixmap_init(&pixmap);
    XIcon_pixmap(&icon, self->m_iconSize, self->m_iconSize,
                 XIconMode_Normal, XIconState_Off, &pixmap);
    XImage_init(&image);
    XPixmap_toImage(&pixmap, &image);
    XClassDeinit((XClass*)&pixmap);
    XClassDeinit((XClass*)&icon);
    if (XImage_width(&image) <= 0 || XImage_height(&image) <= 0) {
        XClassDeinit((XClass*)&image);
        return NULL;
    }
    /* 堆上落缓存（XImage_create 归组合框，deinit 统一释放）：
     * 解码图经 EXClass_Move 移入堆对象（VXImage_move 只转 m_data，不动
     * 目标壳的类元数据），源壳随后按栈对象规则收尾——此前 create 后直接
     * 丢弃解码图，缓存恒为空图（弹层装饰宽 0，QtAlign :787 假失败）。 */
    out = XImage_create();
    if (!out) {
        XClassDeinit((XClass*)&image);
        return NULL;
    }
    XClassMove((XClass*)out, (XClass*)&image);
    XClassDeinit((XClass*)&image);
    if (!self->m_itemImages) {
        int i;
        int cap = self->m_itemCapacity > 0 ? self->m_itemCapacity : 1;
        self->m_itemImages =
            (XImage**)XCalloc_System((size_t)cap, sizeof(XImage*));
        if (!self->m_itemImages) {
            XClassDelete((XClass*)out);
            return NULL;
        }
        for (i = 0; i < cap; ++i) self->m_itemImages[i] = NULL;
    }
    self->m_itemImages[index] = out;
    return out;
}

/** @brief 弹层行高：iconSize+4 与基线行高取大（P3-56）。
 * @note  缺省 16px 时恒等 XCOMBOBOX_ITEM_H（视觉零差）；大图标下拉行随
 *        涨以容下装饰（XListView 装饰绘制对超行高图像跳过）。命中换算
 *        （xcomboPopupView_rowAtY）、分隔条定位、弹层几何三处同源取值。 */
static int xcombo_popupItemHeight(const XComboBox* self)
{
    int h = self ? self->m_iconSize + 4 : 0;
    if (h < XCOMBOBOX_ITEM_H) h = XCOMBOBOX_ITEM_H;
    return h;
}

/* ==================== 输入校验（validator 接线，§B10 + §validator） ====================
 * 对标 Qt 6.8 可编辑组合框的校验链：
 *   ① QComboBox::setValidator 只做转发——`if (d->lineEdit)
 *      d->lineEdit->setValidator(v);`（qcombobox.cpp:1914-1920）；
 *   ② 行编辑控制器在**结算一次变更**时调用校验（qwidgetlinecontrol.cpp:
 *      1600-1650 的 `m_validator->validate(...)`，Invalid ⇒ inputRejected
 *      + 回滚），Enter/失焦还过 `hasAcceptableInput() || fixup()` 门禁
 *      （qwidgetlinecontrol.cpp:1649-1657、qlineedit.cpp:1958）；
 *   ③ QRegularExpressionValidator 只重写 validate、**不重写 fixup**
 *      （qvalidator.cpp:250 缺省空实现，:994-1013 是 validate）。
 * 本库的现成校验器是 `XRegularExpressionValidator`（XCore/XCode/
 * XRegularExpression/），语义与 Qt 逐条同构（空表达式恒 Acceptable、
 * hasMatch⇒Acceptable、空串/partial⇒Intermediate、否则 Invalid 且把
 * position 设为输入长度）。§B10 把它接到 XLineControl 的 validate 钩子上
 * （XLineEdit_setValidator 的 C 适配层），**不另造校验器**（铁律 4）。
 *
 * **为什么是三个入口而不是一个 `void*` 自动识别**：`setValidator(void*)`
 * 的入参既可能是真校验器也可能是**任意不透明载荷**——现有测试就传
 * `static int` 地址当载体（`xgui_regression_test.c` 的
 * `XComboBox_setValidator(combo, (void*)combo)`、
 * `xgui_demo_apitest_input.c` 的 `&s_dummyCarrier`）。对任意 `void*` 做
 * 类型嗅探（`XObject_inherits` 会读该指针的 `m_vtable` 再沿父链走）在
 * 非 XClass 载荷上是越界读，属未定义行为。故：
 *   - `XComboBox_setValidator(void*)`：**纯不透明承载**（零解引用），
 *     保留既有契约与既有回归锁（该红线**逐字保留**，见函数体）；
 *   - `XComboBox_setRegularExpressionValidator()`：**§B10 类型化入口**，
 *     由编译器把关 XRegularExpressionValidator*，经 xcombo_validatorFunc
 *     函数指针钩子接进编辑提交链（既有成果，不推倒）；
 *   - `XComboBox_setValidator_2()`：**§validator 类型化入口**，
 *     收 Qt `const QValidator*` 的对等物 `XValidator*`（validate/fixup
 *     双虚槽公共基类），经 XLineEdit_setValidator_2 走统一 XValidator 消费链。
 * 三者共享 `m_validator`（`validator()` 的单一读取面）且**互斥**：
 * `m_regexValidator`（§B10 已接线的正则）与 `m_validatorObject`（§validator
 * 已接线的类型化）任一时刻至多一个非空，保证行编辑单一事实源不分叉。
 * `m_validatorTypedInstalled` 记录本壳装的 XValidator* 身份，用于 setLineEdit
 * 时「只摘自己装的钩子」（外部编辑框自设的类型化校验器不碰）。 */

#if XRegularExpression_ON
/** @brief XLineEdit 校验回调适配：把 XRegularExpressionValidator 的
 *  validate 桥接到壳的 XLineEditValidatorFunc 契约。
 * @param self 被校验的编辑框（壳；借用，本函数不用）。
 * @param text 待校验完整文本（UTF-8 借用）。
 * @param userData 校验器指针（setRegularExpressionValidator 时下发的
 *                 m_regexValidator）。
 * @return XLineEditValidatorState（Invalid=0/Intermediate=1/Acceptable=2，
 *         与 XRegularExpressionValidator_State 逐值相同）。 */
static XLineEditValidatorState xcombo_validatorFunc(XLineEdit* self,
                                                    const char* text,
                                                    void* userData)
{
    int64_t position = 0;
    XRegularExpressionValidator_State state;
    (void)self;
    if (!userData) return XLineEditValidatorState_Acceptable;
    state = XRegularExpressionValidator_validate_utf8(
        (const XRegularExpressionValidator*)userData, text, &position);
    return (XLineEditValidatorState)state;
}
#endif /* XRegularExpression_ON */

/** @brief 把组合框持有的校验器下发到内嵌行编辑（或只摘本壳装的钩子）。
 * @details §validator 三入口协调（在 §B10「为什么是两个入口」之上扩展，
 *          不推倒）：
 *          - `setValidator(void*)`：**不透明承载**（零解引用），载荷永不下发；
 *          - `setRegularExpressionValidator`（§B10 类型化）：正则校验器经
 *            xcombo_validatorFunc 函数指针钩子下发（既有链逐字保留）；
 *          - `setValidator_2`（§validator 类型化）：XValidator* 经内嵌行编辑
 *            的 XLineEdit_setValidator_2 统一消费（validate/fixup 双虚槽）。
 *          三入口互斥：任一 setter 落位都清掉另两接线 ⇒ 本函数按
 *          m_validatorObject → m_regexValidator 优先序只可能有一个非空。
 *          口径分两半（2026-11-15 复核⑤ + §validator）：
 *          - 组合框**持有**校验器 ⇒ 直接接管钩子（Qt 的 setValidator 就是
 *            `d->lineEdit->setValidator(v)` 替换语义，组合框是单一事实源）；
 *          - 组合框**没有**校验器 ⇒ 只摘**本壳装的**旧钩子：正则钩子的函数
 *            指针身份判定（xcombo_validatorFunc，不解引用数据）、类型化钩子
 *            的身份判定（XLineEdit_validatorObject 与 m_validatorObject，
 *            均不解引用外部载荷）；行编辑上外部自设的钩子不碰——Qt
 *            setLineEdit（qcombobox.cpp:1831-1848）不动编辑框自带 validator，
 *            静默清掉外部配置属丢配置。
 * @param self 目标控件；NULL 或无编辑框时无操作。
 * @note  setEditable(true)/setLineEdit 安装新编辑框后调用：组合框持有
 *        校验器则重挂到新框（Qt 的校验器住在行编辑里，换框即换校验器）；
 *        未持有则新框自带钩子原样保留。 */
static void xcombo_applyValidator(XComboBox* self)
{
#if XRegularExpression_ON
    XLineEditValidatorFunc cur;
#endif
    if (!self || !self->m_lineEdit) return;
    /* ① §validator 类型化入口优先：XValidator* 接管行编辑的统一校验链。
     *    XLineEdit_setValidator_2 内部互斥清零 m_validator 面（含 §B10
     *    正则钩子），再装类型化面；记录身份供 ③ 精确摘除。 */
    if (self->m_validatorObject) {
        XLineEdit_setValidator_2(self->m_lineEdit, self->m_validatorObject);
        self->m_validatorTypedInstalled = self->m_validatorObject;
        return;
    }
#if XRegularExpression_ON
    /* ② §B10 正则入口：既有 xcombo_validatorFunc 函数指针钩子逐字保留。
     *    先摘本壳装的类型化面（身份判定，互斥）。 */
    if (self->m_regexValidator) {
        if (self->m_validatorTypedInstalled &&
            XLineEdit_validatorObject(self->m_lineEdit) ==
                self->m_validatorTypedInstalled)
            XLineEdit_setValidator_2(self->m_lineEdit, NULL);
        self->m_validatorTypedInstalled = NULL;
        XLineEdit_setValidator(self->m_lineEdit, xcombo_validatorFunc,
                               (void*)self->m_regexValidator);
        return;
    }
#endif /* XRegularExpression_ON */
    /* ③ 组合框未持有校验器：只摘**本壳装的**旧钩子（身份判定，不碰
     *    外部行编辑自设的钩子）。m_validatorTypedInstalled 记录本壳最近
     *    装的 XValidator*；外部自设的类型化校验器与之不同 ⇒ 不碰（与
     *    §B10「setLineEdit 不清外部配置」同口径）。 */
    if (self->m_validatorTypedInstalled &&
        XLineEdit_validatorObject(self->m_lineEdit) ==
            self->m_validatorTypedInstalled)
        XLineEdit_setValidator_2(self->m_lineEdit, NULL);
    self->m_validatorTypedInstalled = NULL;
#if XRegularExpression_ON
    cur = XLineEdit_validator(self->m_lineEdit);
    if (cur == xcombo_validatorFunc)
        XLineEdit_setValidator(self->m_lineEdit, NULL, NULL);
#endif /* XRegularExpression_ON */
}

/** @brief 当前项有图标时，行编辑框让出图标带的宽度（图标带占位）。
 * @param self 目标控件；NULL 或不可编辑返回 0。
 * @return 行编辑框左缘应右移的像素数（无图标为 0）。
 * @details 对标 Qt `QComboBoxPrivate::updateLineEditGeometry`
 *          （qcombobox.cpp:1262-1279）：
 *          `if (currentIndex.isValid() && !q->itemIcon(currentIndex).isNull())
 *          { editRect.setWidth(editRect.width() - iconSize.width() - 4);
 *          editRect = alignedRect(..., Qt::AlignRight, ...); }`
 *          —— 即**不移动左缘**，而是把宽度收窄 `iconSize.width()+4` 并对
 *          编辑区右对齐（多余宽度落在左侧，视觉等价于右移）。
 *          本机 Qt 6.8.3 探针（200×30、16px 图标、editable）：
 *          lineEdit 几何 x=22 w=157；无图标当前项时 x=2 w=177。
 *          本实现按同一语义落刀（xcombo_syncLineEditGeometry）：
 *          x = 2+inset、w = 原宽 − inset——**右缘不动**（2+inset+w 与
 *          无图标时的 2+w0 相等），即 Qt AlignRight 收窄的精确等价；
 *          用户可见位置与 Qt 一致。绝对宽度差 3px 来自 X 与 Qt 各自的
 *          风格收口基线（XChrome 180 vs QtChrome 177），非几何口径差。
 *          [返工 P2-a 二修 2026-11-15] 存在性判据 = **可解码**
 *          （xcombo_itemImageAt 非空）。一修曾误改「已设路径」，论据
 *          「QIcon 对不存在文件仍非 null」被实测否证：QIcon(路径) 构造
 *          即 addFile → QPixmapIconEngine::addFile 对打不开/格式不识别
 *          的文件 format 为空直接 return（qicon.cpp:453-455），isNull()
 *          = pixmaps.isEmpty()（qicon.cpp:495-497）⇒ **坏路径
 *          QIcon::isNull()=true**（本机 Qt 6.8.0 offscreen 探针实测：
 *          missing/broken 均 isNull=1，editable setItemIcon(坏图标) 后
 *          itemIcon(0).isNull()=1）⇒ Qt 坏路径走「无图标」分支：不让位、
 *          不右移、不涂 Base。X 的「可解码」判据与该口径同构（解不出
 *          图即视为无图标），且带懒解码缓存（判据随 paint/几何同步每帧
 *          消费，XIcon_isNull 探针无缓存会逐帧读文件头）；XIcon 侧同构
 *          先例：XIconPrivate_addFileEntries 对打不开文件不产生 entry
 *          （Src/XGui/Icon/XIcon.c 的 canReadFile 门口径）。已知极端
 *          缝隙：「图像头可读但数据损坏」的文件在 Qt 的 supportsReadSize
 *          分支可能加占位 entry（isNull=false ⇒ 让位），X 判不可解码
 *          ⇒ 不让位——实际图标路径（配置写死、完整文件）不会出现，
 *          需要逐字节同构时可在缓存层改挂 XIcon_isNull 判据。 */
static int xcombo_lineEditIconInset(XComboBox* self)
{
    if (!self || !self->m_editable || !self->m_lineEdit) return 0;
    if (self->m_currentIndex < 0 ||
        self->m_currentIndex >= self->m_itemCount)
        return 0;
    if (!xcombo_itemImageAt(self, self->m_currentIndex)) return 0;
    return self->m_iconSize + 4;
}

/** @brief 按当前状态重算内嵌行编辑框几何（安装/尺寸变化/换当前项/换图标
 *  尺寸时调用）。
 * @param self 目标控件；NULL 或不可编辑无操作。
 * @note  基准几何沿既有口径：x=2/y=2、右让下拉按钮区 4px、上下各 2px；
 *        再按 xcombo_lineEditIconInset 收窄宽度（Qt 的图标让位口径）。 */
static void xcombo_syncLineEditGeometry(XComboBox* self)
{
    int inset;
    int w;
    if (!self || !self->m_editable || !self->m_lineEdit) return;
    inset = xcombo_lineEditIconInset(self);
    w = XWidget_width((XWidget*)self) - XCOMBOBOX_BUTTON_W - 4 - inset;
    if (w < 0) w = 0;
    XWidget_setGeometry((XWidget*)self->m_lineEdit,
                        2 + inset, 2, w,
                        XWidget_height((XWidget*)self) - 4);
}

/** @brief 显示事件（对标 QComboBox::showEvent，qcombobox.cpp:3090-3099）：
 *  AdjustToContentsOnFirstShow 档在首次显示时失效一次尺寸缓存并触发布局
 *  重协商，随后置 shownOnce（此后内容变化不再自动变宽，冻结语义）。 */
static void VXComboBox_showEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    if (combo && !combo->m_shownOnce &&
        combo->m_sizeAdjustPolicy ==
            (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow) {
        combo->m_sizeHintValid = false;
        XWidget_updateGeometry(self);
    }
    combo->m_shownOnce = true;
    /* §B3：重新显示时指针位置未知 ⇒ 悬停点名作废（否则隐藏前的箭头/
     * 编辑区悬停会在重现后滞留到下一次 enter/move）。 */
    combo->m_hoverSubControl = 0;
    XClass_Parent(XWidget, EXWidget_ShowEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 尺寸变化事件（对标 QComboBox::resizeEvent，qcombobox.cpp:3062
 *  `Q_D(QComboBox); d->updateLineEditGeometry();`）：同步内嵌行编辑框的
 *  占位几何（控件被布局收窄/放大后编辑框必须跟着变，否则编辑区与控件
 *  脱节——闭态文本按新宽省略、编辑框却还是旧宽）。
 * @note  RESIZE 走 ResizeEvent 虚槽（不是 changeEvent），与
 *        XAbstractSpinBox_resizeEvent 的编辑框同步先例同构。 */
static void VXComboBox_resizeEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    if (!combo || !event || XEvent_type(event) != XEVENT_TYPE_RESIZE) return;
    xcombo_syncLineEditGeometry(combo);
    /* §B3：悬停命中几何（右端 16px 箭头块）随尺寸变化 ⇒ 旧点名作废，
     * 等下一次 enter/move 重算（Qt 侧 hoverControl 由 hover 事件在几何
     * 变化后重算，不会留旧值）。 */
    combo->m_hoverSubControl = 0;
    XClass_Parent(XWidget, EXWidget_ResizeEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 发射 int 信号。 */
static void xcombo_emitInt(XComboBox* self, size_t signal, int value)
{
    XVarList* arguments = XVarList_Create(XVar(int, value));
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/** @brief 发射 const char* 信号。 */
static void xcombo_emitText(XComboBox* self, size_t signal, const char* text)
{
    XVarList* arguments;
    if (!text) text = "";
    arguments = XVarList_Create(XVar(const char*, text));
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/** @brief 按 Qt QComboBoxPrivate::updateCurrentText（qcombobox.cpp:
 *  2920-2927）去重发 currentTextChanged：文本与上次发射值相同即早退。
 *  可编辑态的行编辑 textChanged 直通本入口（Qt 的 connect 同款），故
 *  切项回填时不会重复发一条内容没变的信号。 */
static void xcombo_updateCurrentText(XComboBox* self, const char* text)
{
    const char* old;
    if (!self) return;
    text = text ? text : "";
    old = self->m_lastCurrentText
              ? XString_toUtf8(self->m_lastCurrentText) : NULL;
    /* XString_toUtf8 对空串返回 NULL ⇒ 两侧都空也算等值（Qt 的空
       QString 与上一次空串相等），否则空文本会重复发信号。 */
    if (old && XStrcmp(old, text) == 0) return;
    if ((!old || !old[0]) && !text[0]) return;
    if (!self->m_lastCurrentText)
        self->m_lastCurrentText = XString_create_utf8(text);
    else
        XString_assign_utf8(self->m_lastCurrentText, text);
    xcombo_emitText(self,
                    (size_t)XComboBox_currentTextChanged_signal(self, text),
                    text);
}

/* ==================== 虚槽实现 ==================== */

/** @brief 绘制：边框 + 当前项文本 + 下拉箭头；弹出时叠加列表。 */
static void VXComboBox_paintEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect r = XWidget_rect(self);
    uint32_t base;
    uint32_t dark;
    uint32_t light;
    uint32_t button;
    uint32_t text;
    uint32_t highlight;
    uint32_t highlightedText;
    XPaletteColorGroup group;
    if (!combo || r.width <= 4 || r.height <= 4) return;
    r.x = 0; r.y = 0;
    /* [Qt 对齐] 禁用控件走 Disabled 颜色组（灰显）；可用态走当前组。 */
    group = XWidget_isEnabled(self) ? XPaletteColorGroup_Current
                                    : XPaletteColorGroup_Disabled;
    base     = xcombo_colorGroup(combo, group, XPaletteColorRole_Base);
    dark     = xcombo_colorGroup(combo, group, XPaletteColorRole_Dark);
    light    = xcombo_colorGroup(combo, group, XPaletteColorRole_Light);
    text     = xcombo_colorGroup(combo, group, XPaletteColorRole_Text);
    highlight = xcombo_colorGroup(combo, group, XPaletteColorRole_Highlight);
    highlightedText = xcombo_colorGroup(combo, group,
                                        XPaletteColorRole_HighlightedText);
    button = xcombo_colorGroup(combo, group, XPaletteColorRole_Button);

    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);

#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共风格接管：面板 + 下拉按钮区走 CC_ComboBox。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption opt;
        XStyleOption_init(&opt, XStyleCC_ComboBox);
        /* [P3-55 Qt 对齐] frame 下发（qcombobox.cpp:1240 `option->frame =
         * d->frame`；填值先例 XAbstractSpinBox.c:158 的 m_spinFrame）——
         * 此前恒由 init 缺省 true 顶替，setFrame(false) 视觉零变化。
         * 样式消费端两处：subControlRect 的 margin/bmarg 归零由 B2 批
         * 在 XCommonStyle.c 落地；绘制框闸（xcs_drawComboBox 按 editable
         * 分支收放）由 B11 批落地（QCommonStyle 无 CC_ComboBox 绘制
         * case，分支矩阵按 Fusion：非可编辑恒画、可编辑受 frame 闸）。 */
        opt.m_spinFrame = combo->m_frame;
        /* [B11 Qt 对齐] editable 下发（QComboBox::initStyleOption
         * `option->editable = isEditable()`，qcombobox.cpp:1239）：
         * 样式层凭它分派 frame 闸分支（Fusion：非可编辑分支整块面板
         * 恒画 qfusionstyle.cpp:2645、仅可编辑分支 `if (frame)` 画
         * PE_FrameLineEdit :2597）——承载于扁平位域 m_comboEditable。 */
        opt.m_comboEditable = combo->m_editable;
        opt.m_rect = r;
        opt.m_state = XWidget_isEnabled(self)
            ? XStyleState_Enabled | XStyleState_Raised : 0;
        if (combo->m_popupVisible)
            opt.m_state |= XStyleState_Sunken | XStyleState_On;
        if (XWidget_hasFocus(self))
            opt.m_state |= XStyleState_HasFocus;
        if (XWidget_underMouse(self) && XWidget_isEnabled(self))
            opt.m_state |= XStyleState_MouseOver;
        /* §B3 悬停子控件点名（对标 QComboBox::initStyleOption 的
         * `option->activeSubControls = d->hoverControl`，qcombobox.cpp:1248）：
         * 样式层凭 m_hoverSubControl 逐子控件提亮（箭头块/编辑区）。 */
        opt.m_hoverSubControl = XComboBox_hoverControl(combo);
        opt.m_text = "";
#if XPALETTE_ON
        opt.m_palette = XWidget_palette(self);
#endif
        /* [2026-12-09 显示区底色自绘] 样式路径此前只画 1px 斜面框与
           箭头块（xcs_drawComboBox 无面板底），显示区底依赖下层透白——
           滚动壳批次后下层填底不再覆盖 combo 的持久画布（新建填 0=黑），
           显示区露出黑底黑字不可读（用户截图：工作模式/波特率两处）。
           对齐 Qt Fusion 非可编辑分支「整块 PE_PanelButtonCommand 面板」
           语义（qfusionstyle.cpp:2637-2647）：先按可用组填 Base 底，
           再交样式画框/箭头/悬停面（悬停面会覆盖本底，无冲突）。 */
        {
            XRect field = r;
            XPainter_fillRect(&painter, &field, base);
        }
        XStyle_drawComplexControl_base(style, XStyleCC_ComboBox, &opt,
                                       &painter, self);
        goto xcombo_style_text;
    }
#endif /* XSTYLE_ON */
    XPainter_fillRect(&painter, &r, base);
    /* [P3-55 Qt 对齐] frame=false：无样式回退路径不再画四边边框
     * （对齐样式路径 QStyle::drawControl(CE_ComboBox) 的 frame 语义；
     * 下拉按钮区照画——Qt 无边框组合框仍保留下拉钮）。 */
    if (combo->m_frame) {
        XRect e = r;
        e.height = 1;
        XPainter_fillRect(&painter, &e, dark);
        e = r; e.width = 1;
        XPainter_fillRect(&painter, &e, dark);
        e = r; e.x = r.x + r.width - 1; e.width = 1;
        XPainter_fillRect(&painter, &e, light);
        e = r; e.y = r.y + r.height - 1; e.height = 1;
        XPainter_fillRect(&painter, &e, light);
    }
    /* 下拉箭头按钮区。 */
    {
        XRect btn = { r.x + r.width - XCOMBOBOX_BUTTON_W, r.y,
                      XCOMBOBOX_BUTTON_W, r.height };
        XPainter_fillRect(&painter, &btn, button);
        {
            int cx = btn.x + XCOMBOBOX_BUTTON_W / 2;
            int cy = btn.y + r.height / 2;
            XPainter_setPen(&painter, dark);
            XPainter_drawLine(&painter, cx - 4, cy - 2, cx + 4, cy - 2);
            XPainter_drawLine(&painter, cx - 4, cy - 2, cx, cy + 3);
            XPainter_drawLine(&painter, cx + 4, cy - 2, cx, cy + 3);
        }
    }
xcombo_style_text: {}
    /* [2026-12-09 显示区白底兜底] 无条件在文本前填 Base 底（内缩 1px
       保住斜面边框）：无论样式路径画了什么（悬停面/面板底缺失），显示
       区最终底色恒为 Base 白，黑字可读。填在文本前=文本永远在底色上。
       （样式后兜底而非样式前预填：预填会被后画的深色填充覆盖——
       色标实验实证显示区色实时跟随 palette ButtonText 的活跃填充。） */
    {
        XRect bgIn = r;
        bgIn.x += 1; bgIn.y += 1;
        /* [2026-12-10 只兜底显示区] 原宽 r.width-2 会盖住右端箭头列
           （箭头块 = 右端 16px 整列，由样式/回退路径自绘）⇒ 悬停时
           base(含兜底) 与 hover(跳过兜底) 的箭头列像素不一致
           （实测 15×28=420 差异）。⇒ 宽度只到箭头列左缘。 */
        bgIn.width -= (2 + XCOMBOBOX_BUTTON_W); bgIn.height -= 2;
        /* [2026-12-10 悬停面不得被盖] 本兜底在样式绘制**之后**执行 ⇒ 无条件
           填会把 xcs_drawComboBox 刚画的编辑区悬停面（XCommonStyle.c 的
           fieldHover 分支，不透明 xcs_hoverFace）整块覆盖，悬停视觉消失
           （用户口径「悬停编辑区应点亮编辑区」，XCommonStyleHoverAlignTest
           的 comboBoxHoverWidgetWiring 以此锁）。⇒ 编辑区正处于悬停高亮时
           跳过兜底（悬停面本身不透明，不存在黑底可读性问题）；其它状态
           仍兜底保白底可读。 */
        bool fieldHovered =
            (XComboBox_hoverControl(self) == (uint32_t)XStyleSC_ComboBoxEditField) &&
            !combo->m_popupVisible;  /* 弹出态=样式 Sunken，该分支不画悬停面 */
        if (!fieldHovered && bgIn.width > 0 && bgIn.height > 0)
            XPainter_fillRect(&painter, &bgIn, base);
    }
    /* 当前项文本（部件化后列表由独立弹出视图承载，自身恒画文本）。
     * [可编辑不双绘 2026-10-27 框架根修] 对标 Qt QCommonStyle
     * CE_ComboBoxLabel（qcommonstyle.cpp:2250）：闭态文本**仅非可编辑
     * 时**绘制——`if (!cb->currentText.isEmpty() && !cb->editable)`。
     * 可编辑态的文本由**内嵌编辑框**承载（QComboBox 的 lineEdit 子控件
     * 占据编辑区并自行绘制），闭态若再画一遍即**同一位置双绘**：两串字
     * 形互相叠印、互不可读（XFontComboBox 构造即 setEditable(true)，
     * qfontcombobox.cpp:403 —— 真机/桌面截图实证：字体下拉叠印
     * 「Noto Sans」与「Noto Sans: Gurmukhi」）。本实现此前**无条件**画
     * 闭态文本 ⇒ 与内嵌编辑框双绘，即该 P1 叠印的框架根因。
     * [§B10 图标两态 2026-11-15] 当前项图标的绘制**不受 editable 约束**：
     * Qt 的 `!cb->currentIcon.isNull()` 分支（qcommonstyle.cpp:2232-2249）
     * 在文本分支之外，可编辑组合框照样画图标，只是把图标矩形涂成
     * QPalette::Base（盖住行编辑底）后居中对齐画（:2241-2243），
     * 文本区则整体右移 iconSize.width()+4（:2245-2248），行编辑框由
     * `QComboBoxPrivate::updateLineEditGeometry`（qcombobox.cpp:1262-1279）
     * 右对齐收窄到同一块余下区域。
     * 本机 Qt 6.8.3 探针（editable + 16px 红图标 + 200×30）：图标像素在
     * (10,15)、行编辑几何 x=22 w=157；无图标当前项时行编辑 x=2 w=177
     * （绝对值含 Qt 自身风格基线；X 的带原点/行编辑让位与 Qt 同构，
     * 绝对宽差 3px 是两边 chrome 基线不同，见
     * xcombo_lineEditIconInset 注记）。 */
    {
        /* [返工 P2-b 2026-11-15] CE_ComboBoxLabel 整块先裁剪到内容区
         * （qcommonstyle.cpp:2235 `p->setClipRect(editRect)`，QPainterStateSaver
         * 作用域同款）：内容区 x=2 起、右缘 = 下拉按钮左缘（宽 = 控件宽
         * −按钮区−4，与 xcombo_syncLineEditGeometry 的行编辑基准同源）；
         * 宽 <= 0（控件窄到只剩按钮区）则整块不画（Qt 空裁剪 ⇒ 无像素）。
         * 此前无裁剪：图标带与未省略的占位文本在窄控件下溢进按钮区。 */
        int textX = 6;
        int contentW = r.width - XCOMBOBOX_BUTTON_W - 4;
        if (contentW > 0) {
            XRect editClip;
            XRect_init(&editClip, 2, 0, contentW, r.height);
            XPainter_setClipRect(&painter, &editClip,
                                 XPainterClipOperation_ReplaceClip);
        }
        /* 图标先画：闭态与可编辑态共用（Qt :2232 在 editable 判定之外）。
         * [§B10 复核③ 2026-11-15] 图标带原点统一为**内容左缘 x=2**、
         * 宽 = iconSize+4——与 xcombo_syncLineEditGeometry 的行编辑让位
         * （x=2+inset）同一基准：带 [2, 2+iconSize+4) 与行编辑左缘
         * **无缝相邻**（Qt 的 iconRect 是 editRect 内左对齐
         * [editLeft, editLeft+iconSize+4)，行编辑右对齐收窄到同一
         * editRect 的余下区域 ⇒ 左缘恰在 iconRect 右缘，qcommonstyle.cpp:
         * 2229-2249 + qcombobox.cpp:1262-1279）。此前 textX=6 起带、
         * 行编辑 2+inset 起 ⇒ 同一格两处原点：图标右 2px 被子控件盖掉
         * （行编辑 paintEvent 填不透明 Base）、格左 4px 空置。
         * [返工 P2-a 二修 2026-11-15] 存在性判据 = **可解码**
         * （xcombo_itemImageAt 非空；一修误改「已设路径」已纠正）：
         * Qt 的 isNull 经 addFile → QPixmapIconEngine::isNull()
         * （qicon.cpp:453-455 / :495-497）⇒ 坏路径 isNull=true，`!cb->
         * currentIcon.isNull()` 门为假，整条图标分支（涂 Base/右移/画）
         * 都不进——与本函数「可解码」判据行为一致（实测证据见
         * xcombo_lineEditIconInset 注记）。
         * 无图标/坏路径时闭态文本维持历史左缘 6（无行编辑，不存在
         * 对齐耦合）。 */
        if (contentW > 0 &&
            combo->m_currentIndex >= 0 &&
            combo->m_currentIndex < combo->m_itemCount) {
            XImage* icon = xcombo_itemImageAt(combo, combo->m_currentIndex);
            if (icon) {
                int bandW = combo->m_iconSize + 4;
                int bandX = 2;
                if (combo->m_editable) {
                    /* Qt :2241-2242：editable 时图标矩形先涂 Base 底
                     * （行编辑框让位后露出的那块不能是按钮底色）。 */
                    XRect iconBg;
                    XRect_init(&iconBg, bandX, 0, bandW, r.height);
                    XPainter_fillRect(&painter, &iconBg,
                                      xcombo_color(combo, XPaletteColorRole_Base));
                }
                /* 居中于图标带（Qt :2243 drawItemPixmap 的 AlignCenter）；
                 * iconW 与 iconSize 不等时两侧均分，不写死 +2。 */
                XPainter_drawImage(&painter, icon,
                                   bandX + (bandW - XImage_width(icon)) / 2,
                                   (r.height - XImage_height(icon)) / 2);
                /* Qt :2245-2248：文本区右移 iconSize.width()+4。 */
                textX = bandX + bandW;
            }
        }
        if (contentW > 0 && !combo->m_editable) {
            if (combo->m_currentIndex >= 0 &&
                combo->m_currentIndex < combo->m_itemCount &&
                combo->m_items[combo->m_currentIndex]) {
                /* [Qt 对齐 2026-11-02] 闭态文本按**可用宽**省略（Qt
                   QComboBox 走 QCommonStyle CE_ComboBoxLabel → elidedText）：
                   此前直绘全文，控件被布局收窄后文字溢出画到相邻控件上
                   （窄窗下无线下拉的长 SSID 压住「扫描」钮）。 */
                {
                    const char* cur =
                        XString_toUtf8(combo->m_items[combo->m_currentIndex]);
                    const XFont* cfont = &((XWidget*)combo)->m_font;
                    int avail = r.width - textX - XCOMBOBOX_BUTTON_W - 8;
                    if (avail > 0 && cur) {
                        char elided[256];
                        /* mode 1 = Qt::ElideRight（编号已统一）。 */
                        const char* shown =
                            XCommonStyle_elideText(elided, (int)sizeof(elided),
                                                   cur, 1, avail, cfont);
                        XPainter_drawText(&painter, textX,
                                          (r.height - 14) / 2 + 12,
                                          shown, text);
                    } else {
                        XPainter_drawText(&painter, textX,
                                          (r.height - 14) / 2 + 12,
                                          cur, text);
                    }
                }
            } else if (combo->m_placeholderText &&
                       XString_toUtf8(combo->m_placeholderText) &&
                       XString_toUtf8(combo->m_placeholderText)[0]) {
                XPainter_drawText(&painter, textX, (r.height - 14) / 2 + 12,
                                  XString_toUtf8(combo->m_placeholderText),
                                  xcombo_color(combo, XPaletteColorRole_Mid));
            }
        }
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/** @brief 左键：弹出/收起切换；弹出中点击行 = 选择。 */
static void VXComboBox_mousePressEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    XMouseEvent* me;
    if (!combo || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    /* 部件化弹窗：自身点击 = 弹出/收起切换；行选择由弹出视图的
       activated 信号联动（xcombo_viewActivatedSlot）。 */
    if (combo->m_popupVisible)
        XComboBox_hidePopup_base(combo);
    else
        XComboBox_showPopup_base(combo);
    XEvent_accept(event);
}

/** @brief 鼠标移动：刷新悬停子控件（§B3），弹层打开期维持既有整块重绘。 */
static void VXComboBox_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!combo || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) return;
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    XComboBox_updateHoverControl(combo, pos.x, pos.y);
    if (!combo->m_popupVisible) return;
    XWidget_update(self);
    XEvent_ignore(event);
}

/** @brief 指针进入：按 ENTER 携带的局部坐标刷新悬停子控件（§B3）。
 *  @details 悬停主路径是悬停事件族（见 VXComboBox_event 的 HOVER_* 分支，
 *           Qt 的 QComboBox::event 亦只认 Hover*，qcombobox.cpp:
 *           3121-3126）；本槽保留为**兜底**：直接注入 ENTER 的旧测试与
 *           未合成 hover 事件的平台路径仍能更新命中（ENTER 带坐标，
 *           语义与 Qt dispatchEnterLeave 给 WA_Hover 控件补的 HoverEnter
 *           一致）。 */
static void VXComboBox_enterEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    if (!combo || !event) return;
#if XWINDOWEVENT_ON
    if (XEvent_type(event) == XEVENT_TYPE_ENTER) {
        XPoint p = XEnterEvent_position((const XEnterEvent*)event);
        XComboBox_updateHoverControl(combo, p.x, p.y);
    }
#else
    (void)event;
#endif /* XWINDOWEVENT_ON */
}

/** @brief 指针离开：清悬停子控件（对标 QComboBoxPrivate::updateHoverControl
 *         在离开时把 hoverControl 归 SC_None——Qt 侧由 HoverLeave 的
 *         (-1,-1) 位置自然落到 SC_None）。 */
static void VXComboBox_leaveEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    (void)event;
    if (!combo) return;
    XComboBox_updateHoverControl(combo, -1, -1);
}

/** @brief 事件总入口：悬停事件族 → 悬停子控件（对标 QComboBox::event 的
 *         HoverEnter/HoverLeave/HoverMove 分支，qcombobox.cpp:3121-3126：
 *         `if (const QHoverEvent *he = ...) d->updateHoverControl(
 *          he->position().toPoint());`）。
 *  @details 这是 Qt 的**唯一**悬停驱动路径（QComboBox 不重载
 *           mouseMoveEvent/enterEvent）。本框架的悬停合成器在指针移动
 *           派发上按 WA_Hover 父链扇出 HoverMove（XWidget.c
 *           xwidget_dispatchHoverMove，Qt qapplication.cpp:2788-2806），
 *           ENTER/LEAVE 链上补 HoverEnter/HoverLeave（XWindowSystemInterface.c），
 *           故指针进入内嵌行编辑后本控件仍持续收到带坐标的悬停更新。
 *           ENTER/MOUSE_MOVE 兜底槽保留（见 VXComboBox_enterEvent 注）。 */
static bool VXComboBox_event(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    if (combo && event) {
        XEventType type = XEvent_type(event);
        if (type == XEVENT_TYPE_HOVER_ENTER ||
            type == XEVENT_TYPE_HOVER_LEAVE ||
            type == XEVENT_TYPE_HOVER_MOVE) {
            XPoint pos = XHoverEvent_position((const XHoverEvent*)event);
            XComboBox_updateHoverControl(combo, pos.x, pos.y);
            XEvent_accept(event);
        } else if (type == XEVENT_TYPE_LAYOUT_DIRECTION_CHANGE) {
            /* Qt 6.8 qcombobox.cpp:3112-3120：LayoutDirectionChange /
               ApplicationLayoutDirectionChange ⇒ updateLayoutDirection +
               updateLineEditGeometry（图标让位带随方向翻转）。X 无独立
               layoutDirection 字段，内嵌编辑框几何重算即该分支的可见
               副作用；无行编辑时同步函数自身早退。 */
            xcombo_syncLineEditGeometry(combo);
        }
    }
    return XClass_Parent(XWidget, EXObject_Event,
                         bool(*)(XObject*, XEvent*))((XObject*)self, event);
}

static void VXComboBox_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XEvent_ignore(event);
    (void)self;
}

static void VXComboBox_changeEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    XEventType type;
    if (!combo || !event) return;
    type = XEvent_type(event);
    /* Qt 6.8 qcombobox.cpp:3001-3054 changeEvent 四分支：
       StyleChange ⇒ 缓存失效 + 行编辑几何 + 布局边距；
       EnabledChange ⇒ 禁用时收起弹层；
       PaletteChange ⇒ 视图容器调色板更新（X 侧以整控件重绘等价）；
       FontChange ⇒ 缓存失效 + 行编辑几何（X 无独立视图字体，整控件
       字体已由基类改值，这里补失效与几何同步）。 */
    if (type == XEVENT_TYPE_STYLE_CHANGE ||
        type == XEVENT_TYPE_FONT_CHANGE) {
        combo->m_sizeHintValid = false;
        xcombo_updateSizeHint(combo);
        xcombo_syncLineEditGeometry(combo);
    } else if (type == XEVENT_TYPE_ENABLED_CHANGE) {
        if (!XWidget_isEnabled(self) && combo->m_popupVisible)
            XComboBox_hidePopup_base(combo);
    } else if (type == XEVENT_TYPE_PALETTE_CHANGE) {
        XWidget_update(self);
    }
    XClass_Parent(XWidget, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 深拷贝：基类拷贝后复制项数组与字段。 */
static void VXComboBox_copy(XComboBox* self, const XComboBox* other)
{
    int i;
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XComboBox_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Copy,
                  void(*)(XWidget*, const XWidget*))((XWidget*)self,
                                                     (const XWidget*)other);
    XComboBox_clear(self);
    for (i = 0; i < other->m_itemCount; ++i) {
        XComboBox_addItem(self, other->m_items[i]);
        /* 分隔条标记随条目复制（m_itemSeparators 为平行数组；Qt 拷贝
           分隔条同样是空文本 + AccessibleDescriptionRole 数据）。 */
        if (other->m_itemSeparators && other->m_itemSeparators[i] &&
            self->m_itemSeparators && i < self->m_itemCount)
            self->m_itemSeparators[i] = true;
    }
    self->m_currentIndex = other->m_currentIndex;
    self->m_maxCount = other->m_maxCount;
    self->m_maxVisibleItems = other->m_maxVisibleItems;
    self->m_duplicatesEnabled = other->m_duplicatesEnabled;
    self->m_editable = other->m_editable;
    self->m_completerMode = other->m_completerMode;
    /* 补全弹层为瞬态：拷贝不继承弹层状态（对标拷贝后弹层关闭）。 */
    self->m_completionActive = false;
    self->m_completionRow = -1;
    /* §B3 悬停子控件为瞬态：拷贝不继承（与滚动条拷贝同口径）。 */
    self->m_hoverSubControl = 0;
    /* 补全 activated 索引暂存为瞬态：拷贝不继承。 */
    self->m_completerActivatedRow = -1;
    /* 根索引是模型坐标：拷贝件按全量根 (0,0) 落位（模型/视图均不随拷贝
     * 转移，沿用旧根会让镜像从别的模型坐标重建）。 */
    self->m_rootRow = 0;
    self->m_rootCol = 0;
    self->m_insertPolicy = other->m_insertPolicy;
    self->m_sizeAdjustPolicy = other->m_sizeAdjustPolicy;
    self->m_minimumContentsLength = other->m_minimumContentsLength;
    self->m_frame = other->m_frame;
    /* [P0-04] 尺寸缓存/首显位不继承：拷贝件按未显示、未计算落位
     * （弹层/显示态同为瞬态，同口径）。 */
    self->m_sizeHintValid = false;
    self->m_shownOnce = false;
    /* [§B10 复核④ 2026-11-15 / 返工 P3] 借用型校验器不跨拷贝残留：目标壳
     * 此前设过校验器（后又被删）时，残指针会在 setEditable(true) →
     * xcombo_applyValidator 接钩后首次按键被 xcombo_validatorFunc 真解引用
     * ⇒ UAF。拷贝不继承 other 的借用指针，目标壳自己的旧借用（两个字段）
     * 一并作废——m_validator 与 m_regexValidator 必须同批清，否则
     * validator() 说有、regularExpressionValidator() 说无（两读取面分叉）。
     * §validator：m_validatorObject / m_validatorTypedInstalled 两个类型化
     * 借用字段同批清（三字段共单一事实源，拷贝件不得继承借用指针）。 */
    self->m_validator = NULL;
    self->m_regexValidator = NULL;
    self->m_validatorObject = NULL;
    self->m_validatorTypedInstalled = NULL;
    /* validator()/validatorObject() 现以行编辑为事实源（qcombobox.cpp:
     * 1927-1930）⇒ 基类拷贝若把行编辑类型化校验器一并搬来，四个本壳
     * 字段清空仍会从行编辑读回借用指针（UAF 风险）。拷贝件行编辑同步
     * 清校验器。 */
    if (self->m_lineEdit)
        XLineEdit_setValidator_2(self->m_lineEdit, NULL);
    if (self->m_placeholderText && other->m_placeholderText)
        XString_assign(self->m_placeholderText, other->m_placeholderText);
    /* 文本去重基线随拷贝独立拥有（不借用 other 的缓冲）。 */
    if (self->m_lastCurrentText) {
        XClassDelete((XClass*)self->m_lastCurrentText);
        self->m_lastCurrentText = NULL;
    }
    if (other->m_lastCurrentText)
        self->m_lastCurrentText = XString_create_copy(other->m_lastCurrentText);
}

/** @brief 移动语义：基类移动后转移项数组，源对象归默认值。 */
static void VXComboBox_move(XComboBox* self, XComboBox* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XComboBox_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Move,
                  void(*)(XWidget*, XWidget*))((XWidget*)self,
                                               (XWidget*)other);
    /* 移动前必须释放目标原有的拥有条目与数组缓冲：clear 只析构条目
     * 对象，三个数组缓冲若不释放即被覆盖丢失（参照 VXLayout_move）；
     * 数据/图标平行数组须与条目数组一同转移，避免容量失配越界。 */
    XComboBox_clear(self);
    if (self->m_items) {
        XFree_System(self->m_items);
        self->m_items = NULL;
    }
    if (self->m_itemData) {
        XFree_System(self->m_itemData);
        self->m_itemData = NULL;
    }
    if (self->m_itemIcons) {
        XFree_System(self->m_itemIcons);
        self->m_itemIcons = NULL;
    }
    if (self->m_itemImages) {
        XFree_System(self->m_itemImages);
        self->m_itemImages = NULL;
    }
    if (self->m_itemSeparators) {
        XFree_System(self->m_itemSeparators);
        self->m_itemSeparators = NULL;
    }
    self->m_itemCapacity = 0;
    self->m_items = other->m_items;
    self->m_itemData = other->m_itemData;
    self->m_itemIcons = other->m_itemIcons;
    self->m_itemImages = other->m_itemImages;
    self->m_itemSeparators = other->m_itemSeparators;
    self->m_itemCount = other->m_itemCount;
    self->m_itemCapacity = other->m_itemCapacity;
    self->m_currentIndex = other->m_currentIndex;
    other->m_items = NULL;
    other->m_itemData = NULL;
    other->m_itemIcons = NULL;
    other->m_itemImages = NULL;
    other->m_itemSeparators = NULL;
    other->m_itemCount = 0;
    other->m_itemCapacity = 0;
    other->m_currentIndex = -1;
    self->m_maxCount = other->m_maxCount;
    self->m_maxVisibleItems = other->m_maxVisibleItems;
    self->m_duplicatesEnabled = other->m_duplicatesEnabled;
    self->m_editable = other->m_editable;
    self->m_completerMode = other->m_completerMode;
    /* 补全弹层为瞬态：移动后按关闭态落位（弹层窗口本身不随迁）。 */
    self->m_completionActive = false;
    self->m_completionRow = -1;
    /* §B3 悬停子控件为瞬态：不随迁，源壳归零。 */
    self->m_hoverSubControl = 0;
    other->m_hoverSubControl = 0;
    /* 补全 activated 索引暂存为瞬态：不随迁，两壳均复位。 */
    self->m_completerActivatedRow = -1;
    other->m_completerActivatedRow = -1;
    /* 文本去重基线随移动转移拥有权。 */
    if (self->m_lastCurrentText) {
        XClassDelete((XClass*)self->m_lastCurrentText);
        self->m_lastCurrentText = NULL;
    }
    self->m_lastCurrentText = other->m_lastCurrentText;
    other->m_lastCurrentText = NULL;
    /* 根索引是模型坐标：目标/源壳都按全量根 (0,0) 落位（模型/视图不随
     * 移动转移；残留旧根会让镜像从别的模型坐标重建）。 */
    self->m_rootRow = 0;
    self->m_rootCol = 0;
    other->m_rootRow = 0;
    other->m_rootCol = 0;
    self->m_insertPolicy = other->m_insertPolicy;
    self->m_sizeAdjustPolicy = other->m_sizeAdjustPolicy;
    self->m_minimumContentsLength = other->m_minimumContentsLength;
    self->m_frame = other->m_frame;
    /* [P0-04] 尺寸缓存/首显位不随迁：弹层/显示态为瞬态，同口径按
     * 未显示、未计算落位。 */
    self->m_sizeHintValid = false;
    self->m_shownOnce = false;
    /* [§B10 复核④ 2026-11-15 / 返工 P3] 借用型校验器不随迁：目标壳旧借用
     * 作废（理由同 VXComboBox_copy 注记——残指针接钩即 UAF），源壳同步
     * 清零（源壳已按缺省态归位，不得留悬垂借用）；m_validator 与
     * m_regexValidator 两个借用字段同批清（两读取面不得分叉）。
     * §validator：m_validatorObject / m_validatorTypedInstalled 两个类型化
     * 借用字段在目标与源壳都同批清（四字段共单一事实源，move 不转移借用）。 */
    self->m_validator = NULL;
    self->m_regexValidator = NULL;
    self->m_validatorObject = NULL;
    self->m_validatorTypedInstalled = NULL;
    other->m_validator = NULL;
    other->m_regexValidator = NULL;
    other->m_validatorObject = NULL;
    other->m_validatorTypedInstalled = NULL;
    /* move 同 copy：行编辑是 validator() 的事实源，目标/源壳行编辑上的
     * 类型化校验器都不随迁（借用指针不得跨壳残留）。 */
    if (self->m_lineEdit)
        XLineEdit_setValidator_2(self->m_lineEdit, NULL);
    if (other->m_lineEdit)
        XLineEdit_setValidator_2(other->m_lineEdit, NULL);
    if (self->m_placeholderText)
        XClassDelete((XClass*)self->m_placeholderText);
    self->m_placeholderText = other->m_placeholderText;
    other->m_placeholderText = XString_create();
    other->m_maxCount = 2147483647;
    other->m_maxVisibleItems = 10;
    other->m_duplicatesEnabled = false;
    other->m_editable = false;
    other->m_completerMode = false;
    other->m_completionActive = false;
    other->m_completionRow = -1;
    other->m_insertPolicy = (uint8_t)XComboBoxInsertPolicy_InsertAtBottom;
    other->m_sizeAdjustPolicy =
        (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow;
    other->m_frame = true;
    other->m_sizeHintValid = false;
    other->m_shownOnce = false;
    /* m_placeholderText 已转移并重建。 */
}

/* ==================== 延迟抓取定时器（参照 XMenu） ==================== */

/** @brief 弹出后的延迟抓取定时器：窗口映射完成后执行平台 XGrabPointer，
 *  使点击弹窗外部的按键都送达弹窗（模态关闭）。 */
static void VXComboBox_timerEvent(XObject* object, XTimerEvent* event)
{
    XComboBox* self = (XComboBox*)object;
    XTimerId id;
    XWindow* handle;

    if (self && event &&
        XTimerEvent_timerId(event) == self->m_grabTimer) {
        id = self->m_grabTimer;
        self->m_grabTimer = XTIMER_INVALID_ID;
        XObject_killTimer((XObject*)self, id);
        /* 弹窗可能在定时器触发前已被收起：仅在仍弹出时启用平台抓取。 */
        if (self->m_popupVisible && self->m_popupView) {
            handle = XWidget_windowHandle((XWidget*)self->m_popupView);
            if (handle) {
                XWindow_setMouseGrabEnabled(handle, true);
                /* 对标 Qt 弹层双抓取（grabForPopup：鼠标+键盘成对）：
                   平台 XGrabKeyboard 需窗口完成映射，与 XGrabPointer
                   同在此延迟点执行；Esc/方向键由此直达弹层。 */
                XWindow_setKeyboardGrabEnabled(handle, true);
            }
        }
        XEvent_accept((XEvent*)event);
        return;
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))(object, event);
}

/* ==================== 生命周期 ==================== */

static void VXComboBox_deinit(XComboBox* self)
{
    int i;
    if (!self) return;
    /* 先解除弹窗模态抓取（内部引用弹窗指针，须先于删除视图执行）。 */
    xcombo_releaseGrab(self);
    /* 断开外部模型的信号连接（模型可能比组合框活得久；连接表挂在发送者
     * 一侧，接收者析构不会自动摘除 —— 必须在析构期显式 disconnect）。 */
    xcombo_detachModelSignals(self);
    /* 行编辑框为组合框所有（setEditable/setLineEdit 契约「组合框销毁时
       释放」；父链不代删子控件——XTextEdit m_editor 同款显式删除）。 */
    if (self->m_lineEdit) {
        XClassDelete((XClass*)self->m_lineEdit);
        self->m_lineEdit = NULL;
    }
    if (self->m_placeholderText) {
        XClassDelete((XClass*)self->m_placeholderText);
        self->m_placeholderText = NULL;
    }
    if (self->m_lastCurrentText) {
        XClassDelete((XClass*)self->m_lastCurrentText);
        self->m_lastCurrentText = NULL;
    }
    if (self->m_popupView) {
        XClassDelete((XClass*)self->m_popupView);
        self->m_popupView = NULL;
    }
    if (self->m_model) {
        /* 外部 setModel 安装的模型为借用（Qt 同），只释放内部懒创建的。 */
        if (self->m_modelOwned)
            XClassDelete((XClass*)self->m_model);
        self->m_model = NULL;
        self->m_modelOwned = false;
    }
    for (i = 0; i < self->m_itemCount; ++i) {
        if (self->m_items[i]) XClassDelete((XClass*)self->m_items[i]);
        if (self->m_itemData && self->m_itemData[i])
            XClassDelete((XClass*)self->m_itemData[i]);
        if (self->m_itemIcons && self->m_itemIcons[i])
            XClassDelete((XClass*)self->m_itemIcons[i]);
        if (self->m_itemImages && self->m_itemImages[i])
            XClassDelete((XClass*)self->m_itemImages[i]);
        self->m_items[i] = NULL;
    }
    if (self->m_items) {
        XFree_System(self->m_items);
        self->m_items = NULL;
    }
    if (self->m_itemData) {
        XFree_System(self->m_itemData);
        self->m_itemData = NULL;
    }
    if (self->m_itemIcons) {
        XFree_System(self->m_itemIcons);
        self->m_itemIcons = NULL;
    }
    if (self->m_itemImages) {
        XFree_System(self->m_itemImages);
        self->m_itemImages = NULL;
    }
    if (self->m_itemSeparators) {
        XFree_System(self->m_itemSeparators);
        self->m_itemSeparators = NULL;
    }
    self->m_itemCount = 0;
    self->m_itemCapacity = 0;
    /* [返工 P3 2026-11-15] 借用指针不随对象入土：行编辑已删，两借用字段
     * 若残留会在复用/审计排错时伪装成活引用；显式归零与 setEditable(false)
     * 同口径——对象全生命周期路径（init/设/清/拷/移/deinit）无悬垂借用。 */
    self->m_validator = NULL;
    self->m_regexValidator = NULL;
    /* §validator：类型化借用字段同批归零（deinit 路径无悬垂借用）。 */
    self->m_validatorObject = NULL;
    self->m_validatorTypedInstalled = NULL;
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

/** @brief 键盘：Up/Down/Home/End 改当前项（对标 QComboBox 键盘导航；
 *  可编辑模式下焦点在内嵌编辑框，本路径仅服务非编辑焦点）。 */
static void xcombo_emitActivatedPair(XComboBox* self, int index);

/** @brief 从 index 起沿 step 方向找可停留条目（跳过分隔条）。
 * @details 对标 Qt：分隔条的模型 flags 无 ItemIsEnabled/ItemIsSelectable，
 *          键盘/滚轮导航不会停在分隔条上（QComboBox 键盘路径经视图的
 *          可选中判定）。越界返回 -1。 */
static int xcombo_nextSelectable(const XComboBox* self, int index, int step)
{
    if (!self || step == 0) return -1;
    while (index >= 0 && index < self->m_itemCount) {
        if (!self->m_itemSeparators || !self->m_itemSeparators[index])
            return index;
        index += step;
    }
    return -1;
}

/* [滚轮换项 2026-10-07] 非编辑态且弹层未开时，按滚轮角度从当前项向上/
   下找下一个可用项（跳过禁用项由条目模型无禁用位而退化为相邻项直达），
   setCurrentIndex 后走既有 xcombo_emitActivatedPair；事件 accept。 */
static void VXComboBox_wheelEvent(XWidget* self, XEvent* event)
{
    XComboBox* cb = (XComboBox*)self;
    XWheelEvent* we;
    XPoint delta;
    int dy;
    int steps;
    int index;
    int count;
    if (!cb || !event || XEvent_type(event) != XEVENT_TYPE_WHEEL) return;
    if (cb->m_popupVisible || cb->m_editable) {
        XClass_Parent(XWidget, EXWidget_WheelEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    count = XComboBox_count(cb);
    if (count <= 0) {
        XEvent_accept(event);
        return;
    }
    we = (XWheelEvent*)event;
    delta = XWheelEvent_angleDelta(we);
    dy = (delta.y != 0) ? delta.y : delta.x;
    steps = (dy > 0) ? -1 : ((dy < 0) ? 1 : 0); /* 上滚=前一项（同 Qt）。 */
    if (steps == 0) {
        XEvent_accept(event);
        return;
    }
    index = XComboBox_currentIndex(cb);
    if (index < 0) index = 0;
    else {
        index += steps;
        if (index < 0) index = 0;
        if (index > count - 1) index = count - 1;
    }
    index = xcombo_nextSelectable(cb, index, steps);
    if (index < 0) {
        XEvent_accept(event);
        return;
    }
    if (index != XComboBox_currentIndex(cb)) {
        XComboBox_setCurrentIndex(cb, index);
        xcombo_emitActivatedPair(cb, index);
    }
    XEvent_accept(event);
}

static void VXComboBox_keyPressEvent(XWidget* self, XEvent* event)
{
    XComboBox* combo = (XComboBox*)self;
    XKeyEvent* ke;
    int key;
    int idx;
    int count;
    if (!combo || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    if (combo->m_editable) { XEvent_ignore(event); return; }
    ke = (XKeyEvent*)event;
    key = ke->m_key;
    idx = XComboBox_currentIndex(combo);
    count = XComboBox_count(combo);
    if (key == (int)XKey_Up) {
        int next = xcombo_nextSelectable(combo, idx < 0 ? 0 : idx - 1, -1);
        if (next >= 0 && next != idx) {
            XComboBox_setCurrentIndex(combo, next);
            /* Qt 6.8 qcombobox.cpp:3357-3360：键盘导航改当前项后
               `d->emitActivated(d->currentIndex)` ⇒ activated(int) 与
               textActivated(QString) 成对发射（旧实现只改索引不发）。 */
            xcombo_emitActivatedPair(combo, next);
        }
    } else if (key == (int)XKey_Down) {
        int next = xcombo_nextSelectable(combo,
                                         idx < 0 ? 0 : idx + 1, 1);
        if (next >= 0 && next != idx) {
            XComboBox_setCurrentIndex(combo, next);
            xcombo_emitActivatedPair(combo, next);
        }
    } else if (key == (int)XKey_Home && count > 0) {
        int next = xcombo_nextSelectable(combo, 0, 1);
        if (next >= 0 && next != idx) {
            XComboBox_setCurrentIndex(combo, next);
            xcombo_emitActivatedPair(combo, next);
        }
    } else if (key == (int)XKey_End && count > 0) {
        int next = xcombo_nextSelectable(combo, count - 1, -1);
        if (next >= 0 && next != idx) {
            XComboBox_setCurrentIndex(combo, next);
            xcombo_emitActivatedPair(combo, next);
        }
    } else {
        XEvent_ignore(event);
        return;
    }
    XEvent_accept(event);
}

/* update 函数定义在后段，此处先声明供槽桥接调用。 */
static void xcombo_updateSizeHint(XComboBox* self);

/* SizeHint 虚槽桥接（对标 Qt 的 sizeHint 虚函数）：先按当前内容
   重算缓存，再读回，等价「查询时重算」语义。 */
static XSize VXComboBox_sizeHintSlot(const XWidget* self);
static XSize VXComboBox_minimumSizeHintSlot(const XWidget* self);

static XSize VXComboBox_sizeHintSlot(const XWidget* self)
{
    if (!self) { XSize out; XSize_init(&out, -1, -1); return out; }
    xcombo_updateSizeHint((XComboBox*)self);
    return XClass_Parent(XWidget, EXWidget_SizeHint,
                         XSize (*)(const XWidget*))(self);
}

static XSize VXComboBox_minimumSizeHintSlot(const XWidget* self)
{
    if (!self) { XSize out; XSize_init(&out, -1, -1); return out; }
    xcombo_updateSizeHint((XComboBox*)self);
    return XClass_Parent(XWidget, EXWidget_MinimumSizeHint,
                         XSize (*)(const XWidget*))(self);
}

/** @brief 输入法查询虚槽（对标 QComboBox::inputMethodQuery，
 *  qcombobox.cpp:3472-3487）：可编辑且有行编辑时**整类查询**转发行编辑，
 *  否则回落基类控件（Qt 的 `d->lineEdit ? ... : QWidget::inputMethodQuery`）。
 *  此前 X 只有公开的 XString 简化入口（恒回文本、不在虚表），平台输入法
 *  路径取不到光标/环绕文本等真实属性。 */
#if XINPUTMETHOD_ON
static XVariant* VXComboBox_inputMethodQuery(const XWidget* self,
                                             XInputMethodQuery query)
{
    XComboBox* combo = (XComboBox*)self;
    if (combo && combo->m_editable && combo->m_lineEdit)
        return XWidget_inputMethodQuery_base(
            (const XWidget*)combo->m_lineEdit, query);
    /* 回落**基类实现**：不能调公开的 _base 入口（它再查同一虚槽 ⇒ 对
     * 组合框自身无限递归，本批实锤 SIGSEGV）。XClass_Parent 直取父类
     * 槽，与 XAbstractItemView 同款写法。 */
    return XClass_Parent(XWidget, EXWidget_InputMethodQuery,
                         XWidgetInputMethodQuerySlot)(self, query);
}
#endif /* XINPUTMETHOD_ON */

XVtable* XComboBox_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XComboBox)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXComboBox_sizeHintSlot);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXComboBox_minimumSizeHintSlot);

    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXComboBox_paintEvent);
    /* [P0-04] AdjustToContentsOnFirstShow 首显失效一次尺寸缓存。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ShowEvent, VXComboBox_showEvent);
    /* §B10：尺寸变化 ↔ 内嵌行编辑几何（对标 QComboBox::resizeEvent）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VXComboBox_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VXComboBox_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VXComboBox_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent, VXComboBox_mouseReleaseEvent);
    /* §B3 悬停子控件：悬停事件族是主路径（Qt QComboBox::event 的
     * HoverEnter/Leave/Move 分支，qcombobox.cpp:3121-3126）；ENTER/LEAVE
     * 是本框架的无 hover 合成平台的兜底。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXComboBox_event);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_EnterEvent, VXComboBox_enterEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_LeaveEvent, VXComboBox_leaveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent, VXComboBox_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent, VXComboBox_keyPressEvent);
#if XINPUTMETHOD_ON
    /* 输入法查询虚槽：按 query 分派，行编辑优先（qcombobox.cpp:3472-3487）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodQuery,
                             VXComboBox_inputMethodQuery);
#endif /* XINPUTMETHOD_ON */
    /* [滚轮换项 2026-10-07] 对标 QComboBox::wheelEvent（弹层未开且非
     * 编辑态时按 angleDelta 移动当前项并发射 activated；SH_ComboBox_
     * AllowWheelScrolling 在 QCommonStyle 缺省 true）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent, VXComboBox_wheelEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXComboBox_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXComboBox_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXComboBox_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXComboBox_deinit);
    /* [Qt 对齐 2026-11-11] 弹层宽度虚槽缺省实现（宽同控件；
     * XFontComboBox 重载为 min(宽×5/3, 屏宽)）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXComboBox_PopupWidth,
                             VXComboBox_popupWidth);

    return XVTABLE_DEFAULT;
}

void XComboBox_init(XComboBox* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWidget_init((XWidget*)self, parent, flags);
    XClassSetVtable(self, XComboBox);

    self->m_items = NULL;
    self->m_itemData = NULL;
    self->m_itemIcons = NULL;
    self->m_itemSeparators = NULL;
    self->m_itemCount = 0;
    self->m_itemCapacity = 0;
    self->m_currentIndex = -1;
    self->m_maxCount = 2147483647;
    self->m_maxVisibleItems = 10;
    self->m_iconSize = 16;
    self->m_duplicatesEnabled = false;
    self->m_editable = false;
    self->m_lineEdit = NULL;
    self->m_completerMode = false;
    self->m_completionActive = false;
    self->m_completionRow = -1;
    self->m_insertPolicy = (uint8_t)XComboBoxInsertPolicy_InsertAtBottom;
    /* [P0-04 Qt 对齐] 缺省 AdjustToContentsOnFirstShow（Qt
     * qcombobox_p.h:396）——尺寸提示缓存化后首显冻结；此前误取
     * AdjustToContents（内容驱动）导致运行期重填不收口。 */
    self->m_sizeAdjustPolicy =
        (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow;
    self->m_minimumContentsLength = 0;
    self->m_frame = true;
    self->m_placeholderText = XString_create();
    self->m_popupVisible = false;
    self->m_popupView = NULL;
    self->m_model = NULL;
    self->m_modelOwned = false;
    self->m_modelColumn = 0;
    self->m_rootRow = 0;
    self->m_rootCol = 0;
    self->m_validator = NULL;
    self->m_regexValidator = NULL;   /* §B10 尾部字段（借用，显式归零）。 */
    self->m_validatorObject = NULL;  /* §validator 尾部字段（借用，显式归零）。 */
    self->m_validatorTypedInstalled = NULL; /* §validator 身份快照，显式归零。 */
    self->m_itemImages = NULL;
    self->m_grabTimer = XTIMER_INVALID_ID;
    self->m_savedHeight = 0;
    /* [P0-04] 尺寸缓存态：未计算/未显示（XMemset 归零后的显式表达）。 */
    self->m_sizeHintValid = false;
    self->m_shownOnce = false;
    self->m_hintFontProbe = 0;
    /* §B3 悬停子控件（XMemset 已归零；按结构体新增字段一律显式清零的
     * 纪律再点一次名）。 */
    self->m_hoverSubControl = 0;
    /* 补全 activated 索引暂存（瞬态）：-1=无索引载荷。 */
    self->m_completerActivatedRow = -1;
    self->m_lastCurrentText = NULL; /* currentTextChanged 去重基线。 */
    /* 悬停外观 opt-in：绘制按 State_MouseOver 出悬停高亮，ENTER/
     * LEAVE 须标脏自矩形（对标 Qt polish 的 WA_Hover 收口）。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_Hover, true);
}

XComboBox* XComboBox_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags)
{
    XComboBox* self = (XComboBox*)XMemory_malloc(sizeof(XComboBox), memory);
    if (!self) return NULL;
    XComboBox_init(self, parent, flags);
    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 项管理 ==================== */

int XComboBox_count(const XComboBox* self) { return xcombo_countInternal(self); }
int XComboBox_maxCount(const XComboBox* self) { return self ? self->m_maxCount : 0; }

void XComboBox_setMaxCount(XComboBox* self, int max)
{
    if (!self || max < 0) return;
    self->m_maxCount = max;
    while (self->m_itemCount > max) XComboBox_removeItem(self, self->m_itemCount - 1);
}

int XComboBox_maxVisibleItems(const XComboBox* self)
{
    return self ? self->m_maxVisibleItems : 10;
}
void XComboBox_setMaxVisibleItems(XComboBox* self, int maxItems)
{
    /* [2026-11-23 B28 一致复核] Qt 只拒**负值**、**0 合法**：
     * qcombobox.cpp:1478-1487 `if (maxItems < 0) { qWarning(... must be
     * >= 0); return; } d->maxVisibleItems = maxItems;`（本机 Qt 6.8.3
     * 探针：set(5) 后 set(0) ⇒ maxVisibleItems()==0）。0 的弹层效果按
     * Qt 弹层高度循环（qcombobox.cpp:2677-2685：先计一行再判
     * `count >= maxVisibleItems` break）⇒ 仍有 1 行，故弹层行数在
     * 消费点做下限 1 钳制（见 XComboBox_showPopup_base）。 */
    if (self && maxItems >= 0) self->m_maxVisibleItems = maxItems;
}
bool XComboBox_duplicatesEnabled(const XComboBox* self)
{
    return self ? self->m_duplicatesEnabled : false;
}
void XComboBox_setDuplicatesEnabled(XComboBox* self, bool enable)
{
    if (self) self->m_duplicatesEnabled = enable;
}
void XComboBox_setFrame(XComboBox* self, bool on)
{
    /* 对标 QComboBox::setFrame：同值早退，变化后请求重绘（qcombobox.cpp
     * setFrame 的 `if (d->frame == frame) return; ... update();`）。 */
    if (!self || self->m_frame == on) return;
    self->m_frame = on;
    XWidget_update((XWidget*)self);
}
bool XComboBox_hasFrame(const XComboBox* self) { return self ? self->m_frame : true; }
int XComboBox_insertPolicy(const XComboBox* self)
{
    return self ? self->m_insertPolicy : XComboBoxInsertPolicy_InsertAtBottom;
}
void XComboBox_setInsertPolicy(XComboBox* self, int policy)
{
    if (self && policy >= 0 && policy <= 6) self->m_insertPolicy = (uint8_t)policy;
}
int XComboBox_sizeAdjustPolicy(const XComboBox* self)
{
    /* §B10：NULL 兜底与 init 缺省同档（AdjustToContentsOnFirstShow，
     * qcombobox_p.h:396）——此前 NULL 回 AdjustToContents，与实例缺省
     * 不一致（NULL 入参不该报出另一套口径）。 */
    return self ? self->m_sizeAdjustPolicy
                : XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow;
}
static void xcombo_updateSizeHint(XComboBox* self);

void XComboBox_setSizeAdjustPolicy(XComboBox* self, int policy)
{
    if (self && policy >= 0 && policy <= 2) {
        if (policy == (int)self->m_sizeAdjustPolicy) return; /* Qt 同值早退。 */
        self->m_sizeAdjustPolicy = (uint8_t)policy;
        /* [P0-04 Qt 对齐] 策略切换即失效重算（qcombobox.cpp:1617-1625：
         * d->sizeHint = QSize(); adjustComboBoxSize(); updateGeometry()）。 */
        self->m_sizeHintValid = false;
        xcombo_updateSizeHint(self); /* [sizeHint] 策略参与几何后随刷新。 */
    }
}
int XComboBox_minimumContentsLength(const XComboBox* self)
{
    return self ? self->m_minimumContentsLength : 0;
}
void XComboBox_setMinimumContentsLength(XComboBox* self, int characters)
{
    if (!self || characters < 0 ||
        characters == self->m_minimumContentsLength)
        return;
    self->m_minimumContentsLength = characters;
    /* [P0-04 Qt 对齐] 仅内容驱动两档随 mcl 重算（qcombobox.cpp:1650-1661
     * 的 `AdjustToContents || AdjustToMinimumContentsLengthWithIcon` 闸）；
     * OnFirstShow 档维持冻结（mcl 只参与下一次重算）。 */
    if (self->m_sizeAdjustPolicy ==
            (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContents ||
        self->m_sizeAdjustPolicy ==
            (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToMinimumContentsLengthWithIcon) {
        self->m_sizeHintValid = false;
        xcombo_updateSizeHint(self); /* [sizeHint]。 */
    }
}
XString* XComboBox_placeholderText(const XComboBox* self)
{
    if (!self || !self->m_placeholderText) return NULL;
    return XString_create_copy(self->m_placeholderText);
}
const char* XComboBox_placeholderText_2(const XComboBox* self)
{
    const char* text;
    if (!self || !self->m_placeholderText) return "";
    text = XString_toUtf8(self->m_placeholderText);
    return (text && text[0]) ? text : "";
}
/** @brief setPlaceholderText 两重载共用实现（Qt 6.8 qcombobox.cpp:
 *  1710-1725 逐句对齐）：
 *  ① 同值早退（QString 等值比较）；
 *  ② currentIndex()==-1：新占位为空 ⇒ setCurrentIndex(0)（清空占位即
 *     退出占位态，首个条目自动落地）；非空 ⇒ 只 update()，**不重算
 *     sizeHint**（Qt 的 update() 只标脏重绘）；
 *  ③ currentIndex()!=-1：updateGeometry()（尺寸约束可能变，Qt 同）。
 *  X 侧 updateGeometry 经 XWidget_updateGeometry 通知布局，并在重算档
 *  失效 sizeHint 缓存（对标 Qt FontChange/StyleChange 的缓存失效口径）。 */
static void xcombo_setPlaceholderTextImpl(XComboBox* self, const char* text)
{
    const char* old;
    const char* value = text ? text : "";
    if (!self) return;
    if (!self->m_placeholderText)
        self->m_placeholderText = XString_create();
    old = self->m_placeholderText
              ? XString_toUtf8(self->m_placeholderText) : NULL;
    if (!old) old = "";
    if (XStrcmp(old, value) == 0) return; /* 同值早退。 */
    if (self->m_placeholderText)
        XString_assign_utf8(self->m_placeholderText, value);
    if (XComboBox_currentIndex(self) == -1) {
        if (!value[0])
            XComboBox_setCurrentIndex(self, 0);
        else
            XWidget_update((XWidget*)self); /* 非空占位只重绘。 */
    } else {
        self->m_sizeHintValid = false;
        xcombo_updateSizeHint(self);
        XWidget_updateGeometry((XWidget*)self);
        XWidget_update((XWidget*)self);
    }
}
void XComboBox_setPlaceholderText(XComboBox* self, const XString* placeholderText)
{
    xcombo_setPlaceholderTextImpl(
        self, placeholderText ? XString_toUtf8(placeholderText) : NULL);
}
void XComboBox_setPlaceholderText_2(XComboBox* self, const char* placeholderText)
{
    xcombo_setPlaceholderTextImpl(self, placeholderText);
}
bool XComboBox_isEditable(const XComboBox* self)
{
    return self ? self->m_editable : false;
}

/* ==================== 可编辑补全与插入策略 ==================== */
/*
 * 对标 Qt 6.8 QComboBox 可编辑路径：
 * - 补全：QCompleter PopupCompletion 子集——输入前缀过滤弹层（复用
 *   下拉弹层，XListView 行隐藏承载过滤），Enter 采纳、Esc 收起不改
 *   文本、Up/Down/PageUp/PageDown 移动高亮；
 * - 插入策略：QComboBoxPrivate::returnPressed（Enter 结算 insertPolicy）
 *   与 QComboBoxPrivate::editingFinished（失焦/Enter 后置同步命中项）。
 */

/** @brief ASCII 字母小写折叠（UTF-8 其余字节原样；UTF-8 自同步保证
 *  字节级前缀比较等价字符级，仅大小写折叠限 ASCII，对标 QCompleter
 *  默认 CaseInsensitive 的简化承载）。 */
static char xcombo_asciiLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/** @brief 大小写不敏感前缀匹配：item 以 prefix（UTF-8）开头返回 true。 */
static bool xcombo_prefixMatchUtf8(const char* item, const char* prefix)
{
    size_t i;
    if (!item || !prefix) return false;
    for (i = 0; prefix[i]; ++i) {
        if (item[i] == '\0') return false;
        if (xcombo_asciiLower(item[i]) != xcombo_asciiLower(prefix[i]))
            return false;
    }
    return true;
}

/** @brief 大小写不敏感 UTF-8 相等（对标 completer 情形 matchFlags 的
 *  MatchFixedString|CaseInsensitive；completer 关闭时走 findText 大小写
 *  敏感路径，见 xcombo_findTextMatch）。 */
static bool xcombo_equalsInsensitiveUtf8(const char* a, const char* b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        if (xcombo_asciiLower(*a) != xcombo_asciiLower(*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

/** @brief 大小写不敏感比较 a < b（对标 InsertAlphabetically 的
 *  text.toLower() < itemText(i).toLower()）。
 * @note  Qt 侧 toLower() 比较是 UTF-16 码点序：ASCII 折叠大小写后按
 *  码点比；非 ASCII（如中文）无大小写，按码点比。UTF-8 的自同步编码
 *  保证无符号字节序 == 码点序，故非 ASCII 字节须以 unsigned char 比较
 *  （原实现按有符号 char，>=0x80 字节为负，中文恒排 ASCII 之前，且
 *  前缀分支返回值颠倒——"ab" vs "abc" 误判 a 不小于 b，顺序错插）。 */
static bool xcombo_lessInsensitiveUtf8(const char* a, const char* b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char la = (unsigned char)xcombo_asciiLower(*a);
        unsigned char lb = (unsigned char)xcombo_asciiLower(*b);
        if (la != lb) return la < lb;
        ++a;
        ++b;
    }
    return *b != '\0'; /* a 为 b 真前缀时 a < b；全等返回 false。 */
}

/** @brief 编辑结束查找：补全开启时按**补全器自身的 caseSensitivity**
 *  （对标 Qt `QComboBox::matchFlags()`：
 *  `completer() && completer()->caseSensitivity()==Qt::CaseInsensitive
 *  ? Qt::MatchContains|Qt::MatchCaseInsensitive :
 *  Qt::MatchContains|Qt::MatchCaseSensitive`），否则沿用 findText 的
 *  大小写敏感语义。旧实现恒不敏感 ⇒ 大小写敏感补全器会把大小写不同的
 *  条目错认成采纳目标。 */
static int xcombo_findTextMatch(const XComboBox* self, const char* text)
{
    int i;
    XChar_CaseSensitivity cs;
    if (!self || !text) return -1;
    if (!self->m_completerMode) return XComboBox_findText_2(self, text);
    /* 内建前缀过滤（无显式补全器）沿用既有不敏感口径；装了显式补全器
       才按其 caseSensitivity 取值（Qt matchFlags 同款）。 */
    cs = XChar_CaseInsensitive;
#if XTABLEWIDGET_ON
    {
        XCompleter* comp = XComboBox_completer(self);
        if (comp) cs = XCompleter_caseSensitivity(comp);
    }
#endif /* XTABLEWIDGET_ON */
    /* 〔SP-03〕搜索域取根下可见行数。 */
    for (i = 0; i < xcombo_countInternal(self); ++i) {
        if (!self->m_items[i]) continue;
        if (cs == XChar_CaseInsensitive
                ? xcombo_equalsInsensitiveUtf8(XString_toUtf8(self->m_items[i]),
                                               text)
                : XStrcmp(XString_toUtf8(self->m_items[i]) ?
                              XString_toUtf8(self->m_items[i]) : "", text) == 0)
            return i;
    }
    return -1;
}

/** @brief 发射既有 activated(int) + textActivated(const char*) 信号对
 *  （对标 QComboBoxPrivate::emitActivated）。 */
static void xcombo_emitActivatedPair(XComboBox* self, int index)
{
    xcombo_emitInt(self, (size_t)XComboBox_activated_signal(self, index),
                   index);
    xcombo_emitText(self,
                    (size_t)XComboBox_textActivated_signal(
                        self, XComboBox_itemText_2(self, index)),
                    XComboBox_itemText_2(self, index));
}

/* ==================== 内容尺寸提示（[sizeHint 2026-10-07]） ====================
   对标 QComboBox::sizeHint（qcombobox.cpp:2518）：逐项字体测宽取最大值
   （AdjustToMinimumContentsLengthWithIcon 档按 minimumContentsLength 字
   符宽与最长项取大），拼按钮/边距后经风格 sizeFromContents(CT_ComboBox)
   收口；m_sizeAdjustPolicy/m_minimumContentsLength 自此参与几何（此前为
   纯存储）。AddItem/RemoveItem/SetItemText/策略变更处经
   xcombo_updateSizeHint 刷新存储位。 */

/** @brief 尺寸缓存字体指纹探针（非空多字形；度量 O(1)，见
 *  m_hintFontProbe 注记）。 */
#define XCOMBO_HINT_PROBE "mxX9_组合框"

/** @brief 按 Qt `recomputeSizeHint` 的**单枚缓存**口径算内容宽。
 * @details 与 Qt qcombobox.cpp:347-390 逐句同构：`forSizeHint` 即 Qt 的
 *          `&sh == &sizeHint`（sizeHint 本体 vs minimumSizeHint），两处
 *          唯一的差别在项宽循环的进入条件
 *          `if (forSizeHint || minimumContentsLength == 0)`（:357）。
 * @param self 目标控件。
 * @param forSizeHint true=算 sizeHint 的内容宽；false=算 minimumSizeHint。
 * @param hasIcon 输出：是否按「有图标」布局（决定最小高与 mcl 的图标加成）。
 * @return 内容宽（未含风格 sizeFromContents 的按钮/边距）。
 */
static int xcombo_contentWidth(const XComboBox* self, bool forSizeHint,
                               bool* hasIcon)
{
    const XFont* font;
    const char* placeholder;
    int width = 0;
    int i;
    bool icon = (self->m_sizeAdjustPolicy ==
                 (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToMinimumContentsLengthWithIcon);
    if (hasIcon) *hasIcon = icon;
    font = &((const XWidget*)self)->m_font;
    /* Qt :357-372：项宽只在 sizeHint 或 mcl==0 时统计；且 switch 内
     * **只有 AdjustToContents / OnFirstShow 两档**有体——7×'x' 空基线
     * 与项宽循环都属这两档；mcl 档（AdjustToMinimumContentsLengthWithIcon）
     * case 体为空（Qt :374 `;`）⇒ 该档两枚提示**既无空基线也不量项文本**
     * （2026-11-15 复核②：此前空基线放在 switch 外对三档全生效、
     * minHint+mcl==0 时项文本也被计入，两处均为偏差）。 */
    if (forSizeHint || self->m_minimumContentsLength == 0) {
        if (self->m_sizeAdjustPolicy ==
            (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToMinimumContentsLengthWithIcon) {
            /* Qt :374 case 体为空：文本宽保持 0，hasIcon 维持初值真。 */
        } else if (xcombo_countInternal(self) == 0) {
            /* [P0-89] 空列表基线 7×'x'（Qt :361-364，仅内容两档）。 */
            char probe[2] = { 'x', '\0' };
            width = 7 * XPainter_textWidth(font, probe);
        } else {
            /* 〔SP-03〕量项宽的行域取根下可见行数。 */
            for (i = 0; i < xcombo_countInternal(self); ++i) {
                const char* text = self->m_items[i]
                    ? XString_toUtf8(self->m_items[i]) : NULL;
                const char* iconPath =
                    (self->m_itemIcons && self->m_itemIcons[i])
                        ? XString_toUtf8(self->m_itemIcons[i]) : NULL;
                int w = text ? XPainter_textWidth(font, text) : 0;
                /* [P3-56] 带图标条目宽 += iconSize.width()+4（Qt :357-364）。 */
                if (iconPath && iconPath[0]) {
                    icon = true;
                    w += self->m_iconSize + 4;
                }
                if (w > width) width = w;
            }
            if (hasIcon) *hasIcon = icon;
        }
    } else {
        /* Qt :373-375：不统计项宽时只探「有没有图标」（走 hasIcon 布局）。 */
        for (i = 0; i < self->m_itemCount && !icon; ++i)
            icon = (self->m_itemIcons && self->m_itemIcons[i] &&
                    XString_toUtf8(self->m_itemIcons[i]) &&
                    XString_toUtf8(self->m_itemIcons[i])[0]);
        if (hasIcon) *hasIcon = icon;
    }
    /* Qt :376-378：mcl 底宽（字符基准 'X'），有图标再加 iconSize.width()+4。
     * 在两项宽分支**之外** ⇒ 两枚提示都吃。 */
    if (self->m_minimumContentsLength > 0) {
        char probe[2] = { 'X', '\0' };
        int mclW = XPainter_textWidth(font, probe) * self->m_minimumContentsLength;
        if (icon) mclW += self->m_iconSize + 4;
        if (mclW > width) width = mclW;
    }
    /* Qt :380-382：placeholder 宽并入（同样在分支之外）。 */
    placeholder = self->m_placeholderText
        ? XString_toUtf8(self->m_placeholderText) : NULL;
    if (placeholder && placeholder[0]) {
        int pw = XPainter_textWidth(font, placeholder);
        if (pw > width) width = pw;
    }
    return width;
}

/** @brief 把内容宽/高经风格 sizeFromContents(CT_ComboBox) 收口成设备尺寸。
 * @param style 样式对象（调用方预算好并复用；XWidget_style 在缺省样式缺席
 *              时会**惰性创建**它，每轮重复取会多走一次首次分配路径）。
 * @param frame 是否画边框（Qt initStyleOption 同步 option->frame）。
 * @param contentW 内容宽（xcombo_contentWidth 的返回值）。
 * @param contentH 内容高。
 * @return 收口后的尺寸（含按钮区/边框/内边距）。 */
static XSize xcombo_finishSize(XStyle* style, bool frame,
                               int contentW, int contentH)
{
    XStyleOption opt;
    XSize content;
    XStyleOption_init(&opt, XStyleCT_ComboBox);
    /* [P3-55] frame 参与内容尺寸：XCommonStyle 的 CT_ComboBox 分支读
     * m_spinFrame 定 frameWidth（Qt initStyleOption 同步 option->frame，
     * qcombobox.cpp:1240）。 */
    opt.m_spinFrame = frame;
    opt.m_rect.width = contentW + XCOMBOBOX_BUTTON_W + 8;
    opt.m_rect.height = contentH;
    XSize_init(&content, contentW, contentH);
    return XStyle_sizeFromContents_base(style, XStyleCT_ComboBox, &opt, content);
}

/** @brief 计算内容尺寸提示并刷新 XWidget 的 sizeHint / minimumSizeHint 存储位。
 *  [P0-04 Qt 对齐 2026-11-11] 缓存语义对标 Qt recomputeSizeHint
 *  （qcombobox.cpp:347-390）的 `!sh.isValid()` 分支：缓存有效直读；
 *  失效时机由内容变化路径（仅 AdjustToContents 档）、策略/图标/占位
 *  变更（无条件）与首显（AdjustToContentsOnFirstShow 档一次）驱动，
 *  见各 setter 与 VXComboBox_showEvent。
 *  [§B10 三档几何对齐 2026-11-15] 两枚提示按 Qt 的**各自**口径算
 *  （此前共用一枚 hint），依据 qcombobox.cpp:347-390 + 本机 Qt 6.8.3
 *  offscreen 探针（adv x=6 / adv X=7 / adv M=10 / fm.height=17，字体
 *  DejaVu Sans 10pt）：
 *   ① **minimumSizeHint ≠ sizeHint**：项宽只在
 *      `&sh == &sizeHint || minimumContentsLength == 0` 时统计（:357）；
 *      探针 mcl=10 + 长项 ⇒ sizeHint=222 / minHint=100。
 *   ② **mcl 字符基准是 'X'**（:377），此前误用 'M'。
 *   ③ **mcl 档 hasIcon 初值恒真**（:352）——该档无真图标也吃
 *      iconSize+4；探针 policy=2/mcl=10/无图标 ⇒ 120，policy=0 同参数 ⇒ 100。
 *   ④ **AdjustToContentsOnFirstShow 与 AdjustToContents 几何同式**
 *      （:358-359 同 case 分支），差别只在失效时机（内容变化仅前者清缓存，
 *      :1084-1098 / :1110-1125 / :1150-1161），本函数无需分档。
 *  两枚提示同拍重算（Qt 各自惰性重算、个别失效点只清 sizeHint，例如
 *  showEvent :3092；本实现统一重算，结果只会更新、不会更旧）。 */
static void xcombo_updateSizeHint(XComboBox* self)
{
    const XFont* font;
    int probeW;
    int contentH = XCOMBOBOX_ITEM_H;
    bool hasIcon = false;
    bool iconForSize;
    bool iconForMin;
    int sizeW;
    int minW;
    if (!self) return;
    font = &((XWidget*)self)->m_font;
    probeW = XPainter_textWidth(font, XCOMBO_HINT_PROBE);
    /* [P0-04] 缓存有效直读。字体指纹漂移补失效——X 的 setFont 不发
     * ChangeEvent（XWidget_setFont 直改值 + updateGeometry），Qt 靠
     * FontChange 失效（qcombobox.cpp:3043），以探针宽比对补上该路。 */
    if (self->m_sizeHintValid && probeW == self->m_hintFontProbe) return;
    self->m_hintFontProbe = probeW;
    sizeW = xcombo_contentWidth(self, true, &iconForSize);
    minW = xcombo_contentWidth(self, false, &iconForMin);
    /* ③ hasIcon 由两条口径取并（两枚提示同时算好后再定最小高，避免
     * 顺序依赖；Qt 里两条路径各自结算自己的 sh 高度，效果相同）。 */
    hasIcon = iconForSize || iconForMin;
    /* [P3-56 Qt 对齐] 带图标：最小高 iconSize.height()+2（Qt :387-390；
     * 缺省 16px 时 18 < 行高 20，视觉无差；大图标下拉行高随涨）。 */
    if (hasIcon && self->m_iconSize + 2 > contentH)
        contentH = self->m_iconSize + 2;
    {
        /* 样式只取一次（XWidget_style 缺省样式缺席时惰性创建，重复取会
         * 多走首次分配路径——运行器泄漏门对每轮新增字节零容忍）。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XSize hint = xcombo_finishSize(style, self->m_frame, sizeW, contentH);
        XSize minHint = xcombo_finishSize(style, self->m_frame, minW, contentH);
        /* [合并 2026-11-13·本地根修（布局自激活锁 2026-11-11）+
         * 启动栈溢出根修 2026-11-13]
         * 旧值必须直读缓存字段 m_sizeHint / m_minimumSizeHint（= setter
         * 的写入位，Qt recomputeSizeHint 的 `QSize oldHint = d->sizeHint`
         * 同为纯字段读），**不得**调 XWidget_sizeHint_base——那是虚表
         * 分派入口（XWidget.c 契约：子类槽内经它再入 = 经自身虚表回环
         * → 无限递归；本次调用路径 updateSizeHint → sizeHint_base →
         * VXComboBox_sizeHintSlot → updateSizeHint 启动即栈溢出，cdb
         * 实证）。
         * 只有真变了才 updateGeometry：本函数 hint 依赖样式表参与，同值
         * 多次重算可能差 1~2px ⇒ 无条件通知会形成跨事件自维持循环
         * （现场实证 act=1900/3s、skip=0 ⇒ 布局解算吃满 CPU）。
         * minimumSizeHint 用 Quiet 静默写（通知由这里统一发一次）。 */
        const XSize oldHint = ((const XWidget*)self)->m_sizeHint;
        const XSize oldMin = ((const XWidget*)self)->m_minimumSizeHint;
        XWidget_setSizeHint((XWidget*)self, &hint);
        XWidget_setMinimumSizeHintQuiet((XWidget*)self, &minHint);
        if (oldHint.width != hint.width || oldHint.height != hint.height ||
            oldMin.width != minHint.width || oldMin.height != minHint.height)
            XWidget_updateGeometry((XWidget*)self);
    }
    /* [P0-04] 重算完成，缓存转有效（下一次查询直读）。 */
    self->m_sizeHintValid = true;
}

/** @brief 结算插入策略（对标 QComboBoxPrivate::returnPressed 主体）。
 * @param userActivated true=Enter 用户激活（结算后发射 activated 对）；
 *                      false=失焦结算（仅插入/置当前项，不发射激活）。
 * @note  对标 Qt：NoInsert 直接返回；空文本返回；项数达 maxCount 且非
 *        InsertAtCurrent 返回；duplicates 关闭且文本已存在仅置当前项；
 *        InsertAtCurrent 为替换当前项文本（不插入）；AtCurrent/
 *        AfterCurrent/BeforeCurrent 在列表空/无当前项时不动作
 *        （对标 QComboBoxPrivate::_q_returnPressed 的无效当前项 return）。
 */
static void xcombo_insertByPolicy(XComboBox* self, bool userActivated)
{
    const char* text;
    int policy;
    int index = -1;
    int i;
    if (!self || !self->m_editable || !self->m_lineEdit) return;
    policy = self->m_insertPolicy;
    if (policy == XComboBoxInsertPolicy_NoInsert) return;
    text = XLineEdit_text(self->m_lineEdit);
    if (!text || !text[0]) return;
    if (self->m_itemCount >= self->m_maxCount &&
        policy != XComboBoxInsertPolicy_InsertAtCurrent)
        return;
    /* 对标 Qt：结算前 deselect 并把光标移到行尾。 */
    XLineEdit_deselect(self->m_lineEdit);
    XLineEdit_end(self->m_lineEdit, false);
    if (!self->m_duplicatesEnabled) {
        index = xcombo_findTextMatch(self, text);
        if (index >= 0) {
            XComboBox_setCurrentIndex(self, index);
            if (userActivated) xcombo_emitActivatedPair(self, index);
            return;
        }
    }
    switch (policy) {
    case XComboBoxInsertPolicy_InsertAtTop:
        index = 0;
        break;
    case XComboBoxInsertPolicy_InsertAtBottom:
        index = self->m_itemCount;
        break;
    case XComboBoxInsertPolicy_InsertAtCurrent:
    case XComboBoxInsertPolicy_InsertAfterCurrent:
    case XComboBoxInsertPolicy_InsertBeforeCurrent:
        /* 对标 Qt 6.8 QComboBoxPrivate::_q_returnPressed：AtCurrent/
           AfterCurrent/BeforeCurrent 在 currentIndex 无效（列表空/无
           当前项）时直接 return 不动作，不退化为插入到 0。 */
        if (self->m_itemCount == 0 || self->m_currentIndex < 0 ||
            self->m_currentIndex >= self->m_itemCount)
            return;
        if (policy == XComboBoxInsertPolicy_InsertAtCurrent) {
            /* 替换当前项文本即完成（Qt：不再插入、不发射激活）。 */
            XComboBox_setItemText_2(self, self->m_currentIndex, text);
            return;
        } else if (policy == XComboBoxInsertPolicy_InsertAfterCurrent) {
            index = self->m_currentIndex + 1;
        } else {
            index = self->m_currentIndex;
        }
        break;
    case XComboBoxInsertPolicy_InsertAlphabetically:
        index = 0;
        for (i = 0; i < self->m_itemCount; ++i, ++index) {
            if (xcombo_lessInsensitiveUtf8(
                    text, XComboBox_itemText_2(self, i)))
                break;
        }
        break;
    default:
        break;
    }
    if (index >= 0) {
        XComboBox_insertItem_2(self, index, text);
        XComboBox_setCurrentIndex(self, index);
        if (userActivated)
            xcombo_emitActivatedPair(self, XComboBox_currentIndex(self));
    }
}

/** @brief 转发槽：内嵌编辑框 textChanged → editTextChanged(text)
 *  （此前 editTextChanged 仅声明无发射点，永不触发）。 */
static void xcombo_editTextChangedFwd(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    const char* text = NULL;
    if (!args || !self) {
        if (args) XVarList_delete(args);
        return;
    }
    XVarList_args_1(args, const char*, t);
    text = t ? t : "";
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XComboBox_editTextChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
    /* Qt 6.8 qcombobox.cpp:1850-1851：lineEdit.textChanged 同时连到
       editTextChanged 与 currentTextChanged；此前 X 只转发前者 ⇒ 编辑态
       currentText 变了却零 currentTextChanged（矩阵 :7295）。去重由
       xcombo_updateCurrentText（行编辑只在文本真变时发 textChanged）承担。 */
    xcombo_updateCurrentText(self, text);
}

/** @brief 转发槽：编辑框 textEdited（仅用户编辑）→ 补全过滤刷新
 *  （对标 QCompleter 经行编辑用户输入驱动 setCompletionPrefix；
 *  程序化 setEditText 不弹补全）。 */
static void xcombo_editTextEditedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    const char* text = NULL;
    if (args) {
        XVarList_args_1(args, const char*, t);
        text = t;
    }
    if (!self || !self->m_editable || !self->m_completerMode ||
        !self->m_lineEdit)
        return;
    /* [P0-54] 真 completer 在装：行编辑控制器已驱动其补全弹层（候选/
       采纳/键导航），内建前缀过滤停用，避免补全弹层与过滤下拉双层弹层
       （优先级取舍见 XComboBox_setCompleter 注记）；completer 解除后
       内建路径自动恢复（completerMode 不因解除复位）。 */
    if (XLineEdit_completer(self->m_lineEdit)) return;
    xcombo_completionRefresh(self, text ? text
                                        : XLineEdit_text(self->m_lineEdit));
}

/** @brief 转发槽：编辑框 returnPressed（Enter）→ 结算插入策略（用户
 *  激活路径，结算后发射 activated 对；对标 Qt returnPressed 连接）。 */
static void xcombo_editReturnPressedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    (void)args;
    if (!self || !self->m_editable || !self->m_lineEdit) return;
    /* 补全弹层存活时 Enter 已被 XComboEdit 按键路径拦截采纳，不落此
       结算（双保险：弹层存活直接忽略）。 */
    if (self->m_popupVisible) return;
    xcombo_insertByPolicy(self, true);
}

/** @brief 转发槽：编辑框 editingFinished（Return 后沿或失焦）→ 同步
 *  命中项/失焦插入结算（对标 QComboBoxPrivate::editingFinished）。
 * @note  Qt 6.8.3 失焦只做"命中即置当前项+激活"同步；本实现在此之上
 *  把未命中文本也按 insertPolicy 插入（任务规定的编辑结束语义，差异
 *  见头文件注记）。Enter 双发场景由"文本==当前项文本"早退自然去重。 */
static void xcombo_editEditingFinishedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    const char* text;
    int index;
    (void)args;
    if (!self || !self->m_editable || !self->m_lineEdit) return;
    /* 补全弹层存活时挂起结算（对标 Qt editingFinished 的 completer
     * popup 可见早退），仅收起弹层不改文本。 */
    if (self->m_popupVisible) {
        XComboBox_hidePopup_base(self);
        return;
    }
    text = XLineEdit_text(self->m_lineEdit);
    if (!text || !text[0]) return;
    if (self->m_currentIndex >= 0 &&
        self->m_currentIndex < xcombo_countInternal(self) &&
        XString_toUtf8(self->m_items[self->m_currentIndex]) &&
        XStrcmp(XString_toUtf8(self->m_items[self->m_currentIndex]),
                text) == 0)
        return;
    index = xcombo_findTextMatch(self, text);
    if (index >= 0) {
        XComboBox_setCurrentIndex(self, index);
        xcombo_emitActivatedPair(self, index);
        return;
    }
    xcombo_insertByPolicy(self, false);
}

/** @brief 连接编辑框 → 组合框的编辑联动信号（textChanged 转发、
 *  textEdited 补全刷新、returnPressed/editingFinished 插入策略结算）；
 *  内嵌与外部安装的编辑框（setLineEdit）共用，对标 Qt 对行编辑的
 *  信号挂接不区分安装方式。 */
static void xcombo_connectLineEdit(XComboBox* self, XLineEdit* edit)
{
    if (!self || !edit) return;
    XObject_connect((XObject*)edit,
                      XSignal(XLineEdit_textChanged_signal),
                      (XObject*)self, xcombo_editTextChangedFwd,
                      XConnectionType_Direct);
    XObject_connect((XObject*)edit,
                      XSignal(XLineEdit_textEdited_signal),
                      (XObject*)self, xcombo_editTextEditedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)edit,
                      XSignal(XLineEdit_returnPressed_signal),
                      (XObject*)self, xcombo_editReturnPressedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)edit,
                      XSignal(XLineEdit_editingFinished_signal),
                      (XObject*)self, xcombo_editEditingFinishedSlot,
                      XConnectionType_Direct);
}

/*
 * 内嵌行编辑子类（XComboEdit）：XLineEdit 不可直接修改，参照
 * XComboPopupView 方案本地派生，覆写 keyPressEvent 拦截补全弹层存活
 * 期间的 Enter/Esc/Up/Down/PageUp/PageDown（其余按键原样交给基类控制
 * 器正常编辑）。外部安装的编辑框无此子类，Esc/方向键拦截为内嵌路径
 * 专属简化（Enter/失焦结算经信号连接对两者一致生效）。
 */
XCLASS_DEFINE_BEGING(XComboEdit)
XCLASS_DEFINE_EXTEND_END(XComboEdit, XLineEdit)

/** @brief 组合框内嵌行编辑对象；m_base 必须是第一个成员。 */
typedef struct XComboEdit
{
    XLineEdit  m_base;   /**< 基类成员（嵌 XLineEdit）；必须是第一个。 */
    XComboBox* m_owner;  /**< 属主组合框（借用；可为 NULL）。 */
} XComboEdit;

static void VXComboEdit_keyPressEvent(XWidget* self, XEvent* event);

/** @brief 键盘：补全弹层存活期间拦截 Enter（采纳）/Esc（收起不改文
 *  本）/Up/Down/PageUp/PageDown（移动高亮）；其余键交基类控制器。 */
static void VXComboEdit_keyPressEvent(XWidget* self, XEvent* event)
{
    XComboEdit* edit = (XComboEdit*)self;
    XComboBox* combo;
    XKeyEvent* ke;
    int key;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) {
        XClass_Parent(XLineEdit, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    combo = edit->m_owner;
    ke = (XKeyEvent*)event;
    key = ke->m_key;
    if (!combo || !combo->m_editable || !combo->m_completerMode) {
        XClass_Parent(XLineEdit, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    if (combo->m_completionActive && combo->m_popupVisible) {
        if (key == (int)XKey_Return || key == (int)XKey_Enter) {
            xcombo_completionAccept(combo);
            XEvent_accept(event);
            return;
        }
        if (key == (int)XKey_Escape) {
            /* 对标 QCompleter：Esc 收起补全弹层，编辑文本不变。 */
            XComboBox_hidePopup_base(combo);
            XEvent_accept(event);
            return;
        }
        if (key == (int)XKey_Up || key == (int)XKey_Down) {
            xcombo_completionNavigate(combo, key == (int)XKey_Up ? -1 : 1);
            XEvent_accept(event);
            return;
        }
        if (key == (int)XKey_PageUp || key == (int)XKey_PageDown) {
            xcombo_completionNavigate(
                combo, key == (int)XKey_PageUp ? -combo->m_maxVisibleItems
                                               : combo->m_maxVisibleItems);
            XEvent_accept(event);
            return;
        }
    } else if (key == (int)XKey_Escape && combo->m_popupVisible) {
        /* 全量下拉弹层存活：Esc 收起（不改编辑文本，对标 Qt）。 */
        XComboBox_hidePopup_base(combo);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XLineEdit, EXWidget_KeyPressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 内嵌行编辑子类虚表：仅覆写按下键，其余继承 XLineEdit。 */
static XVtable* XComboEdit_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XComboEdit)
    XVTABLE_INHERIT_XCLASS(XLineEdit);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXComboEdit_keyPressEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 创建内嵌行编辑（堆分配，属主由参数回指）。 */
static XComboEdit* xcomboEdit_create(XComboBox* owner)
{
    XComboEdit* edit = (XComboEdit*)XMemory_malloc(
        sizeof(XComboEdit), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!edit) return NULL;
    XMemset(edit, 0, sizeof(*edit));
    XLineEdit_init(&edit->m_base, (XWidget*)owner, 0);
    /* B12：对齐 Qt QComboBox::setLineEdit（qcombobox.cpp:1858 的
       `d->lineEdit->setFrame(false)`）——内嵌行编辑不单独画边框，只由
       组合框层按 m_frame 画唯一外框，消「可编辑组合框双边框」。用
       XLineEdit_setFrame（XLineEdit.h:409）而非直写字段，保证 sizeHint
       同步刷新（该 setter 内含 xlineedit_updateSizeHints）。 */
    XLineEdit_setFrame(&edit->m_base, false);
    XClassSetVtable(edit, XComboEdit);
    edit->m_owner = owner;
    Set_Class_Memory(edit, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(edit, true);
    return edit;
}

void XComboBox_setEditable(XComboBox* self, bool editable)
{
    if (!self || self->m_editable == editable) return;
    self->m_editable = editable;
    /* §B3：编辑区悬停只在非可编辑态成立（可编辑时编辑区由内嵌行编辑
     * 承载，Qt 可编辑分支不画编辑区悬停）——切态后旧点名作废。 */
    if (editable &&
        self->m_hoverSubControl == (uint32_t)XStyleSC_ComboBoxEditField) {
        self->m_hoverSubControl = 0;
        XWidget_update((XWidget*)self);
    }
    if (editable) {
        /* 对标 Qt setEditable(true)：创建内嵌编辑框（子类承载补全键）。 */
        if (!self->m_lineEdit) {
            XComboEdit* edit = xcomboEdit_create(self);
            /* 回填文本必须在 m_lineEdit 挂上之前取：currentText 在可编辑态
             * 优先取行编辑内容（xcombo_editTextSource），新编辑框为空会把
             * 回填值变成空串。 */
            const char* prefill = edit ? XComboBox_currentText_2(self) : NULL;
            self->m_lineEdit = (XLineEdit*)edit;
            if (self->m_lineEdit) {
                /* 对标 Qt setEditable(true)：新建的行编辑经 setLineEdit 安装，
                 * 安装路径以 currentText 回填（qcombobox.cpp:1783-1800 →
                 * 1836）；回填在挂接信号之前，不产生 editTextChanged。 */
                XLineEdit_setText(self->m_lineEdit, prefill ? prefill : "");
                /* §B10：几何按当前项图标让位（Qt updateLineEditGeometry
                 * 口径，见 xcombo_lineEditIconInset）。 */
                xcombo_syncLineEditGeometry(self);
                XWidget_show((XWidget*)self->m_lineEdit);
                /* 对标 Qt：编辑联动信号统一挂接（编辑文本变化发射
                 * editTextChanged；textEdited 驱动补全；Enter/失焦
                 * 结算插入策略）。 */
                xcombo_connectLineEdit(self, self->m_lineEdit);
                /* §B10：新框承接组合框持有的校验器（Qt 的校验器住在
                 * 行编辑里，新框默认无校验器；本实现以组合框为单一事实源
                 * 重挂，见 xcombo_applyValidator 注记）。 */
                xcombo_applyValidator(self);
            }
        }
    }
    else {
        /* 对标 Qt setEditable(false)：销毁内嵌编辑框；补全弹层存活时
           一并收起（全量弹层不受影响）。 */
        if (self->m_completionActive && self->m_popupVisible)
            XComboBox_hidePopup_base(self);
        /* §B10 对齐 Qt：关闭可编辑态时**校验器随之移除**
         * （qcombobox.cpp:1740 note「When disabling the editable state,
         * the validator and completer are removed」；本机 Qt 6.8 探针：
         * setEditable(false) 后 validator()==nullptr，再 setEditable(true)
         * 仍为 nullptr）。此前本实现只关编辑框、把校验器留在字段里，
         * 重开可编辑会「复活」一个用户已经看不见的校验器。 */
        self->m_validator = NULL;
        self->m_regexValidator = NULL;
        /* §validator：关闭可编辑态时类型化校验器随之移除（与 §B10 同口径；
         * 行编辑随即销毁，借用字段与身份快照一并清零，重开可编辑不复活）。 */
        self->m_validatorObject = NULL;
        self->m_validatorTypedInstalled = NULL;
        if (self->m_lineEdit) {
            /* 删除可能处于对象自身事件/信号发射帧（编辑框补全回调内
               触发 setEditable(false)），同步删 UAF，延迟到事件循环
               归还后回收（对标 Qt deleteLater 语义）。 */
            XObject_deleteLater((XObject*)self->m_lineEdit);
            self->m_lineEdit = NULL;
        }
    }
    XWidget_update((XWidget*)self);
}
XLineEdit* XComboBox_lineEdit(const XComboBox* self)
{
    return self ? self->m_lineEdit : NULL;
}

void XComboBox_setLineEdit(XComboBox* self, XLineEdit* edit)
{
    XString* prefill;
    if (!self || !edit || edit == self->m_lineEdit) return;
    if (!self->m_editable) self->m_editable = true;
    if (self->m_completionActive && self->m_popupVisible)
        XComboBox_hidePopup_base(self);
    /* 对标 QComboBox::setLineEdit（qcombobox.cpp:1836 `edit->setText(
     * currentText());`）：回填值取自**安装前**的 currentText（新编辑框挂上
     * 后 currentText 会改读新编辑框的空文本 ⇒ 必须在换框前取，且用堆副本
     * 免旧框 deleteLater 后悬垂）。Qt 在挂接信号**之前**回填，故不产生
     * editTextChanged（本实现同样先回填后连接）。 */
    prefill = XComboBox_currentText(self);
    if (self->m_lineEdit) {
        /* 旧编辑框是本控件输入事件的转发目标，可能在自身按键/输入法
           回调链中被换（对标 Qt QComboBox::setLineEdit 的延迟删除）。 */
        XObject_deleteLater((XObject*)self->m_lineEdit);
        self->m_lineEdit = NULL;
    }
    self->m_lineEdit = edit;
    XLineEdit_setText(edit, prefill ? XString_toUtf8(prefill) : "");
    if (prefill) XClassDelete((XClass*)prefill);
    XWidget_setParent_2((XWidget*)edit, (XWidget*)self);
    /* §B10：几何按当前项图标让位（Qt updateLineEditGeometry 口径）。 */
    xcombo_syncLineEditGeometry(self);
    XWidget_show((XWidget*)edit);
    /* 对标 Qt setLineEdit：安装的编辑框同样挂接编辑联动信号。 */
    xcombo_connectLineEdit(self, edit);
    /* §B10：组合框持有类型化校验器时重挂到新框（Qt 的校验器住在行编辑
     * 里，换框即换校验器）；组合框未设校验器时**不碰**新框自带的校验
     * 钩子——Qt setLineEdit（qcombobox.cpp:1831-1848）不动编辑框自带
     * validator，静默清掉外部配置属丢配置（2026-11-15 复核⑤，
     * 识别口径见 xcombo_applyValidator 注记：函数指针身份比对）。 */
    xcombo_applyValidator(self);
    XWidget_update((XWidget*)self);
}

void XComboBox_setCompleterMode(XComboBox* self, bool enable)
{
    if (!self || self->m_completerMode == enable) return;
    self->m_completerMode = enable;
    /* 关闭补全：存活的过滤弹层立即收起（不改编辑文本）。 */
    if (!enable && self->m_completionActive && self->m_popupVisible)
        XComboBox_hidePopup_base(self);
}

bool XComboBox_isCompleterMode(const XComboBox* self)
{
    return self ? self->m_completerMode : false;
}

/* ==================== 弹出列表部件化 ==================== */

/*
 * 内置弹出列表子类（XComboPopupView）：XListView 不可直接修改，而
 * XAbstractItemView 的 mousePress 依赖 indexAt 命中才发射 pressed，
 * XListView 的 indexAt 对越界坐标（x 忽略、y/(行高) 向零截断、无上界
 * 校验）会给出伪行号或不发射，无法在组合框侧以信号区分"外部点击"。
 * 故参照 XMenu 的"mousePress 判断 pos 超界"方案，在本地子类覆写
 * 按下/释放：位置超出视图几何即收起弹窗并吞掉事件；窗内事件原样
 * 交给 XListView 处理（行选择、activated 联动不变）。另覆写按键：
 * Esc 消费收层、导航键转发基类后补弹层重绘上屏（基类无 Esc 分支且
 * setCurrentIndex 不触发重绘，弹层为顶层窗无兜底——详见
 * VXComboPopupView_keyPressEvent 注）。
 */
XCLASS_DEFINE_BEGING(XComboPopupView)
XCLASS_DEFINE_EXTEND_END(XComboPopupView, XListView)

/** @brief 组合框内置弹出列表对象；m_base 必须是第一个成员。 */
typedef struct XComboPopupView
{
    XListView  m_base;   /**< 基类成员（嵌 XListView）；必须是第一个。 */
    XComboBox* m_owner;  /**< 属主组合框（借用；可为 NULL）。 */
} XComboPopupView;

static void VXComboPopupView_mousePressEvent(XWidget* self, XEvent* event);
static void VXComboPopupView_mouseMoveEvent(XWidget* self, XEvent* event);
static int xcomboPopupView_rowAtY(const XComboPopupView* view, int y);
static void xcombo_emitHighlightedPair(XComboBox* self, int row);
static void VXComboPopupView_mouseReleaseEvent(XWidget* self, XEvent* event);
static void VXComboPopupView_keyPressEvent(XWidget* self, XEvent* event);
static void VXComboPopupView_paintEvent(XWidget* self, XEvent* event);

/** @brief 判断弹出层本地坐标是否落在视图矩形内。
 * @note  入参为事件相对弹层窗口的本地坐标，直接与弹层尺寸比较；
 *        历史实现误用 XWidget_rect（父链/全局口径 (65,270)）比较，
 *        弹层内点击恒判越界——按下即收起、永不激活选中（14.115）。 */
static bool xcomboPopupView_contains(const XComboPopupView* view, int x, int y)
{
    if (!view) return false;
    return x >= 0 && y >= 0 &&
           x < XWidget_width((const XWidget*)view) &&
           y < XWidget_height((const XWidget*)view);
}

/** @brief 按下：越界（弹窗外部）点击收起弹窗；窗内交给 XListView。 */
static void VXComboPopupView_mousePressEvent(XWidget* self, XEvent* event)
{
    XComboPopupView* view = (XComboPopupView*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!view || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        XClass_Parent(XListView, EXWidget_MousePressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    if (!xcomboPopupView_contains(view, pos.x, pos.y)) {
        /* 模态抓取期间转发到本窗口的弹窗外按下：一律收起并吞掉，
           防止越界坐标被 indexAt 映射成伪行触发误选。 */
        if (view->m_owner)
            XComboBox_hidePopup_base(view->m_owner);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XListView, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 移动：悬停行命中即置视图当前行并发射 highlighted 对（对标
 *  QComboBoxPrivateContainer::eventFilter 的 MouseMove 分支——视图内
 *  indexAt 命中即 view->setCurrentIndex，经 currentChanged →
 *  emitHighlighted 成对发射；qcombobox.cpp eventFilter MouseMove）。 */
static void VXComboPopupView_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XComboPopupView* view = (XComboPopupView*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    if (!view || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) {
        XClass_Parent(XListView, EXWidget_MouseMoveEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    row = xcomboPopupView_rowAtY(view, pos.y);
    if (row >= 0 && view->m_owner && view->m_owner->m_itemSeparators &&
        view->m_owner->m_itemSeparators[row])
        row = -1; /* 分隔条不参与悬停高亮（Qt：非 Enabled/Selectable 行）。 */
    if (row >= 0 && view->m_owner) {
        int cur = XAbstractItemView_currentRow((XAbstractItemView*)view);
        if (row != cur) {
            XAbstractItemView_setCurrentIndex((XAbstractItemView*)view,
                                              row,
                                              view->m_owner->m_modelColumn);
            xcombo_emitHighlightedPair(view->m_owner, row);
        }
    }
    XClass_Parent(XListView, EXWidget_MouseMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 弹层本地坐标 y → 组合框条目行号。
 * @note  与 XListView 绘制/命中同口径：隐藏行（补全过滤）占高 0 跳过，
 *        按可见行序以 xcombo_popupItemHeight 步进换算（P3-56 大图标行
 *        随涨，与 setRowHeight 同源）；无可命中可见行返回 -1。补全过滤
 *        后直接 y/行高 会映射到错误的伪行。 */
static int xcomboPopupView_rowAtY(const XComboPopupView* view, int y)
{
    XComboBox* owner;
    int slot;
    int row;
    int visible = 0;
    if (!view || !view->m_owner || y < 0) return -1;
    owner = view->m_owner;
    slot = y / xcombo_popupItemHeight(owner);
    /* 〔SP-03〕弹层行域取根下可见行数。 */
    for (row = 0; row < xcombo_countInternal(owner); ++row) {
        if (XListView_isRowHidden((XListView*)view, row)) continue;
        if (visible == slot) return row;
        ++visible;
    }
    return -1;
}

/** @brief 释放：窗内按行直接激活（选择+收起经 activated 槽联动）；
 *         越界释放吞掉（防止负坐标截断映射为 0 行误激活）。
 * @note  不再转发基类释放：基类 activated 依赖 IndexAt 虚槽，弹层
 *        子类虚表在该槽位解析不稳（xlv_indexAt 不被调用），故此处
 *        本地按可见行序换算行号（xcomboPopupView_rowAtY，过滤弹层
 *        跳过隐藏行）并显式发射 activated(row)，选择/收起仍经
 *        xcombo_viewActivatedSlot。 */
static void VXComboPopupView_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XComboPopupView* view = (XComboPopupView*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!view || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) {
        XClass_Parent(XListView, EXWidget_MouseReleaseEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    if (!xcomboPopupView_contains(view, pos.x, pos.y)) {
        XEvent_accept(event);
        return;
    }
    if (view->m_owner) {
        int row = xcomboPopupView_rowAtY(view, pos.y);
        if (row >= 0 && view->m_owner->m_itemSeparators &&
            view->m_owner->m_itemSeparators[row])
            row = -1; /* 分隔条不可激活（Qt flags 去掉 Enabled/Selectable）。 */
        if (row >= 0) {
            XVarList* args;
            XAbstractItemView_setCurrentIndex((XAbstractItemView*)view,
                                              row,
                                              view->m_owner->m_modelColumn);
            if (((XObject*)view)->m_signalSlot) {
                args = XVarList_Create(XVar(int, row));
                if (args) {
                    XObject_emitSignal((XObject*)view,
                        XSignal(XAbstractItemView_activated_signal),
                        args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
                }
            }
        }
    }
    XEvent_accept(event);
}

/** @brief 发射 highlighted(int) + textHighlighted(const char*) 信号对
 *  （对标 QComboBoxPrivate::emitHighlighted，qcombobox.cpp:1411-1419；
 *  越界行守卫对标 index.isValid() 早退）。 */
static void xcombo_emitHighlightedPair(XComboBox* self, int row)
{
    const char* text;
    /* 〔SP-03〕高亮行域取根下可见行数。 */
    if (!self || row < 0 || row >= xcombo_countInternal(self)) return;
    /* 分隔条不参与高亮（Qt：非 Enabled/Selectable 行不可高亮）。 */
    if (self->m_itemSeparators && self->m_itemSeparators[row]) return;
    text = XComboBox_itemText_2(self, row);
    xcombo_emitInt(self,
                   (size_t)XComboBox_highlighted_signal(self, row), row);
    xcombo_emitText(self,
                    (size_t)XComboBox_textHighlighted_signal(self, text),
                    text);
}

/** @brief 键盘：Esc 收层（复扫-5 N1 残1）；导航/激活键转发基类后补
 *  弹层表面重绘上屏（复扫-5 N2 残2）。
 * @note  弹层存活期间键盘抓取以本视图为派发起点（xcombo_popupShow 的
 *  XWidget_grabKeyboard），且本视图是独立顶层窗（父链终点，
 *  XWidget_dispatchKeyEvent 的传播循环 w==top||m_isWindow 即 break，
 *  XWidget.c:3429-3437）：基类 XAbstractItemView_keyPressEvent 对
 *  Escape 无专属分支，但 [B23 base-keys] 起函数尾对未消费键统一
 *  XEvent_ignore 收口（对标 qabstractitemview.cpp:2502-2507，
 *  XAbstractItemView.c:4122-4136）⇒ Esc 在基层即被标未接受，ignore
 *  上抛在弹层窗自身终止（父链终点）——收层语义仍须本子类消费
 *  （下方 Esc 分支 hidePopup+accept；对照 XMenu 于自身 keyPress
 *  消费 Esc：XMenu.c:1154-1157）。
 *  对标 Qt：弹层存活 Esc 恒收层——QAbstractItemView::keyPressEvent
 *  对 Escape 走 event->ignore()（qabstractitemview.cpp:2502），未接受
 *  键由弹层容器/弹窗层兜底关闭（qcombobox.cpp QComboBoxPrivateContainer
 *  eventFilter 的 Cancel 分支同语义）。本子类即弹层容器，故在此消费。
 *  高亮滞留根因：基类键盘导航（无修饰分支 XAbstractItemView.c:1954-
 *  1958）经 XAbstractItemView_setCurrentIndex 移动当前行，而该函数
 *  只改内部索引不同步重绘（XAbstractItemView.c:316-341；对比
 *  xaiv_setCurrentPreservingSelection 有 update）——"当前行已移动、
 *  高亮滞留旧行"。对标 Qt QAbstractItemView::currentChanged 的
 *  update(previous)（qabstractitemview.cpp:3808）：行移动必重绘；
 *  本文件不可改基类，故在转发基类完成移动后补 update + 主动 flush
 *  （弹层为独立顶层窗口无宿主帧泵，异步 PAINT 不足以上屏——本文件
 *  xcombo_popupReposition/xcombo_popupShow 已有主动补帧先例）。 */
static void VXComboPopupView_keyPressEvent(XWidget* self, XEvent* event)
{
    XComboPopupView* view = (XComboPopupView*)self;
    int key;
    if (!view || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) {
        XClass_Parent(XListView, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    key = ((XKeyEvent*)event)->m_key;
    if (key == (int)XKey_Escape) {
        /* Esc 恒收层（hidePopup_base 幂等：非弹出态早退）。 */
        if (view->m_owner)
            XComboBox_hidePopup_base(view->m_owner);
        XEvent_accept(event);
        return;
    }
    {
        /* 对标 Qt：弹层视图 currentChanged → emitHighlighted（1076）。
           导航行变化时成对发射 highlighted/textHighlighted。 */
        int rowBefore = XAbstractItemView_currentRow(
            (XAbstractItemView*)view);
        XClass_Parent(XListView, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        if (view->m_owner) {
            int rowAfter = XAbstractItemView_currentRow(
                (XAbstractItemView*)view);
            if (rowAfter != rowBefore)
                xcombo_emitHighlightedPair(view->m_owner, rowAfter);
        }
    }
    /* 基类未接受（空模型/越界钳制为 ignore）不补绘；Return/Enter 已由
       activated 联动收层（弹层已隐藏）亦无需补绘。 */
    if (!XEvent_isAccepted(event)) return;
    if (view->m_owner && view->m_owner->m_popupVisible) {
        switch (key) {
        case (int)XKey_Up:
        case (int)XKey_Down:
        case (int)XKey_PageUp:
        case (int)XKey_PageDown:
        case (int)XKey_Home:
        case (int)XKey_End:
            XWidget_update((XWidget*)view);
            XWidget_flushBackingStore((XWidget*)view, NULL);
            break;
        default:
            break;
        }
    }
}

/** @brief 绘制：XListView 行内容之上补 1px 弹层面板边框。
 * @details 对标 Qt QComboBox 弹层容器带框（qcombobox.cpp v6.8.3）：
 *  QComboBoxPrivateContainer 以 QFrame(parent, Qt::Popup) 承载弹层，
 *  updateStyleSettings() 经 SH_ComboBox_PopupFrameStyle setFrameStyle、
 *  构造路径另有 setLineWidth(1) 兜底，内层视图反而显式 NoFrame——
 *  「框在容器不在视图」。本封装弹层无独立容器件（XComboPopupView 一体
 *  承载视图与弹层窗），故框画在弹层视图自身四缘，几何零变化。
 *  颜色经 palette(Dark) 取框架色（默认 Fusion #9F9F9F，XPalette.c
 *  background.darker(150)；演示主题中性描边 #5A6572 属 Test 层 QSS 规则、
 *  库层不可达，随主题对 QSS 可达处的演进另行对齐）。
 *  猎捕 defect 溯源（r1#11/r2#6 两轮旧结论更正）：弹层本为不透明白底
 *  （XListView paint 的 Base 整幅填充）且 X11 合成正常（弹层开合 root
 *  像素差实测 >0、「透出」残字均在弹层矩形之外）——白底贴同白列表
 *  零对比读作「透明叠印」，本框即其根修。行为红线不动：越界收起/
 *  键盘拦截/候选选择三语义全在按下/释放/按键覆写内，本函数只叠缘框。 */
static void VXComboPopupView_paintEvent(XWidget* self, XEvent* event)
{
    XComboPopupView* view = (XComboPopupView*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect r;
    uint32_t frame;
    if (!view) return;
    /* 父调先行：行内容/高亮/滚区全由 XListView 原实现承载。 */
    XClass_Parent(XListView, EXWidget_PaintEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    image = XWidget_paintImage(self);
    if (!image) return;
    XRect_init(&r, 0, 0, XWidget_width(self), XWidget_height(self));
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
#if XPALETTE_ON
    {
        XPalette palette = XWidget_palette(self);
        XColor c = XPalette_color(&palette, XPaletteColorGroup_Current,
                                  XPaletteColorRole_Dark);
        frame = XColor_rgba(&c);
    }
#else
    frame = 0xFF9F9F9Fu;
#endif
    {
        XRect e = r;
        e.height = 1;
        XPainter_fillRect(&painter, &e, frame);
        e = r; e.y = r.y + r.height - 1; e.height = 1;
        XPainter_fillRect(&painter, &e, frame);
        e = r; e.width = 1;
        XPainter_fillRect(&painter, &e, frame);
        e = r; e.x = r.x + r.width - 1; e.width = 1;
        XPainter_fillRect(&painter, &e, frame);
    }
    /* [Qt 对齐 2026-11-11] 分隔条行绘制横线。Qt 6.8 的分隔条是空文本 +
     * AccessibleDescriptionRole="separator" 的模型行，由条目委托绘制成
     * 分隔线（本机探针：文本为空、flags 去掉 Enabled/Selectable）。本库
     * 无委托体系，在弹层自绘：按可见行序换算 y（隐藏行占 0 高，与
     * xcomboPopupView_rowAtY 同口径），行中部画 1px 线。 */
    if (view->m_owner) {
        int row;
        int visible = 0;
        int lineY;
        int rowH = xcombo_popupItemHeight(view->m_owner);
        uint32_t sepColor;
#if XPALETTE_ON
        {
            XPalette palette = XWidget_palette(self);
            XColor c = XPalette_color(&palette, XPaletteColorGroup_Current,
                                      XPaletteColorRole_Mid);
            sepColor = XColor_rgba(&c);
        }
#else
        sepColor = 0xFF9F9F9Fu;
#endif
        /* 〔SP-03〕弹层绘制行域取根下可见行数。 */
        for (row = 0; row < xcombo_countInternal(view->m_owner); ++row) {
            /* XComboPopupView 是 XListView 的派生壳（m_base 首成员），但
             * 参数类型是 `const XListView*`——显式取基类子对象指针，
             * 不再靠指针类型隐式兼容（GCC -Wincompatible-pointer-types）。 */
            if (XListView_isRowHidden(&view->m_base, row)) continue;
            if (view->m_owner->m_itemSeparators &&
                view->m_owner->m_itemSeparators[row]) {
                XRect line;
                lineY = visible * rowH + rowH / 2;
                XRect_init(&line, r.x + 6, r.y + lineY,
                           r.width - 12, 1);
                if (line.width > 0)
                    XPainter_fillRect(&painter, &line, sepColor);
            }
            ++visible;
        }
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/** @brief 弹出列表子类虚表：覆写按下/释放/按下键/绘制，其余继承
 *  XListView（绘制仅叠弹层面板缘框，行语义零介入）。 */
static XVtable* XComboPopupView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XComboPopupView)
    XVTABLE_INHERIT_XCLASS(XListView);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXComboPopupView_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VXComboPopupView_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXComboPopupView_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXComboPopupView_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent,
                             VXComboPopupView_paintEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 创建内置弹出列表（堆分配，属主由参数回指）。 */
static XComboPopupView* xcomboPopupView_create(XComboBox* owner)
{
    XComboPopupView* view = (XComboPopupView*)XMemory_malloc(
        sizeof(XComboPopupView), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!view) return NULL;
    XMemset(view, 0, sizeof(*view));
    XListView_init(&view->m_base, NULL, 0);
    /* [2026-12-09 Qt 容器框对齐] 视口 autofill 后，作为子件的视口 paint
       发生在弹层视图自身 paint（四缘框）之后 ⇒ 框被底色盖掉（r2#6/
       r4#5）。Qt 的框画在 QFrame Popup 容器、视口只填内容区——本框架
       无独立容器件，等价做法：弹层视口不 autofill（内容行由 XListView
       paint 自行铺底），四缘框得以保留。 */
    {
        XWidget* vp = XAbstractScrollArea_viewport(
            (XAbstractScrollArea*)&view->m_base);
        if (vp) XWidget_setAutoFillBackground(vp, false);
    }
    XClassSetVtable(view, XComboPopupView);
    view->m_owner = owner;
    Set_Class_Memory(view, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(view, true);
    return view;
}

/** @brief 把条目图标重放到弹层视图 DecorationRole（P3-56；弹层已建时）。
 * @note  逐行**整体重放**（含 NULL 清除）：装饰表按 (row,col) 存借用
 *        指针，条目增删/图标变更后旧行指针必须整体刷新，否则悬垂；
 *        调用点＝syncModel（视图 getter/弹层显隐前均经此）与视图懒建后。 */
static void xcombo_syncDecorations(XComboBox* self)
{
    int i;
    if (!self || !self->m_popupView) return;
    for (i = 0; i < self->m_itemCount; ++i) {
        XAbstractItemView_setItemDecoration(
            (XAbstractItemView*)self->m_popupView, i, self->m_modelColumn,
            xcombo_itemImageAt(self, i));
    }
}

/** @brief 把组合框条目同步进数据模型（行数与文本对齐）。
 * @note  只刷新**内部懒创建**的模型：外部 setModel 安装的模型为借用，
 *        其内容归安装方（Qt 6.8 里模型才是数据源，本实现的条目数组仍是
 *        数据源，二者各自独立；此处不再把条目写进外部模型——
 *        2026-11-11 修正：此前 view()/model() 会覆盖外部模型的行与文本）。 */
static void xcombo_syncModel(XComboBox* self)
{
    int i;
    if (!self) return;
    if (!self->m_model) {
        self->m_model = XAbstractItemModel_create();
        if (!self->m_model) return;
        self->m_modelOwned = true;
    }
    /* [P3-56] 图标装饰重放：与模型内容同步同拍（外部模型路径同样执行——
     * 图标存本地平行数组，不随模型归属变化）。 */
    xcombo_syncDecorations(self);
    if (!self->m_modelOwned) return; /* 外部模型：不动其内容。 */
    XAbstractItemModel_setDimension(self->m_model,
        self->m_itemCount > 0 ? self->m_itemCount : 0, 1);
    for (i = 0; i < self->m_itemCount; ++i) {
        XAbstractItemModel_setData_2(self->m_model, i, self->m_modelColumn,
            self->m_items[i] ? XString_toUtf8(self->m_items[i]) : "");
    }
}

/** @brief 解除弹窗模态鼠标抓取：杀抓取定时器 + 公共层/平台解抓。 */
static void xcombo_releaseGrab(XComboBox* self)
{
    XWindow* handle;
    if (!self) return;
    if (self->m_grabTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_grabTimer);
        self->m_grabTimer = XTIMER_INVALID_ID;
    }
    if (self->m_popupView) {
        XWidget_releaseMouse((XWidget*)self->m_popupView);
        /* 对标 Qt closePopup：鼠标/键盘成对解抓（grabForPopup 的逆操作），
           漏解键盘抓取会使弹层收起后全局按键仍被劫持。 */
        XWidget_releaseKeyboard((XWidget*)self->m_popupView);
        handle = XWidget_windowHandle((XWidget*)self->m_popupView);
        if (handle) {
            XWindow_setMouseGrabEnabled(handle, false);
            XWindow_setKeyboardGrabEnabled(handle, false);
        }
    }
}

/** @brief 弹出视图行激活（单击）联动：选中条目、发射信号并收起弹窗。 */
static void xcombo_viewActivatedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* combo = (XComboBox*)receiver;
    int row = -1;
    int col = -1;
    if (!combo || !args) return;
    row = XVarList_arg(args, int);
    col = XVarList_arg(args, int);
    /* 〔SP-03〕激活行域取根下可见行数。 */
    if (row >= 0 && row < xcombo_countInternal(combo)) {
        XComboBox_setCurrentIndex(combo, row);
        /* 可编辑：用户选择后编辑文本回填为选中项（对标 Qt 激活路径
           的 lineEdit 回填；程序化 setCurrentIndex 不回填，保持既有
           行为；回填为程序化 setText，不发射 textEdited，不会回环
           触发补全过滤）。 */
        if (combo->m_editable && combo->m_lineEdit)
            XComboBox_setEditText_2(combo, XComboBox_itemText_2(combo, row));
        xcombo_emitInt(combo,
                       (size_t)XComboBox_activated_signal(combo, row), row);
        xcombo_emitText(combo,
                        (size_t)XComboBox_textActivated_signal(
                            combo, XComboBox_itemText_2(combo, row)),
                        XComboBox_itemText_2(combo, row));
    }
    XComboBox_hidePopup_base(combo);
}

XListView* XComboBox_view(XComboBox* self)
{
    if (!self) return NULL;
    xcombo_syncModel(self);
    if (!self->m_popupView) {
        /* 内置弹窗使用本地子类：覆写按下/释放以支持"点击弹窗外部
           自动收起"（XComboPopupView，仍是 XListView 派生对象）。 */
        self->m_popupView = (XListView*)xcomboPopupView_create(self);
        if (self->m_popupView) {
            XAbstractItemView_setModel_base(
                (XAbstractItemView*)self->m_popupView, self->m_model);
            XListView_setModelColumn(self->m_popupView, self->m_modelColumn);
            /* 〔SP-03 复核修〕懒建视图同样承接当前根（全量根→视图无效根）。 */
            xcombo_applyViewRoot(self, self->m_popupView);
            /* 行激活（单击）联动选择并收起弹窗。 */
            XObject_connect((XObject*)self->m_popupView,
                XSignal(XAbstractItemView_activated_signal),
                (XObject*)self, xcombo_viewActivatedSlot,
                XConnectionType_Direct);
            /* [P3-56] 新视图接上模型后补放图标装饰（syncModel 先于视图
               懒建，当时无处可放）。 */
            xcombo_syncDecorations(self);
        }
    }
    return self->m_popupView;
}

void XComboBox_setView(XComboBox* self, XListView* view)
{
    XAbstractItemModel* model;
    if (!self) return;
    /* Qt 6.8 qcombobox.cpp:2486-2498：0 视图 qWarning 后返回；
       否则**无条件**把组合框的模型挂给新视图（Qt 的 d->model 始终存在，
       即使内部懒建）。旧实现在懒模型未建时跳过挂接 ⇒ 新视图模型为空。 */
    if (!view) {
        XPrintf("[XComboBox] setView: cannot set a 0 view\n");
        return;
    }
    if (view == self->m_popupView) return;
    /* 弹出中换视图：先按常规路径收起，保证旧视图的抓取被解除。 */
    if (self->m_popupVisible)
        XComboBox_hidePopup_base(self);
    model = XComboBox_model(self); /* 懒建，等价 Qt 恒存在的 d->model。 */
    if (model)
        XAbstractItemView_setModel_base((XAbstractItemView*)view, model);
    XListView_setModelColumn(view, self->m_modelColumn);
    /* 〔SP-03 复核修〕换挂视图同样承接当前根（Qt setView 后 view 的
       setRootIndex 口径）。 */
    xcombo_applyViewRoot(self, view);
    if (self->m_popupView) {
        /* 旧弹层视图是 activated 等信号的 Direct 发送方与弹层输入/绘制
           事件主体：若在视图自身信号链（activated→用户槽→setView）中
           被换，同步删会在其 mouseRelease→activated 发射帧返回途中释放
           结构体造成 UAF；延迟到事件循环归还后回收（对标 Qt setView）。 */
        XObject_deleteLater((XObject*)self->m_popupView);
    }
    self->m_popupView = view;
}

XAbstractItemModel* XComboBox_model(XComboBox* self)
{
    if (self) xcombo_syncModel(self);
    return self ? self->m_model : NULL;
}

/* ==================== 外部模型镜像（Qt：模型是唯一数据源） ====================
 * [Qt 对齐 2026-11-11] Qt 6.8 的 QComboBox 没有自己的条目表：count()/
 * itemText() 全部取自 d->model（本机探针：setModel 后 count 随模型=2、
 * currentText 取模型第 0 行；删除外部模型后 count=0、currentIndex=-1）。
 * 本实现的条目数组改为**模型的镜像**：模型信号驱动重建，条目写入
 * （addItem/insertItem/setItemText/removeItem/clear）在外部模型安装期间
 * 写回模型。角色值三层（[2026-11-26 角色单源] 订正旧文「图标不进外部
 * 模型」「UserRole 仍存平行数组」）：
 * - Display/Edit ⇒ 镜像文本（m_items）+ 模型单元格（Qt itemRole() 口径；
 *   外部模型安装期间 setItemText 回写镜像读的同一格）；
 * - DecorationRole ⇒ 模型角色表是事实源，m_itemIcons 是**内部图标缓存**
 *   （镜像在读时把它同步过来：setItemIcon / setItemData(DecorationRole)
 *   写模型同一格，外部模型直接给 DecorationRole 也会落到图标数组并进
 *   绘制链；Qt qcombobox.cpp:1772-1780 itemIcon 就是 model->data(
 *   DecorationRole)）；
 * - UserRole 及其余角色 ⇒ 模型角色表（m_roleCells，GAP-05），坐标即 Qt
 *   的 `index(i, modelColumn, root)`；m_itemData 只是 UserRole 的本地副本
 *   （模型不可写/无格可映射时读侧的回落，单参入口语义不丢）。
 *   内部懒建模型的条目增删同步为模型行增删 ⇒ 角色表随行平移；见
 *   insertItem/removeItem/clear 的镜像块。 */

/** @brief 当前安装的模型是否为外部（借用）模型。 */
static bool xcombo_hasExternalModel(const XComboBox* self)
{
    return self && self->m_model && !self->m_modelOwned;
}

/** @brief 当前根索引是否为「全量根」（对应 Qt 的无效 QModelIndex）。
 * @details X 侧无 QModelIndex 对象，缺省以 (0,0) 承载无效根（既有 API
 *          口径，xgui_demo_apitest_input 锁定）；负行/负列同样按无效根
 *          处理（调用方以 (-1,-1) 显式复位也安全）。
 *          **有界差异**：树模型的节点恰好位于 (0,0) 时无法被选作根
 *          （与 (0,0) 哨兵冲突），其余位置均按真实根节点处理。 */
static bool xcombo_rootIsFull(const XComboBox* self)
{
    return !self || self->m_rootRow < 0 || self->m_rootCol < 0 ||
           (self->m_rootRow == 0 && self->m_rootCol == 0);
}

static void xcombo_applyViewRoot(const XComboBox* self, XListView* view)
{
    XAbstractItemModel* model;
    XModelIndex rootIdx;
    if (!self || !view) return;
    /* 全量根哨兵（(0,0)/负坐标）⇒ 视图无效根 (-1,-1)；否则按 combo 的
       根解析口径转发。**(0,0) 直接下发会被视图当成真实叶根
       （rowCount=0 ⇒ 下拉列表为空）。**
       越界/非本模型坐标在 combo 侧是「无效根 ⇒ 等同全量根」
       （xcombo_modelRootRowCount 同口径），也必须翻译成视图无效根，
       否则视图会拒收该坐标并保留上一个真实根（combo 与下拉不一致）。 */
    if (xcombo_rootIsFull(self)) {
        XAbstractItemView_setRootIndex((XAbstractItemView*)view, -1, -1);
        return;
    }
    model = self->m_model;
    if (model) {
        rootIdx = XAbstractItemModel_indexTree(model, self->m_rootRow,
                                               self->m_rootCol, NULL);
        if (!XModelIndex_isValid(&rootIdx) &&
            !XAbstractItemModel_index(model, self->m_rootRow, self->m_rootCol,
                                      NULL, NULL)) {
            /* 平铺网格外 = 无效 QModelIndex = 全量根。 */
            XAbstractItemView_setRootIndex((XAbstractItemView*)view, -1, -1);
            return;
        }
    }
    XAbstractItemView_setRootIndex((XAbstractItemView*)view,
                                   self->m_rootRow, self->m_rootCol);
}

/** @brief 按当前根索引取可见行数（对标 Qt `model->rowCount(d->root)`）。
 * @details 全量根 ⇒ 顶层 rowCount；真实根 ⇒ 该节点的子行数
 *          （XAbstractItemModel_rowCountAt，§B2 树形层级）。
 *          无树节点时按坐标区分两种 Qt 情形：
 *          - 坐标在模型内 ⇒ `model->index(row,col)` 有效，是**叶子**根
 *            ⇒ `rowCount(leaf)==0`；
 *          - 坐标越界 ⇒ Qt 的 QModelIndex 无效，setRootModelIndex 存的是
 *            无效根 ⇒ 等同全量根（顶层 rowCount）。 */
static int xcombo_modelRootRowCount(const XComboBox* self)
{
    XModelIndex rootIdx;
    if (!self || !self->m_model) return 0;
    if (xcombo_rootIsFull(self))
        return XAbstractItemModel_rowCount(self->m_model);
    rootIdx = XAbstractItemModel_indexTree(self->m_model, self->m_rootRow,
                                           self->m_rootCol, NULL);
    if (XModelIndex_isValid(&rootIdx))
        return XAbstractItemModel_rowCountAt(self->m_model, &rootIdx);
    if (XAbstractItemModel_index(self->m_model, self->m_rootRow,
                                 self->m_rootCol, NULL, NULL))
        return 0; /* 有效叶子根。 */
    return XAbstractItemModel_rowCount(self->m_model); /* 无效根 = 全量根。 */
}

/** @brief 本地条目模型（未装外部模型）按根取可见行数。
 *
 *  Qt：QComboBox 恒以模型为数据源，`rowCount(d->root)` 对内部模型同样
 *  生效。本库本地条目是平行数组，懒建模型为 `m_itemCount × 1` 平面网格、
 *  无树节点 ⇒：
 *  - 全量根（(0,0) 哨兵 / 负坐标）⇒ m_itemCount；
 *  - 非全量根：内部模型已懒建 ⇒ 命中节点取子行数；网格内有效坐标是
 *    **叶子** ⇒ 0；越界坐标是无效 QModelIndex ⇒ 等同全量根；
 *  - 内部模型尚未懒建 ⇒ 按本地网格（行 0..m_itemCount-1 × 1 列）判叶子/
 *    无效根（与懒建后逐点同口径）。
 *  〔2026-12-05 SP-03〕本地 m_itemCount 的全部**可见性**消费端（count/
 *  itemText/itemData/currentIndex 收敛/搜索/弹层行数）统一经本入口服从根。 */
static int xcombo_localRootRowCount(const XComboBox* self)
{
    XModelIndex rootIdx;
    if (!self) return 0;
    if (xcombo_rootIsFull(self)) return self->m_itemCount;
    if (self->m_model) {
        rootIdx = XAbstractItemModel_indexTree(self->m_model, self->m_rootRow,
                                               self->m_rootCol, NULL);
        if (XModelIndex_isValid(&rootIdx))
            return XAbstractItemModel_rowCountAt(self->m_model, &rootIdx);
        if (XAbstractItemModel_index(self->m_model, self->m_rootRow,
                                     self->m_rootCol, NULL, NULL))
            return 0; /* 有效叶子根。 */
        return self->m_itemCount; /* 无效根 = 全量根。 */
    }
    if (self->m_rootRow >= 0 && self->m_rootCol >= 0 &&
        self->m_rootRow < self->m_itemCount && self->m_rootCol < 1)
        return 0; /* 懒建前的本地网格内坐标 = 有效叶子。 */
    return self->m_itemCount; /* 越界 = 无效根 = 全量根。 */
}

/** @brief count() 的统一取数（外部模型取根下模型行数，等价 Qt
 *         model->rowCount(root)；本地条目模型同样服从根）。
 *
 *  〔SP-03 复核修·high〕外部模型的 `m_items` 镜像只在 setModel/
 *  setRootModelIndex/模型信号槽重建，而公开 `XAbstractItemModel_
 *  appendTreeNode` 只 push 节点、**不发 rowsInserted** ⇒ 根被设置后动态
 *  挂子节点时「模型根下行数」会领先镜像，直接拿它当 `m_items` 下标会越界
 *  （甚至越过 m_itemCapacity）。本入口是所有可见性消费端的唯一计数闸：
 *  先按需惰性重建镜像，再返回**镜像实际行数** m_itemCount（重建失败时
 *  也绝不返回大于数组有效长度的数）⇒ itemText/findText/sizeHint 等以它
 *  为界的读取永远落在已初始化槽内。
 *  重建不发射信号（镜像只是缓存），与 Qt 的惰性 view 数据取数同性质。 */
static int xcombo_countInternal(const XComboBox* self)
{
    if (!self) return 0;
    if (xcombo_hasExternalModel(self)) {
        /* 模型根下可见行数与镜像不一致 ⇒ 按需重建（appendTreeNode 无信号
           路径的唯一收口；setModel/setRootModelIndex/信号槽之后此判为空）。 */
        if (xcombo_modelRootRowCount(self) != self->m_itemCount)
            xcombo_mirrorModel((XComboBox*)self);
        /* 返回镜像实际行数：镜像重建失败（reserve 失败）时 m_itemCount
           保持旧值，任何以本值为界的数组读取都不会越界。 */
        return self->m_itemCount;
    }
    return xcombo_localRootRowCount(self);
}

/** @brief 确保四个平行数组容量 >= need（新槽置空）。
 * @note  与既有 insertItem 的增长路径同型；这里把 data/icons/separators
 *        一并分配，镜像重建时无需再判空。 */
static bool xcombo_reserveItems(XComboBox* self, int need)
{
    int cap;
    XString** arr;
    XImage** imgs;
    bool* flags;
    int i;
    if (!self) return false;
    if (need <= self->m_itemCapacity) return true;
    cap = self->m_itemCapacity > 0 ? self->m_itemCapacity : 8;
    while (cap < need) cap *= 2;
    arr = (XString**)XRealloc_System(self->m_items,
                                     sizeof(XString*) * (size_t)cap);
    if (!arr) return false;
    self->m_items = arr;
    arr = (XString**)XRealloc_System(self->m_itemData,
                                     sizeof(XString*) * (size_t)cap);
    if (!arr) return false;
    self->m_itemData = arr;
    arr = (XString**)XRealloc_System(self->m_itemIcons,
                                     sizeof(XString*) * (size_t)cap);
    if (!arr) return false;
    self->m_itemIcons = arr;
    /* [P3-56] 解码缓存随容量同扩（懒解码数组，新槽置空）。 */
    imgs = (XImage**)XRealloc_System(self->m_itemImages,
                                     sizeof(XImage*) * (size_t)cap);
    if (!imgs) return false;
    self->m_itemImages = imgs;
    flags = (bool*)XRealloc_System(self->m_itemSeparators,
                                   sizeof(bool) * (size_t)cap);
    if (!flags) return false;
    self->m_itemSeparators = flags;
    for (i = self->m_itemCapacity; i < cap; ++i) {
        /* 〔SP-03 复核修〕m_items 新槽同样置空：镜像重建前的任何越界读
           （如模型动态 appendTreeNode 后 countInternal 先行）不得读到
           未初始化指针。 */
        self->m_items[i] = NULL;
        self->m_itemData[i] = NULL;
        self->m_itemIcons[i] = NULL;
        self->m_itemImages[i] = NULL;
        self->m_itemSeparators[i] = false;
    }
    self->m_itemCapacity = cap;
    return true;
}

/** @brief 根下第 index 个可见行 → 子索引（父内位置口径）。
 * @details 先走 indexTree(index,column,root)（行号连续的常见情形），再用
 *          childPosition 校验命中的子节点位置**确实是 index**；行号不从
 *          0 连续（根下从 (1,0)/(5,0) 起）时回退 childIndexAt 按位置取。
 *          〔2026-12-05 SP-03〕镜像/角色读写共用本入口，保证
 *          `model->index(i, modelColumn, d->root)` 的可见行语义。
 */
static XModelIndex xcombo_rootChildAt(const XAbstractItemModel* model,
                                      const XModelIndex* rootIdx, int index,
                                      int column)
{
    XModelIndex child;
    if (!model || !rootIdx || index < 0) return XModelIndex_invalid();
    child = XAbstractItemModel_indexTree(model, index, column, rootIdx);
    if (XModelIndex_isValid(&child) &&
        XAbstractItemModel_childPosition(model, rootIdx, &child) == index)
        return child;
    return XAbstractItemModel_childIndexAt(model, rootIdx, index, column);
}

/** @brief 按外部模型行/列重建条目文本镜像（图标/数据保留原下标内容）。
 * @details [Qt 对齐 2026-11-22] 根索引感知（对标 QComboBox 的
 *          `model->rowCount(d->root)` 与 `model->index(i, modelColumn,
 *          d->root)`，qcombobox.cpp:2114/2150 一带）：全量根读顶层行；
 *          真实根读该根节点的**子行**，文本取 `index(i, modelColumn,
 *          root)` 的 DisplayRole（§B2 树形层级经 XAbstractItemModel_
 *          indexTree/XModelIndex_data）。根不存在（平铺模型非零根等）
 *          ⇒ 镜像 0 行（Qt 叶子索引 rowCount==0 同口径）。 */
static void xcombo_mirrorModel(XComboBox* self)
{
    int rows;
    int i;
    bool rooted;
    XModelIndex rootIdx = XModelIndex_invalid();
    if (!xcombo_hasExternalModel(self)) return;
    rooted = !xcombo_rootIsFull(self);
    if (rooted) {
        rootIdx = XAbstractItemModel_indexTree(self->m_model, self->m_rootRow,
                                               self->m_rootCol, NULL);
        if (XModelIndex_isValid(&rootIdx)) {
            rows = XAbstractItemModel_rowCountAt(self->m_model, &rootIdx);
        } else if (XAbstractItemModel_index(self->m_model, self->m_rootRow,
                                             self->m_rootCol, NULL, NULL)) {
            rows = 0; /* 有效叶子根：Qt rowCount(leaf)==0。 */
        } else {
            /* 越界坐标 ⇒ Qt 的 QModelIndex 无效 ⇒ 退回全量根。 */
            rooted = false;
            rows = XAbstractItemModel_rowCount(self->m_model);
        }
    } else {
        rows = XAbstractItemModel_rowCount(self->m_model);
    }
    if (rows < 0) rows = 0;
    if (!xcombo_reserveItems(self, rows > 0 ? rows : 1)) return;
    for (i = 0; i < self->m_itemCount; ++i) {
        if (self->m_items[i]) {
            XClassDelete((XClass*)self->m_items[i]);
            self->m_items[i] = NULL;
        }
    }
    /* 缩容时释放超出行数的本地图标/数据（平行数组随条目对齐）。 */
    for (i = rows; i < self->m_itemCount; ++i) {
        if (self->m_itemData && self->m_itemData[i]) {
            XClassDelete((XClass*)self->m_itemData[i]);
            self->m_itemData[i] = NULL;
        }
        if (self->m_itemIcons && self->m_itemIcons[i]) {
            XClassDelete((XClass*)self->m_itemIcons[i]);
            self->m_itemIcons[i] = NULL;
        }
    }
    /* [2026-11-26 角色维度] 行数先落位再逐行填：下面的本地图标落盘
       （xcombo_applyItemIconLocal）按 m_itemCount 做条目界守卫——扩容时
       若等循环结束才赋值，新增行的 DecorationRole 会被自己的守卫挡掉
       （镜像长出新行却没有图标）。 */
    self->m_itemCount = rows;
    for (i = 0; i < rows; ++i) {
        const char* text = NULL;
        const XString* deco = NULL;
        if (rooted) {
            /* 〔SP-03〕可见行 i → 父内位置第 i 个子节点（含 internalId）。 */
            XModelIndex child = xcombo_rootChildAt(
                self->m_model, &rootIdx, i, self->m_modelColumn);
            if (XModelIndex_isValid(&child)) {
                const XString* value = XModelIndex_data(
                    &child, (int)XItemDataRole_DisplayRole);
                if (value) text = XString_toUtf8(value);
                deco = XModelIndex_data(&child,
                                        (int)XItemDataRole_DecorationRole);
            }
        } else {
            text = XAbstractItemModel_data_2(self->m_model, i,
                                             self->m_modelColumn);
            deco = XAbstractItemModel_dataRole(
                self->m_model, i, self->m_modelColumn,
                (int)XItemDataRole_DecorationRole);
        }
        self->m_items[i] = XString_create_utf8(text ? text : "");
        self->m_itemSeparators[i] = false;
        /* [2026-11-26 角色维度] DecorationRole 是图标的事实源（Qt
           qcombobox.cpp:1772-1780 itemIcon 即 `model->data(index,
           DecorationRole)`）：镜像到本控件图标平行数组，也就是内部
           图标缓存/绘制链取数处。**只走本地落盘**（xcombo_applyItemIconLocal
           不写模型）——否则「写模型 → dataChanged → 镜像再写模型」自激。
           同值跳过（dataChanged 每拍都来，重复路径不重建对象/不重解码）。 */
        {
            const char* want = deco ? XString_toUtf8(deco) : "";
            const char* cur = (self->m_itemIcons && self->m_itemIcons[i])
                                  ? XString_toUtf8(self->m_itemIcons[i]) : "";
            if (XStrcmp(want, cur) != 0)
                xcombo_applyItemIconLocal(self, i, deco);
        }
    }
}

/** @brief 模型变化后收敛当前项（Qt rowsInserted/rowsRemoved 的公共尾段）。
 * @details 口径（Qt 6.8 本机探针）：
 *          - 空模型 ⇒ currentIndex=-1（变化时发射 currentIndexChanged(-1)）；
 *          - 原无当前项且非空 ⇒ 第 0 行（模型首次填入自动选中，探针
 *            `m->setStringList(...)` 后 cur 0/text "p"）；
 *          - 当前项越界 ⇒ 末行（缩容后不悬空）。 */
static void xcombo_convergeCurrent(XComboBox* self)
{
    int rows;
    if (!self) return;
    rows = xcombo_countInternal(self);
    if (rows == 0) {
        if (self->m_currentIndex != -1) {
            self->m_currentIndex = -1;
            xcombo_changeCurrentIndex(self, -1);
        }
    } else if (self->m_currentIndex < 0) {
        self->m_currentIndex = 0;
        xcombo_changeCurrentIndex(self, 0);
    } else if (self->m_currentIndex >= rows) {
        self->m_currentIndex = rows - 1;
        xcombo_changeCurrentIndex(self, self->m_currentIndex);
    }
}

/** @brief rowsInserted 槽：重建镜像并把当前项之前插入的行静默计入索引。
 * @details Qt rowsInserted（qcombobox.cpp:1131-1153）：当前项索引作为持久
 *          索引静默右移（不发 currentIndexChanged），空模型首行插入时改走
 *          setCurrentIndex(0)（发射）。本函数按信号载荷 (first,last) 判方位。 */
static void xcombo_modelRowsInsertedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    int first = 0;
    int last = 0;
    int added;
    if (!self || !xcombo_hasExternalModel(self)) return;
    if (args) {
        first = XVarList_arg(args, int);
        last = XVarList_arg(args, int);
    }
    added = last - first + 1;
    if (added < 1) added = 1;
    {
        int oldCurrent = self->m_currentIndex;
        xcombo_mirrorModel(self);
        if (oldCurrent < 0)
            xcombo_convergeCurrent(self); /* 空→首行：发 currentIndexChanged(0) */
        else if (first <= oldCurrent) {
            self->m_currentIndex = oldCurrent + added; /* 静默平移。 */
            if (self->m_currentIndex >= self->m_itemCount)
                xcombo_convergeCurrent(self);
        }
    }
    xcombo_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

/** @brief rowsRemoved 槽：重建镜像并按移除位置收敛当前项。
 * @details 口径同本地 XComboBox_removeItem 的 rowsRemoved 分支：移除点
 *          在当前项之前 ⇒ 左移（发射，与既有实现一致）；移除当前项或当前
 *          项越界 ⇒ 取 min(rows-1, first)（Qt `qcombobox.cpp:1175-1185`）。 */
static void xcombo_modelRowsRemovedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    int first = 0;
    int last = 0;
    int removed;
    int oldCurrent;
    if (!self || !xcombo_hasExternalModel(self)) return;
    if (args) {
        first = XVarList_arg(args, int);
        last = XVarList_arg(args, int);
    }
    removed = last - first + 1;
    if (removed < 1) removed = 1;
    oldCurrent = self->m_currentIndex;
    xcombo_mirrorModel(self);
    if (self->m_itemCount == 0) {
        if (self->m_currentIndex != -1) {
            self->m_currentIndex = -1;
            xcombo_changeCurrentIndex(self, -1);
        }
    } else if (oldCurrent >= 0) {
        if (first + removed <= oldCurrent) {
            int next = oldCurrent - removed;
            if (next >= self->m_itemCount) next = self->m_itemCount - 1;
            self->m_currentIndex = next;
            xcombo_changeCurrentIndex(self, next);
        } else if (first <= oldCurrent) {
            int next = first < self->m_itemCount ? first : self->m_itemCount - 1;
            self->m_currentIndex = next;
            xcombo_changeCurrentIndex(self, next);
        }
    }
    if (self->m_currentIndex >= self->m_itemCount)
        xcombo_convergeCurrent(self);
    xcombo_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

/** @brief dataChanged 槽：重建文本镜像；当前行文本变化补发
 *         currentTextChanged（Qt dataChanged 分支，qcombobox.cpp:1088-1115）。
 * @note  roles 位掩码（本库 dataChanged 第 5 参；Display|Edit=0x5，见
 *        XAbstractItemModel.c 的 setData/xaim_setRoleCell 发射）**不含**
 *        Display/Edit 时只重建镜像、不重发 currentTextChanged——Qt 的
 *        dataChanged 分支只在文本角色变化时刷新条目文本/发信号；逐角色
 *        写入（setItemData_3 的自定义 role）不得伪装成"文本变了"。掩码
 *        为 0（「未指明角色」广播；role≥32 的写路径发 0）按**文本是否
 *        真变**判定（前后快照比对，= Qt updateCurrentText 的等值早退），
 *        故写 UserRole 不会蹦出内容没变的 currentTextChanged。 */
static void xcombo_modelDataChangedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    int topRow = 0;
    int bottomRow = 0;
    int rolesMask = 0;
    XString* oldCurrentText = NULL;
    const char* text;
    if (!self || !xcombo_hasExternalModel(self)) return;
    if (args) {
        topRow = XVarList_arg(args, int);
        (void)XVarList_arg(args, int); /* topCol（本库单列镜像不使用）。 */
        bottomRow = XVarList_arg(args, int);
        (void)XVarList_arg(args, int); /* bottomCol（单列镜像不使用）。 */
        rolesMask = XVarList_arg(args, int); /* roles 位掩码。 */
    }
    /* [2026-11-26 角色单源] 掩码 0（「未指明角色」广播；模型侧 ≥32 位角色
       如 UserRole=256 的写路径发 0，见 XAbstractItemModel.c 的
       xaim_setRoleCell）不能一律当文本变化：经组合框写 UserRole 现在会
       落模型角色表（itemData/setItemData 单源），若按文本角色处理就会蹦
       一条内容没变的 currentTextChanged。Qt 的口径是「收到 dataChanged
       就 updateCurrentText，文本相等即早退不发」（qcombobox.cpp:1088-
       1117 + :2920-2927）——故广播掩码一次文本快照前后比对，真变了才发。 */
    if (rolesMask == 0 && self->m_currentIndex >= 0) {
        const char* cur = XComboBox_itemText_2(self, self->m_currentIndex);
        oldCurrentText = XString_create_utf8(cur ? cur : "");
    }
    xcombo_mirrorModel(self);
    if (rolesMask != 0 &&
        (rolesMask & ((1 << (int)XItemDataRole_DisplayRole) |
                      (1 << (int)XItemDataRole_EditRole))) == 0) {
        /* 非文本角色变化：镜像照更新（防御性），文本信号不发。 */
        xcombo_updateSizeHint(self);
        XWidget_update((XWidget*)self);
        return;
    }
    if (rolesMask == 0) {
        const char* now;
        bool same;
        if (self->m_currentIndex < 0 && !oldCurrentText) {
            xcombo_updateSizeHint(self);
            XWidget_update((XWidget*)self);
            return;
        }
        now = self->m_currentIndex >= 0
                  ? XComboBox_itemText_2(self, self->m_currentIndex) : "";
        same = oldCurrentText
                   ? (XStrcmp(XString_toUtf8(oldCurrentText),
                              now ? now : "") == 0)
                   : false;
        if (same) {
            XClassDelete((XClass*)oldCurrentText);
            xcombo_updateSizeHint(self);
            XWidget_update((XWidget*)self);
            return;
        }
        if (oldCurrentText) {
            XClassDelete((XClass*)oldCurrentText);
            oldCurrentText = NULL;
        }
    }
    if (self->m_currentIndex >= topRow && self->m_currentIndex <= bottomRow) {
        text = XComboBox_itemText_2(self, self->m_currentIndex);
        if (!text) text = "";
        if (self->m_editable && self->m_lineEdit) {
            const char* edit = XLineEdit_text(self->m_lineEdit);
            if (!edit || XStrcmp(edit, text) != 0)
                XLineEdit_setText(self->m_lineEdit, text);
        }
        xcombo_emitText(self,
                        (size_t)XComboBox_currentTextChanged_signal(self, text),
                        text);
    }
    xcombo_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

/** @brief 模型销毁槽：清空引用与条目（Qt：模型删除后 count=0、cur=-1）。
 * @note  借用模型被外部释放时本组合框必须失联，否则后续 count/itemText
 *        读悬垂模型；槽内只清引用，不做 emit 以外的模型访问。 */
static void xcombo_modelDestroyedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    int i;
    (void)args;
    if (!self || !xcombo_hasExternalModel(self)) return;
    self->m_model = NULL;
    self->m_modelOwned = false;
    for (i = 0; i < self->m_itemCount; ++i) {
        if (self->m_items[i]) {
            XClassDelete((XClass*)self->m_items[i]);
            self->m_items[i] = NULL;
        }
        if (self->m_itemData && self->m_itemData[i]) {
            XClassDelete((XClass*)self->m_itemData[i]);
            self->m_itemData[i] = NULL;
        }
        if (self->m_itemIcons && self->m_itemIcons[i]) {
            XClassDelete((XClass*)self->m_itemIcons[i]);
            self->m_itemIcons[i] = NULL;
        }
        if (self->m_itemSeparators) self->m_itemSeparators[i] = false;
    }
    self->m_itemCount = 0;
    if (self->m_popupView)
        XAbstractItemView_setModel_base((XAbstractItemView*)self->m_popupView, NULL);
    if (self->m_currentIndex != -1) {
        self->m_currentIndex = -1;
        xcombo_changeCurrentIndex(self, -1);
    }
    xcombo_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

/** @brief 断开外部模型的全部信号连接（换模型/析构前调用）。 */
static void xcombo_detachModelSignals(XComboBox* self)
{
    XObject* m;
    if (!self || !self->m_model) return;
    m = (XObject*)self->m_model;
    XObject_disconnect(m, XSignal(XAbstractItemModel_rowsInserted_signal),
                         (XObject*)self, xcombo_modelRowsInsertedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_rowsRemoved_signal),
                         (XObject*)self, xcombo_modelRowsRemovedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_dataChanged_signal),
                         (XObject*)self, xcombo_modelDataChangedSlot);
    /* destroyed 信号标识经 XSignal 取（信号函数 = 标识，直接取函数地址，
     * 不能调用——调用会真的发射一次 destroyed）。 */
    XObject_disconnect(m, XSignal(XObject_destroyed_signal),
                         (XObject*)self, xcombo_modelDestroyedSlot);
}

void XComboBox_setModel(XComboBox* self, XAbstractItemModel* model)
{
    /* 对标 QComboBox::setModel（qcombobox.cpp:2038-2062）：
     * - 0 模型是空操作（Qt 告警后返回，不"清空释放"）；
     * - 同模型重复设置为空操作；
     * - 新模型**借用**，本控件不取得所有权；
     * - 只释放**本控件拥有**的旧模型（Qt：旧模型 parent 为本控件才
     *   delete，否则仅断开连接）。
     * [Qt 对齐 2026-11-11] 新模型是唯一数据源：装好后立即镜像其行文本，
     * 并挂 rowsInserted/rowsRemoved/dataChanged/destroyed 信号（见
     * xcombo_mirrorModel 段说明）。 */
    if (!self || !model || self->m_model == model) return;
    xcombo_detachModelSignals(self);
    if (self->m_popupView)
        XAbstractItemView_setModel_base((XAbstractItemView*)self->m_popupView,
                                        model);
    if (self->m_model && self->m_modelOwned) {
        /* 旧模型可能正被弹层视图的条目渲染/activated 发射链引用；
           延迟回收，避免信号在途时结构体被同步释放。 */
        XObject_deleteLater((XObject*)self->m_model);
    }
    self->m_model = model;
    self->m_modelOwned = false; /* 外部模型：借用，析构不释放。 */
    /* 对标 qcombobox.cpp:2071：setModel 末尾 `setRootModelIndex(
     * QModelIndex())` —— 换模型即复位为全量根（X 以 (0,0) 承载无效根），
     * 否则上一模型的根会错误沿用并让新模型镜像从旧根重建。 */
    self->m_rootRow = 0;
    self->m_rootCol = 0;
    /* 〔SP-03 复核修〕(0,0) 是 combo 全量根哨兵，转发给视图必须翻译成
       无效根，否则换模型后弹层把 (0,0) 当叶根 ⇒ 下拉空。 */
    if (self->m_popupView)
        xcombo_applyViewRoot(self, self->m_popupView);
    /* 换模型后旧内容作废：释放本地条目文本与平行载荷，按模型重建。 */
    {
        int i;
        for (i = 0; i < self->m_itemCount; ++i) {
            if (self->m_items[i]) {
                XClassDelete((XClass*)self->m_items[i]);
                self->m_items[i] = NULL;
            }
            if (self->m_itemData && self->m_itemData[i]) {
                XClassDelete((XClass*)self->m_itemData[i]);
                self->m_itemData[i] = NULL;
            }
            if (self->m_itemIcons && self->m_itemIcons[i]) {
                XClassDelete((XClass*)self->m_itemIcons[i]);
                self->m_itemIcons[i] = NULL;
            }
            if (self->m_itemSeparators) self->m_itemSeparators[i] = false;
        }
        self->m_itemCount = 0;
    }
    self->m_currentIndex = -1;
    xcombo_mirrorModel(self);
    /* 挂接模型信号（Qt 组合框对模型结构/数据/销毁全响应）。 */
    {
        XObject* m = (XObject*)model;
        XObject_connect(m, XSignal(XAbstractItemModel_rowsInserted_signal),
                          (XObject*)self, xcombo_modelRowsInsertedSlot,
                          XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_rowsRemoved_signal),
                          (XObject*)self, xcombo_modelRowsRemovedSlot,
                          XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_dataChanged_signal),
                          (XObject*)self, xcombo_modelDataChangedSlot,
                          XConnectionType_Direct);
        XObject_connect(m, XSignal(XObject_destroyed_signal),
                          (XObject*)self, xcombo_modelDestroyedSlot,
                          XConnectionType_Direct);
    }
    /* Qt 口径：setModel 后当前项按新模型重设——非空取 0（发射），空则 -1。 */
    if (self->m_itemCount > 0) {
        self->m_currentIndex = 0;
        xcombo_changeCurrentIndex(self, 0);
    }
    xcombo_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

int XComboBox_modelColumn(const XComboBox* self)
{ return self ? self->m_modelColumn : 0; }

void XComboBox_setModelColumn(XComboBox* self, int column)
{
    if (!self) return;
    self->m_modelColumn = column;
    if (self->m_popupView)
        XListView_setModelColumn(self->m_popupView, column);
    /* 外部模型：itemText 取自该列（Qt modelColumn 语义），换列即重镜像。 */
    if (xcombo_hasExternalModel(self)) {
        xcombo_mirrorModel(self);
        xcombo_convergeCurrent(self);
        xcombo_updateSizeHint(self);
        XWidget_update((XWidget*)self);
    }
}

void XComboBox_setRootModelIndex(XComboBox* self, int row, int col)
{
    XListView* view;
    if (!self) return;
    /* 对标 qcombobox.cpp:2125-2133 setRootModelIndex：
     *   `if (d->root == index) return;`
     *   `d->root = QPersistentModelIndex(index);`
     *   `view()->setRootIndex(index); update();`
     * 同值早退；随后把根转发给弹层视图（XAbstractItemView_setRootIndex
     * 虚槽）并按新根重建 combo 镜像（Qt 的条目就是模型行，本库镜像
     * 必须随根重枚举，否则 itemText/count 仍按顶层）。 */
    if (self->m_rootRow == row && self->m_rootCol == col) return;
    self->m_rootRow = row;
    self->m_rootCol = col;
    view = XComboBox_view(self); /* 对标 view()：懒建视图（Qt 恒有视图）。 */
    /* 〔SP-03 复核修〕combo 哨兵 → 视图无效根翻译后再转发。 */
    if (view)
        xcombo_applyViewRoot(self, view);
    /* 外部模型的条目由根重建；本地条目模型（未装外部模型）的条目数组
     * 不动，但 count/itemText/itemData/currentIndex 等**可见性消费端**
     * 统一经 xcombo_countInternal 服从根（〔SP-03〕：非全量根时内部模型
     * 的坐标是叶子 ⇒ 可见 0 行；越界 = 无效根 = 全量根）。两种模型都
     * 需要按新可见行数收敛当前项并刷新尺寸/重绘（Qt setRootModelIndex
     * 的 update 语义）。 */
    if (xcombo_hasExternalModel(self))
        xcombo_mirrorModel(self);
    /* 〔SP-03〕两种模型都按新根可见行数收敛当前项（本地模型非全量根 ⇒
       可见 0 行 ⇒ currentIndex=-1；复位后收敛到 0）。 */
    xcombo_convergeCurrent(self);
    xcombo_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

void XComboBox_rootModelIndex(const XComboBox* self, int* row, int* col)
{
    /* 对标 qcombobox.cpp:2114-2119 rootModelIndex()：回读存储的根。
     * X 的无效根以 (0,0) 平铺承载（见 xcombo_rootIsFull）。 */
    if (row) *row = self ? self->m_rootRow : 0;
    if (col) *col = self ? self->m_rootCol : 0;
}

void XComboBox_setValidator(XComboBox* self, void* validator)
{
    /* 不透明承载入口（见头文件 @warning 与 .c 的「为什么是两个入口」）：
     * 只保存、**零解引用**——调用方可传任意载荷（既有回归锁就传
     * `static int` 地址与组合框自身指针）。真正的校验接线走类型化入口
     * XComboBox_setRegularExpressionValidator（§B10）或 XComboBox_
     * setValidator_2（§validator）。
     * 三入口共用同一读取面 ⇒ 本入口**总是**断掉已接线的正则/类型化
     * 校验器（它无法判断新载荷是什么类型，留着旧接线会让 validator()
     * 说 A、行编辑却在按 B 校验）。
     * **零解引用红线逐字保留**：下面只写本壳自有字段、只经
     * xcombo_applyValidator 按身份摘除本壳装的钩子；`validator` 载荷
     * 从头到尾只被当作 void* 值保存进 m_validator，没有任何解引用、
     * 嗅探或类型判定（对 static int / 组合框自身指针同样安全）。 */
    if (!self) return;
    self->m_validator = validator;
    self->m_regexValidator = NULL;
    self->m_validatorObject = NULL;
    xcombo_applyValidator(self);
}

void* XComboBox_validator(const XComboBox* self)
{
    if (!self) return NULL;
    /* Qt 6.8 qcombobox.cpp:1927-1930 `return d->lineEdit ?
       d->lineEdit->validator() : nullptr`：可编辑态以**行编辑**为事实源。
       旧实现只读本壳 m_validator ⇒ 外部 setLineEdit 自带的类型化校验器
       读不到（假 NULL）。无类型化校验器（正则钩子/不透明载荷）时回落
       本壳存储面，保持既有三入口共用读取面契约。 */
    if (self->m_editable && self->m_lineEdit) {
        XValidator* typed = XLineEdit_validatorObject(self->m_lineEdit);
        if (typed) return (void*)typed;
    }
    return self->m_validator;
}

void XComboBox_setValidator_2(XComboBox* self, XValidator* validator)
{
    if (!self) return;
    /* §validator 类型化入口：编译期按 XValidator* 把关（与不透明
     * setValidator(void*) 的零解引用契约互补）。三入口互斥：清掉正则
     * 接线，m_validator 单一读取面回读同一指针。借用，不取得所有权。 */
    self->m_validator = (void*)validator;
    self->m_regexValidator = NULL;
    self->m_validatorObject = validator;
    xcombo_applyValidator(self);
}

XValidator* XComboBox_validatorObject(const XComboBox* self)
{
    if (!self) return NULL;
    /* 与 XComboBox_validator 同一「行编辑优先」口径：可编辑态回读内嵌
       行编辑的类型化校验器（Qt validator() 的语义），无则回落本壳。 */
    if (self->m_editable && self->m_lineEdit) {
        XValidator* typed = XLineEdit_validatorObject(self->m_lineEdit);
        if (typed) return typed;
    }
    return self->m_validatorObject;
}

#if XRegularExpression_ON
void XComboBox_setRegularExpressionValidator(
        XComboBox* self, XRegularExpressionValidator* validator)
{
    if (!self) return;
    /* 两入口共用 m_validator（validator() 单一读取面，对标 Qt 的
     * `d->lineEdit->validator()` 只读一处）。§validator：本入口同样清掉
     * 类型化面（三入口互斥），保证行编辑单一事实源。 */
    self->m_validator = (void*)validator;
    self->m_regexValidator = validator;
    self->m_validatorObject = NULL;
    xcombo_applyValidator(self);
}

XRegularExpressionValidator* XComboBox_regularExpressionValidator(
        const XComboBox* self)
{ return self ? self->m_regexValidator : NULL; }
#endif /* XRegularExpression_ON */

void XComboBox_setItemDelegate(XComboBox* self, void* delegate)
{
    /* [P3-57 / 2026-11-22 Qt 对齐] 转发弹层视图（qcombobox.cpp:2000-2019：
     * `view()->setItemDelegate(delegate)`）——视图编辑/绘制解析按
     * XItemDelegate* 虚表分派（行级→列级→本指针→内建默认委托，
     * XAbstractItemView.c xaiv_resolveDelegate）。委托为**借用**语义，
     * 组合框与视图都不取得所有权（本仓既有契约，不改）。
     * NULL 语义：[2026-11-26 收口] 与 Qt 逐点一致——**拒绝**（保留原委托）。
     * qcombobox.cpp:2006-2013：
     * `if (Q_UNLIKELY(!delegate)) { qWarning("QComboBox::setItemDelegate:
     * cannot set a 0 delegate"); return; }`。此前本入口把 NULL 解释为
     * 「卸下显式委托、回落默认委托」，可观察结果与本库自身契约就是两套
     * 口径（默认委托归视图所有 ⇒ 卸不下也换不回；已装自定义委托后再传
     * NULL 会把用户的委托静默换掉）。现按 Qt 拒绝并告警（X 无 qWarning，
     * 以 XPrintf 留痕，先例 XSplitter.c/替换控件告警）。复位到默认委托
     * 的能力仍由「装一个默认委托实例」表达（Qt 同——它也不提供 NULL 卸装）。 */
    XAbstractItemView* view;
    if (!self) return;
    if (!delegate) {
        XPrintf("[XComboBox] setItemDelegate: cannot set a 0 delegate\n");
        return;
    }
    view = (XAbstractItemView*)XComboBox_view(self);
    if (!view) return;
    XAbstractItemView_setItemDelegate(view, delegate);
}

void* XComboBox_itemDelegate(const XComboBox* self)
{
    /* [P3-57 / 2026-11-22 Qt 对齐] 读弹层视图的生效委托
     * （qcombobox.cpp:1986-1990 `return view()->itemDelegate();`）。
     * Qt 的 QAbstractItemView 构造即持有默认 QComboBoxDelegate，故
     * itemDelegate() 恒非 NULL；本库视图的默认委托由
     * XAbstractItemView_resolveDelegate 懒创建并**归弹层视图所有**
     * （m_defaultDelegate，VXAbstractItemView_deinit 释放）——弹层视图
     * 本身归本组合框所有并在 VXComboBox_deinit 释放，故默认委托的生命
     * 周期闭合于组合框析构。行/列号取 -1：只解析「显式委托 → 默认委托」
     * 两层，不卷入行级/列级覆盖（Qt QComboBox::itemDelegate() 返回的是
     * 视图整体委托）。 */
    XListView* view;
    if (!self) return NULL;
    view = XComboBox_view((XComboBox*)self); /* 懒建同 Qt view()。 */
    if (!view) return NULL;
    return XAbstractItemView_resolveDelegate((XAbstractItemView*)view, -1, -1);
}

XString* XComboBox_inputMethodQuery(XComboBox* self, int query)
{
    XString* out = XString_create();
    if (!out) return NULL;
    (void)query; /* 简化承载：仅编辑文本类查询；其余返回空文本。 */
    if (self && self->m_editable && self->m_lineEdit)
        XString_assign_utf8(out, XLineEdit_text(self->m_lineEdit));
    else {
        XString* cur = XComboBox_currentText(self);
        if (cur) {
            XString_assign(out, cur);
            XClassDelete((XClass*)cur);
        }
    }
    return out;
}

XVariant* XComboBox_inputMethodQuery_2(XComboBox* self, int query,
                                       const XVariant* argument)
{
    /* 对标 QComboBox::inputMethodQuery(Qt::InputMethodQuery, const QVariant&)
     * （qcombobox.h:161）。Qt 6.8 本机探针（只读/可编辑两态，单参/双参各
     * 一遍）：
     *  - 可编辑 ⇒ ImCursorRectangle/ImSurroundingText/ImCursorPosition
     *    三项与**内嵌行编辑框**的同名查询逐项相等（rect QRect(66,0 9x19)、
     *    text "HelloWorldLongText"、pos 11），双参结果与单参一致；
     *  - 只读 ⇒ ImCursorRectangle 为 QWidget 缺省的 (w/2,0,1,h)，其余两项
     *    为无效变体；
     *  - 非空 argument 不改变结果。
     * 本实现：可编辑态把这三项转发行编辑框（走 XWidget_inputMethodQuery_base
     * 虚槽，行编辑自身重载），其余查询一律回落基类控件实现；argument 为
     * 借用承载（当前无查询项消费，Qt 的行编辑实现同样忽略它）。 */
    if (!self) return NULL;
#if XINPUTMETHOD_ON
    /* 统一走 XWidget_inputMethodQuery_base：它按 EXWidget_InputMethodQuery
       虚槽分派 ⇒ 本类 VXComboBox_inputMethodQuery 对**所有** query 做
       「行编辑优先 / 基类回落」（此前这里只对三项手工转发，其余查询
       错误地落在组合框基类而非行编辑）。 */
    (void)argument;
    return XWidget_inputMethodQuery_base((const XWidget*)self,
                                    (XInputMethodQuery)query);
#else
    /* 输入法子系统裁剪（XINPUTMETHOD_ON=0）：XWidget_inputMethodQuery_base 不
     * 参与编译，本重载按 Qt「无效 QVariant」口径返回 NULL。 */
    (void)query;
    (void)argument;
    return NULL;
#endif /* XINPUTMETHOD_ON */
}

int XComboBox_currentIndex(const XComboBox* self)
{
    return self ? self->m_currentIndex : -1;
}

/** @brief 当前项变更的统一出口（对标 QComboBoxPrivate::setCurrentIndex 尾
 *  部 + emitCurrentIndexChanged，qcombobox.cpp:2157-2185/1421-1431）：行编
 *  辑回填 → currentIndexChanged(index) → currentTextChanged(text)。
 *  去重判定（indexChanged）由调用方承担；可编辑回填对标
 *  qcombobox.cpp:2165-2171（itemText 写回行编辑，分叉态收敛）。 */
static void xcombo_changeCurrentIndex(XComboBox* self, int index)
{
    if (!self) return;
    /* 可编辑时程序化置当前项回填内嵌编辑框（对标 Qt
     * QComboBoxPrivate::updateLineEdit）：currentText 分叉态口径
     * 「程序化置当前项后一致」（见 xcombo_editTextSource 注），回填后
     * 编辑框与当前项文本同步、分叉态收敛，currentTextChanged 载荷才
     * 能取到当前项文本而非残留编辑文本。须在发射前回填。 */
    if (self->m_editable && self->m_lineEdit) {
        const char* itemText =
            (index >= 0 && index < xcombo_countInternal(self) &&
             self->m_items[index])
                ? XString_toUtf8(self->m_items[index]) : "";
        const char* edit = XLineEdit_text(self->m_lineEdit);
        if (!edit || XStrcmp(edit, itemText ? itemText : "") != 0)
            XLineEdit_setText(self->m_lineEdit,
                              itemText ? itemText : "");
        /* §B10：当前项换了 ⇒ 有没有图标可能变 ⇒ 行编辑让位宽随之变
         * （Qt setCurrentIndex 内 `updateLineEditGeometry()`，
         * qcombobox.cpp:2188）。 */
        xcombo_syncLineEditGeometry(self);
    }
    xcombo_emitInt(self, (size_t)XComboBox_currentIndexChanged_signal(self, index), index);
    /* Qt 6.8 emitCurrentIndexChanged（qcombobox.cpp:1421-1433）：
       可编辑态 lineEdit.textChanged 已直连 currentTextChanged，切换条目
       回填不再重复发；只读态走 updateCurrentText，文本真变才发（此前 X
       无条件发 ⇒ 同文本的两个条目互切会蹦一条内容没变的信号）。 */
    if (!(self->m_editable && self->m_lineEdit))
        xcombo_updateCurrentText(self, XComboBox_currentText_2(self));
    XWidget_update((XWidget*)self);
}
/** @brief 可编辑模式下取行编辑显示值作为 currentText 来源（分叉态）。
 * @note  对标 Qt 6.8 文档 currentText 语义：editable 时 "current text
 *  is the value displayed by the line edit"。本封装只在编辑框文本与
 *  当前项文本分叉（用户正在编辑/程序化 setEditText 且未命中项）时
 *  返回编辑框文本；两者同步（采纳回填/程序化置当前项后一致）时返回
 *  NULL 走当前项文本路径，保证 _2 版本借用指针口径稳定。不可编辑或
 *  无编辑框恒返回 NULL。 */
static const char* xcombo_editTextSource(const XComboBox* self)
{
    const char* edit;
    if (!self || !self->m_editable || !self->m_lineEdit) return NULL;
    edit = XLineEdit_text(self->m_lineEdit);
    if (!edit) return NULL;
    if (self->m_currentIndex >= 0 &&
        self->m_currentIndex < xcombo_countInternal(self) &&
        self->m_items[self->m_currentIndex]) {
        const char* item = XString_toUtf8(self->m_items[self->m_currentIndex]);
        if (item && XStrcmp(item, edit) == 0)
            return NULL; /* 同步态：编辑框显示的就是当前项文本。 */
    }
    return edit;
}

XString* XComboBox_currentText(const XComboBox* self)
{
    const char* edit = xcombo_editTextSource(self);
    if (edit) return XString_create_utf8(edit);
    if (self && self->m_currentIndex >= 0 &&
        self->m_currentIndex < xcombo_countInternal(self) &&
        self->m_items[self->m_currentIndex])
        return XString_create_copy(self->m_items[self->m_currentIndex]);
    return XString_create();
}
const char* XComboBox_currentText_2(const XComboBox* self)
{
    const char* edit = xcombo_editTextSource(self);
    const char* text;
    if (edit) return edit;
    if (!self || self->m_currentIndex < 0 ||
        self->m_currentIndex >= xcombo_countInternal(self) ||
        !self->m_items[self->m_currentIndex])
        return "";
    /* Qt 的 currentText() 对空项返回**空 QString 而非 null**；
     * XString_toUtf8 对空串返回 NULL（XString.c 空串早退），此处归一为
     * ""——与下方无效索引的 "" 保持同一契约（QComboBox::itemText 同）。 */
    text = XString_toUtf8(self->m_items[self->m_currentIndex]);
    return text ? text : "";
}
XString* XComboBox_itemText(const XComboBox* self, int index)
{
    /* 〔SP-03〕条目可见界服从根（本地条目模型设根后可见行数可为 0）。 */
    if (self && index >= 0 && index < xcombo_countInternal(self) &&
        self->m_items[index])
        return XString_create_copy(self->m_items[index]);
    return NULL;
}
const char* XComboBox_itemText_2(const XComboBox* self, int index)
{
    const char* text;
    if (self && index >= 0 && index < xcombo_countInternal(self) &&
        self->m_items[index]) {
        text = XString_toUtf8(self->m_items[index]);
        /* 空项（分隔条/空文本项）归一为 ""：Qt itemText() 返回空 QString，
         * 调用方不会得到 null；无效索引同样返回 ""。 */
        return text ? text : "";
    }
    return "";
}
int XComboBox_findText(const XComboBox* self, const XString* text)
{
    int i;
    if (!self || !text) return -1;
    /* 等价 findText(text, MatchExactly|MatchCaseSensitive)（QComboBox 缺省）。 */
    return XComboBox_findText_3(self, XString_toUtf8(text),
                                (unsigned)(XComboBoxMatchExactly |
                                           XComboBoxMatchCaseSensitive));
}
int XComboBox_findText_2(const XComboBox* self, const char* text)
{
    return XComboBox_findText_3(self, text,
                                (unsigned)(XComboBoxMatchExactly |
                                           XComboBoxMatchCaseSensitive));
}

/** @brief 单次查找的匹配上下文（正则/通配编译一次，逐项复用）。
 * @details 所有权：regex 归本上下文，xcombo_matchCtxClear 释放。非正则/
 *          通配类型恒 NULL；正则模式**无效**（编译失败）或分配失败时也
 *          保持 NULL —— 此时匹配恒不命中（fail-closed：findText/findData
 *          返回 -1，不崩，也不静默降级成字符串比较）。 */
typedef struct XComboMatchCtx
{
    unsigned flags;   /**< 本次查找的 XComboBoxMatchFlag 位组合。 */
    void*    regex;   /**< XRegularExpression*（仅正则/通配；本上下文拥有）。 */
} XComboMatchCtx;

/** @brief 建立查找上下文（正则/通配模式在此编译一次）。
 * @details 逐条对齐 Qt 6.8 QAbstractItemModel::match
 *          （qabstractitemmodel.cpp:2545-2576）：
 *          - MatchRegularExpression：模式**不自动锚定**，按
 *            `QString::contains(QRegularExpression)` 语义做子串搜索；
 *            大小写由 MatchCaseSensitive 决定（缺省不敏感）；
 *          - MatchWildcard：`wildcardToRegularExpression(value,
 *            NonPathWildcardConversion)`（同文件 :2555-2561）——该转换
 *            **自带 \A(?:...)\z 锚点**（qregularexpression.cpp:1930-2045），
 *            故通配是整串匹配，`*` 不跨路径分隔符的差异由 NonPath 档消除；
 *            大小写同样由 MatchCaseSensitive 决定（缺省不敏感）。
 *          两个分支都复用框架现成 XRegularExpression（铁律：框架有的
 *          绝不手搓）。 */
static void xcombo_matchCtxInit(XComboMatchCtx* ctx, const char* needle,
                                unsigned flags)
{
    unsigned type;
    bool cs;
    if (!ctx) return;
    ctx->flags = flags;
    ctx->regex = NULL;
    type = flags & (unsigned)XComboBoxMatchTypeMask;
    cs = (flags & (unsigned)XComboBoxMatchCaseSensitive) != 0u;
#if XRegularExpression_ON
    if (type == (unsigned)XComboBoxMatchRegularExpression) {
        XRegularExpression* expr = XRegularExpression_create_utf8(
            needle ? needle : "",
            cs ? XRegularExpression_NoPatternOption
               : XRegularExpression_CaseInsensitiveOption);
        if (expr && !XRegularExpression_isValid(expr)) {
            XClassDelete((XClass*)expr);
            expr = NULL; /* 无效模式：fail-closed。 */
        }
        ctx->regex = expr;
    } else if (type == (unsigned)XComboBoxMatchWildcard) {
        XString* pattern = XString_create_utf8(needle ? needle : "");
        if (pattern) {
            XStringView view = XStringView_create_string(pattern);
            XRegularExpression* expr = XRegularExpression_fromWildcard(
                &view,
                cs ? XChar_CaseSensitive : XChar_CaseInsensitive,
                XRegularExpression_NonPathWildcardConversion);
            XClassDelete((XClass*)pattern);
            if (expr && !XRegularExpression_isValid(expr)) {
                XClassDelete((XClass*)expr);
                expr = NULL; /* 转换失败：fail-closed。 */
            }
            ctx->regex = expr;
        }
    }
#else
    (void)type;
    (void)cs;
    (void)needle;
#endif
}

/** @brief 释放查找上下文持有的正则对象（可重复调用）。 */
static void xcombo_matchCtxClear(XComboMatchCtx* ctx)
{
    if (ctx && ctx->regex) {
        XClassDelete((XClass*)ctx->regex);
        ctx->regex = NULL;
    }
}

/** @brief 单个字符串按 Qt::MatchFlags 匹配（Qt 6.8 本机探针口径）。
 * @details - MatchExactly：QVariant/QString 相等比较，**恒大小写敏感**
 *            （探针：MatchExactly 不带 MatchCaseSensitive 时 "RED" 不命中
 *            "red"，QAbstractItemModel::match 的 MatchExactly 分支走
 *            `value == idxData`）；
 *          - MatchContains/StartsWith/EndsWith：缺省大小写不敏感，带
 *            MatchCaseSensitive 才敏感（探针 contains/starts/ends 均命中）；
 *          - MatchFixedString：按字符串比较（与 Contains 等组合时同普通
 *            子串语义）；
 *          - MatchRegularExpression/MatchWildcard：用 ctx 里预编译的
 *            XRegularExpression 匹配（Qt 语义见 xcombo_matchCtxInit）；
 *            ctx->regex 为 NULL（无效模式）⇒ 恒不命中。 */
static bool xcombo_matchUtf8(const char* haystack, const char* needle,
                             const XComboMatchCtx* ctx)
{
    unsigned flags;
    unsigned type;
    bool cs;
    bool hit;
    size_t hl;
    size_t nl;
    (void)hit; /* 正则引擎关闭时该局部不参与计算。 */
    if (!haystack || !needle || !ctx) return false;
    flags = ctx->flags;
    type = flags & (unsigned)XComboBoxMatchTypeMask;
    cs = (flags & (unsigned)XComboBoxMatchCaseSensitive) != 0u;
    switch (type) {
    case (unsigned)XComboBoxMatchRegularExpression:
    case (unsigned)XComboBoxMatchWildcard:
#if XRegularExpression_ON
        if (ctx->regex) {
            /* NormalMatch：同 QRegularExpression 的默认匹配，允许在主题
             * 任意位置命中（Qt 的 t.contains(rx)）；通配模式自身已锚定。 */
            XRegularExpressionMatch* match = XRegularExpression_match_utf8(
                (const XRegularExpression*)ctx->regex, haystack, 0,
                XRegularExpression_NormalMatch,
                XRegularExpression_NoMatchOption);
            hit = match != NULL &&
                  XRegularExpressionMatch_isValid(match) &&
                  XRegularExpressionMatch_hasMatch(match);
            if (match) XClassDelete((XClass*)match);
            return hit;
        }
#endif
        return false; /* 无效正则/通配：fail-closed。 */
    case (unsigned)XComboBoxMatchContains: {
        size_t i;
        hl = XStrlen(haystack);
        nl = XStrlen(needle);
        if (nl == 0) return true;
        if (nl > hl) return false;
        for (i = 0; i + nl <= hl; ++i) {
            if (cs ? (XStrncmp(haystack + i, needle, nl) == 0)
                   : (XStrncasecmp(haystack + i, needle, nl) == 0))
                return true;
        }
        return false;
    }
    case (unsigned)XComboBoxMatchStartsWith:
        nl = XStrlen(needle);
        return cs ? (XStrncmp(haystack, needle, nl) == 0)
                  : (XStrncasecmp(haystack, needle, nl) == 0);
    case (unsigned)XComboBoxMatchEndsWith: {
        hl = XStrlen(haystack);
        nl = XStrlen(needle);
        if (nl == 0) return true;
        if (nl > hl) return false;
        return cs ? (XStrncmp(haystack + hl - nl, needle, nl) == 0)
                  : (XStrncasecmp(haystack + hl - nl, needle, nl) == 0);
    }
    case (unsigned)XComboBoxMatchExactly:
    case (unsigned)XComboBoxMatchFixedString:
    default:
        /* MatchExactly：Qt 走 QVariant 相等 ⇒ 恒大小写敏感（探针口径）。 */
        return cs ? (XStrcmp(haystack, needle) == 0)
                  : (type == (unsigned)XComboBoxMatchExactly
                         ? (XStrcmp(haystack, needle) == 0)
                         : (XStrcasecmp(haystack, needle) == 0));
    }
}

int XComboBox_findText_3(const XComboBox* self, const char* text,
                         unsigned flags)
{
    XComboMatchCtx ctx;
    int i;
    int result = -1;
    if (!self || !text) return -1;
    /* 正则/通配只编译一次，逐项复用（无效模式 ⇒ ctx.regex NULL ⇒ 全不
     * 命中，findText 返回 -1，失败闭合）。 */
    xcombo_matchCtxInit(&ctx, text, flags);
    /* 〔SP-03〕搜索域取根下可见行数（Qt 的 match 只走 model root 行）。 */
    for (i = 0; i < xcombo_countInternal(self); ++i) {
        if (!self->m_items[i]) continue;
        if (xcombo_matchUtf8(XString_toUtf8(self->m_items[i]), text, &ctx)) {
            result = i;
            break;
        }
    }
    xcombo_matchCtxClear(&ctx);
    return result;
}

void XComboBox_setCurrentIndex(XComboBox* self, int index)
{
    int old;
    if (!self) return;
    if (index < -1) index = -1;
    /* 对标 qcombobox.cpp:2150-2152 setCurrentIndex：index>=0 时以
     * model->index(index,...) 构造——越界行号给出无效模型索引，
     * QComboBoxPrivate::setCurrentIndex 置 currentIndex 为无效
     * （currentIndex() 读 -1），并经 emitCurrentIndexChanged 发射
     * currentIndexChanged(-1)/currentTextChanged("")。不钳位到末项。 */
    /* 〔SP-03〕越界判据取根下可见行数（Qt model->index(index,…,root)）。 */
    if (index >= xcombo_countInternal(self)) index = -1;
    old = self->m_currentIndex;
    if (index == old) return;
    self->m_currentIndex = index;
    xcombo_changeCurrentIndex(self, index);
}

void XComboBox_setCurrentText(XComboBox* self, const XString* text)
{
    int idx;
    if (!self || !text) return;
    /* Qt 6.8 qcombobox.cpp:2157-2166：可编辑态**只** setEditText（即使
       文本命中条目也不改 currentIndex——setEditText 仅 lineEdit->setText）；
       非可编辑才 findText + setCurrentIndex。旧实现的「命中即改索引」在
       可编辑态与 Qt 相反，会让程序化改编辑文本悄悄移动当前项。 */
    if (self->m_editable) {
        XComboBox_setEditText(self, text);
        return;
    }
    idx = XComboBox_findText(self, text);
    if (idx >= 0) XComboBox_setCurrentIndex(self, idx);
}
void XComboBox_setCurrentText_2(XComboBox* self, const char* text)
{
    int idx;
    if (!self || !text) return;
    if (self->m_editable) {
        XComboBox_setEditText_2(self, text);
        return;
    }
    idx = XComboBox_findText_2(self, text);
    if (idx >= 0) XComboBox_setCurrentIndex(self, idx);
}

void XComboBox_clearEditText(XComboBox* self)
{
    if (self && self->m_lineEdit) XLineEdit_clear(self->m_lineEdit);
}
void XComboBox_setEditText(XComboBox* self, const XString* text)
{
    if (self && self->m_lineEdit && text)
        XLineEdit_setText(self->m_lineEdit, XString_toUtf8(text));
}
void XComboBox_setEditText_2(XComboBox* self, const char* text)
{
    if (self && self->m_lineEdit) XLineEdit_setText(self->m_lineEdit, text);
}

void XComboBox_insertItem(XComboBox* self, int index, const XString* text)
{
    XString* copy;
    if (!self || !text) return;
    /* 对标 Qt：index = qBound(0, index, itemCount)（负数插到最前、
       超出项数则追加到尾部）。 */
    if (index < 0) index = 0;
    if (index > self->m_itemCount) index = self->m_itemCount;
    /* 对标 qcombobox.cpp:2310-2312 insertItem：钳位后 index>=maxCount
       直接返回（容量满时不插入、不从尾部挤掉既有条目）。 */
    if (index >= self->m_maxCount) return;
    /* [Qt 对齐 2026-11-11] 外部模型是唯一数据源：插入写到模型行
       （insertRows + setData），镜像由模型信号驱动（Qt 的
       QComboBox::insertItem 就是往 d->model 插行）。 */
    if (xcombo_hasExternalModel(self)) {
        int row = index;
        if (XAbstractItemModel_columnCount(self->m_model) == 0)
            XAbstractItemModel_insertColumns(self->m_model, 0, 1);
        if (!XAbstractItemModel_insertRows(self->m_model, row, 1)) return;
        XAbstractItemModel_setData(self->m_model, row, self->m_modelColumn,
                                   text);
        while (xcombo_countInternal(self) > self->m_maxCount)
            XAbstractItemModel_removeRows(
                self->m_model, xcombo_countInternal(self) - 1, 1);
        return;
    }
    if (self->m_itemCount >= self->m_itemCapacity) {
        /* 四组平行数组（文本/数据/图标/分隔标记）一并扩容（新槽置空）。 */
        if (!xcombo_reserveItems(self, self->m_itemCount + 1)) return;
    }
    copy = XString_create_copy(text);
    if (!copy) return;
    XMemmove(&self->m_items[index + 1], &self->m_items[index],
             sizeof(XString*) * (size_t)(self->m_itemCount - index));
    if (self->m_itemData)
        XMemmove(&self->m_itemData[index + 1], &self->m_itemData[index],
                 sizeof(XString*) * (size_t)(self->m_itemCount - index));
    if (self->m_itemIcons)
        XMemmove(&self->m_itemIcons[index + 1], &self->m_itemIcons[index],
                 sizeof(XString*) * (size_t)(self->m_itemCount - index));
    if (self->m_itemImages)
        XMemmove(&self->m_itemImages[index + 1], &self->m_itemImages[index],
                 sizeof(XImage*) * (size_t)(self->m_itemCount - index));
    if (self->m_itemSeparators)
        XMemmove(&self->m_itemSeparators[index + 1],
                 &self->m_itemSeparators[index],
                 sizeof(bool) * (size_t)(self->m_itemCount - index));
    self->m_items[index] = copy;
    if (self->m_itemData) self->m_itemData[index] = NULL;
    if (self->m_itemIcons) self->m_itemIcons[index] = NULL;
    if (self->m_itemImages) self->m_itemImages[index] = NULL;
    if (self->m_itemSeparators) self->m_itemSeparators[index] = false;
    ++self->m_itemCount;
    /* [2026-11-26 角色维度] 内部懒建模型的**行结构跟随**：逐角色数据挂在
       模型行上（itemData_3/setItemData_3），行结构与条目必须锁步，否则
       插入后角色表不随行平移会把 A 的角色值挂到 B 上。模型已存在时按
       Qt 口径（QComboBox::insertItem 就是往 d->model 插行）插一行并回填
       文本；模型尚未创建时不主动创建（懒建时 xcombo_syncModel 直接按
       m_itemCount 建维度，无历史角色条目要维护）。外部模型早退于上方
       xcombo_hasExternalModel 分支，不会走到这里。 */
    if (self->m_model && self->m_modelOwned) {
        if (XAbstractItemModel_columnCount(self->m_model) == 0)
            XAbstractItemModel_insertColumns(self->m_model, 0, 1);
        if (XAbstractItemModel_insertRows(self->m_model, index, 1))
            XAbstractItemModel_setData(self->m_model, index,
                                       self->m_modelColumn, copy);
    }
    /* 对标 Qt 6.8 QComboBoxPrivate::rowsInserted（qcombobox.cpp:1131-1153）：
       空 combo 插入首项且无 placeholderText 时自动 setCurrentIndex(0)
       （并发射 currentIndexChanged/currentTextChanged）——此前注释声称
       「首项插入保持 -1」与 Qt 源码不符（2026-11-03 实证：工具条 combo
       addItem 后闭态仍显示占位文本而非首项）。有 placeholderText 时不
       自动选中（Qt 口径：显示占位文本，闭态留空）。仅当插入位置在当前
       项之前时当前项索引右移（Qt d->inserting 抑制 rowsInserted 发射，
       persistent index 静默平移——须先于尾部裁剪，否则裁剪后的索引
       右移可能越过 m_itemCount-1 越界）。 */
    if (self->m_currentIndex < 0 && self->m_itemCount == 1 && index == 0 &&
        !(self->m_placeholderText &&
          XString_toUtf8(self->m_placeholderText) &&
          XString_toUtf8(self->m_placeholderText)[0])) {
        /* 经统一收口置当前项：可编辑 combo 行编辑回填（分叉态收敛）+
           发射对信号，与 setCurrentIndex 同路径（Qt rowsInserted→
           setCurrentIndex(0) 同样走 QComboBoxPrivate::setCurrentIndex）。
           直翻 m_currentIndex 裸发射会让可编辑态 currentText 载荷取到
           行编辑残留（空串）而非首项文本——2026-11-03 FontComboBox
           currentFamily 非空断言失败实证。 */
        self->m_currentIndex = 0;
        xcombo_changeCurrentIndex(self, 0);
    } else if (index <= self->m_currentIndex) {
        ++self->m_currentIndex;
    }
    /* 对标 qcombobox.cpp:2346：插入后超出 maxCount 时从尾部裁剪
       （removeRows(itemCount-1, ...)；裁剪经 removeItem 的 rowsRemoved
       语义调整当前项并发射对信号）。 */
    if (self->m_itemCount > self->m_maxCount) {
        while (self->m_itemCount > self->m_maxCount)
            XComboBox_removeItem(self, self->m_itemCount - 1);
    }
    /* [Qt 对齐 2026-11-02] Qt 的 insertItem 内部经 rowsInserted 触发
       sizeHint 刷新；此前本实现只在 addItem* 外层补刷 → 直接调
       insertItem/insertItem_2 时首选尺寸不更新（后续布局按旧宽排）。
       刷新收到本函数内，addItem* 外层那两处补刷随之删除。
       [P0-04 Qt 对齐] rowsInserted 仅在 AdjustToContents 档失效重算
       （qcombobox.cpp:1110-1125）；其余档首显后冻结（冻结语义见
       XComboBox_setSizeAdjustPolicy 注记）。 */
    if (self->m_sizeAdjustPolicy ==
        (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContents) {
        self->m_sizeHintValid = false;
        xcombo_updateSizeHint(self);
    }
    XWidget_update((XWidget*)self);
}
void XComboBox_insertItem_2(XComboBox* self, int index, const char* text)
{
    XString_Init_Utf8(tmp, text ? text : "");
    XComboBox_insertItem(self, index, tmp);
    XClassDeinit((XClass*)tmp);
}

void XComboBox_insertItem_3(XComboBox* self, int index, const char* iconPath,
                            const char* text, const char* userData)
{
    /* 对标 QComboBox::insertItem(index, icon, text, userData)：
     * 图标/数据在插入后立即落到该条目（与 setItemIcon/setItemData 同源），
     * 避免「先插入再补字段」的中间态被观察者看到。钳位索引由
     * insertItem_2 完成；本条目的实际落点按同口径重算（负数→0、越界→末尾）。 */
    int at;
    if (!self || !text) return;
    at = index;
    if (at < 0) at = 0;
    if (at > xcombo_countInternal(self)) at = xcombo_countInternal(self);
    XComboBox_insertItem_2(self, index, text);
    if (iconPath) XComboBox_setItemIcon_2(self, at, iconPath);
    if (userData) XComboBox_setItemData_2(self, at, userData);
}

void XComboBox_insertItem_4(XComboBox* self, int index, const char* text,
                            const char* userData)
{
    XComboBox_insertItem_3(self, index, NULL, text, userData);
}

void XComboBox_insertItems(XComboBox* self, int index, const XStringList* texts)
{
    int i, n;
    if (!self || !texts) return;
    /* 对标 QComboBox::insertItems（qcombobox.cpp:2357-2370）：先把起点
       `qBound(0, index, count())` 收口一次再**逐项前移**——此前只在循环
       内判 `index >= 0`，负数起点下每次 insertItem 又把新项插到 0，整批
       顺序被反转（Qt 实测插入 [x,y] 得 x,y 原序）。 */
    if (index < 0) index = 0;
    if (index > self->m_itemCount) index = self->m_itemCount;
    n = (int)XVector_size_base((const XContainer*)texts);
    for (i = 0; i < n; ++i) {
        XString* s = *(XString**)XStringList_at_base((const XVector*)texts, i);
        XComboBox_insertItem(self, index, s);
        ++index;
    }
}
void XComboBox_insertItems_2(XComboBox* self, int index, const char* const* texts)
{
    int i;
    if (!self || !texts) return;
    /* 起点钳制口径同 XComboBox_insertItems（Qt qBound(0,index,count)）。 */
    if (index < 0) index = 0;
    if (index > self->m_itemCount) index = self->m_itemCount;
    for (i = 0; texts[i]; ++i) {
        XComboBox_insertItem_2(self, index, texts[i]);
        ++index;
    }
}

void XComboBox_addItem(XComboBox* self, const XString* text)
{
    /* 对标 Qt addItem：追加到尾部。 */
    XComboBox_insertItem(self, self ? xcombo_countInternal(self) : 0, text);
    /* sizeHint 刷新已收进 insertItem（Qt 同口径），此处不重复。 */
}
void XComboBox_addItem_2(XComboBox* self, const char* text)
{
    XComboBox_insertItem_2(self, self ? xcombo_countInternal(self) : 0, text);
    /* sizeHint 刷新已收进 insertItem（Qt 同口径），此处不再补刷。 */
}

void XComboBox_addItem_3(XComboBox* self, const char* iconPath,
                         const char* text, const char* userData)
{
    XComboBox_insertItem_3(self, self ? xcombo_countInternal(self) : 0,
                           iconPath, text, userData);
}

void XComboBox_addItem_4(XComboBox* self, const char* text,
                         const char* userData)
{
    XComboBox_insertItem_4(self, self ? xcombo_countInternal(self) : 0, text,
                           userData);
}

void XComboBox_addItems(XComboBox* self, const XStringList* texts)
{
    /* 对标 Qt addItems：从当前项数处顺序追加。 */
    XComboBox_insertItems(self, self ? xcombo_countInternal(self) : 0, texts);
}
void XComboBox_addItems_2(XComboBox* self, const char* const* texts)
{
    XComboBox_insertItems_2(self, self ? xcombo_countInternal(self) : 0,
                            texts);
}

void XComboBox_insertSeparator(XComboBox* self, int index)
{
    /* 对标 QComboBox::insertSeparator（qcombobox.cpp 6.8）。本机 Qt 6.8.0
     * 探针：插入的是**空文本**行、该行
     * `itemData(i, Qt::AccessibleDescriptionRole) == "separator"`、模型
     * flags 去掉 ItemIsEnabled/ItemIsSelectable（可程序化选中，但弹层交互
     * 不可选）；索引口径与 insertItem 一致（-1 插最前、99 追加）。
     * 本库模型无角色体系，以平行标记数组承载，查询见 isItemSeparator。
     * 注：外部模型（setModel）没有角色存储，此时分隔标记只存在本地镜像，
     *     模型后续结构变化触发重镜像会清掉标记（Qt 存 AccessibleDescription
     *     Role，故不受影响）——差异已在 XComboBox_setModel 注记。 */
    int at;
    if (!self) return;
    at = index;
    if (at < 0) at = 0;
    if (at > xcombo_countInternal(self)) at = xcombo_countInternal(self);
    if (at >= self->m_maxCount) return; /* Qt：先 insertItem 再打标记，插入被
                                           maxCount 拒绝时不留标记。 */
    XComboBox_insertItem_2(self, index, "");
    if (at < self->m_itemCount && self->m_itemSeparators) {
        self->m_itemSeparators[at] = true;
        XWidget_update((XWidget*)self);
    }
}

bool XComboBox_isItemSeparator(const XComboBox* self, int index)
{
    if (!self || !self->m_itemSeparators) return false;
    if (index < 0 || index >= self->m_itemCount) return false;
    return self->m_itemSeparators[index];
}

void XComboBox_removeItem(XComboBox* self, int index)
{
    XString* removed;
    int oldCurrent;
    if (!self || index < 0 || index >= self->m_itemCount) return;
    /* [Qt 对齐 2026-11-11] 外部模型：删除写回模型（rowsRemoved 槽按 Qt
       rowsRemoved 口径收敛当前项）。 */
    if (xcombo_hasExternalModel(self)) {
        XAbstractItemModel_removeRows(self->m_model, index, 1);
        return;
    }
    oldCurrent = self->m_currentIndex;
    removed = self->m_items[index];
    XMemmove(&self->m_items[index], &self->m_items[index + 1],
             sizeof(XString*) * (size_t)(self->m_itemCount - index - 1));
    if (self->m_itemData) {
        if (self->m_itemData[index])
            XClassDelete((XClass*)self->m_itemData[index]);
        XMemmove(&self->m_itemData[index], &self->m_itemData[index + 1],
                 sizeof(XString*) * (size_t)(self->m_itemCount - index - 1));
    }
    if (self->m_itemIcons) {
        if (self->m_itemIcons[index])
            XClassDelete((XClass*)self->m_itemIcons[index]);
        XMemmove(&self->m_itemIcons[index], &self->m_itemIcons[index + 1],
                 sizeof(XString*) * (size_t)(self->m_itemCount - index - 1));
    }
    if (self->m_itemImages) {
        if (self->m_itemImages[index])
            XClassDelete((XClass*)self->m_itemImages[index]);
        XMemmove(&self->m_itemImages[index], &self->m_itemImages[index + 1],
                 sizeof(XImage*) * (size_t)(self->m_itemCount - index - 1));
    }
    if (self->m_itemSeparators)
        XMemmove(&self->m_itemSeparators[index],
                 &self->m_itemSeparators[index + 1],
                 sizeof(bool) * (size_t)(self->m_itemCount - index - 1));
    --self->m_itemCount;
    XClassDelete((XClass*)removed);
    /* [2026-11-26 角色维度] 内部懒建模型的行结构跟随（与 insertItem 的
       镜像块对称）：删一行 ⇒ 框架把该行逐角色条目随行删除、其后行号
       左移（xaim_roleCellsRemap，XAbstractItemModel.c 的 removeRows），
       保证条目与角色值不错位。外部模型走上方早退分支。 */
    if (self->m_model && self->m_modelOwned) {
        if (index < XAbstractItemModel_rowCount(self->m_model))
            XAbstractItemModel_removeRows(self->m_model, index, 1);
    }
    /* 对标 QComboBoxPrivate::rowsRemoved（qcombobox.cpp:1155-1185）：
     * 移除引发的当前项变化经 emitCurrentIndexChanged 发射对信号。 */
    if (self->m_itemCount == 0) {
        /* 模型清空：setCurrentIndex(无效) → currentIndex=-1（1170-1173）。 */
        if (self->m_currentIndex != -1) {
            self->m_currentIndex = -1;
            xcombo_changeCurrentIndex(self, -1);
        }
    } else if (index < oldCurrent) {
        /* 当前项在移除点之后：行号左移（Qt persistent index 自动平移，
         * 1180-1183 发射）。 */
        --self->m_currentIndex;
        xcombo_changeCurrentIndex(self, self->m_currentIndex);
    } else if (index == oldCurrent && oldCurrent >= 0) {
        /* 当前项被移除：Qt 重选 min(count-1, max(indexBeforeChange,0))
         * （1175-1178）——即移除点处的后继项。 */
        int re = self->m_itemCount - 1;
        if (re > index) re = index;
        if (re < 0) re = 0;
        self->m_currentIndex = re;
        xcombo_changeCurrentIndex(self, re);
    }
    /* index > oldCurrent：当前项在移除点之前，不受影响不发射（Qt 同）。 */
    /* [P0-04 Qt 对齐] rowsRemoved 仅在 AdjustToContents 档失效重算
     * （qcombobox.cpp:1150-1161）。 */
    if (self->m_sizeAdjustPolicy ==
        (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContents) {
        self->m_sizeHintValid = false;
        xcombo_updateSizeHint(self);
    }
    XWidget_update((XWidget*)self);
}

/** @brief 条目文本变更后的当前项联动（对标 QComboBoxPrivate::dataChanged
 *  qcombobox.cpp:1088-1115：变更行覆盖当前项时，可编辑走行编辑回填——
 *  行编辑 textChanged 已连接 editTextChanged/currentTextChanged
 *  （1850-1851），非可编辑走 updateCurrentText）。changed=false（同文本
 *  重设）时不动：QLineEdit::setText 与 updateCurrentText（2919-2927）均
 *  按等值去重，不产生信号。 */
static void xcombo_itemTextChanged(XComboBox* self, int index, bool changed)
{
    const char* newText;
    if (!self || !changed) return;
    if (index < 0 || index >= self->m_itemCount) return;
    if (index != self->m_currentIndex) return;
    newText = self->m_items[index] ? XString_toUtf8(self->m_items[index])
                                   : "";
    if (self->m_editable && self->m_lineEdit) {
        /* 行编辑回填：textChanged 转发槽发 editTextChanged；currentText
         * 分叉态随之收敛（Qt 由 dataChanged→lineEdit->setText 承担）。 */
        const char* edit = XLineEdit_text(self->m_lineEdit);
        if (!edit || XStrcmp(edit, newText ? newText : "") != 0)
            XLineEdit_setText(self->m_lineEdit, newText ? newText : "");
    }
    xcombo_emitText(self,
                    (size_t)XComboBox_currentTextChanged_signal(
                        self, newText ? newText : ""),
                    newText ? newText : "");
}

void XComboBox_setItemText(XComboBox* self, int index, const XString* text)
{
    const char* oldText;
    bool changed;
    if (!self || !text || index < 0 || index >= xcombo_countInternal(self))
        return;
    /* [Qt 对齐 2026-11-11] 外部模型：写回模型列（dataChanged 槽驱动镜像与
       currentTextChanged）。
       [2026-11-26 根口径 / 2026-12-05 SP-03] 回写的索引必须与镜像**读**
       的索引逐点同源（Qt：`d->model->setData(d->model->index(index,
       d->modelColumn, d->root), value)`）——走 xcombo_roleIndexAt 拿完整
       XModelIndex（含 internalId），子节点写节点角色表；根下无该索引
       （子行缺该列 / 有效叶子根）时按 Qt 无效 QModelIndex 口径**不写**
       （fail-closed）。 */
    if (xcombo_hasExternalModel(self)) {
        XModelIndex mi;
        if (!xcombo_roleIndexAt(self, index, &mi)) return;
        (void)XAbstractItemModel_setDataRoleIndex(
            self->m_model, &mi, (int)XItemDataRole_DisplayRole, text);
        return;
    }
    oldText = self->m_items[index] ? XString_toUtf8(self->m_items[index])
                                   : "";
    changed = XStrcmp(oldText, XString_toUtf8(text)) != 0;
    XString_assign(self->m_items[index], text);
    xcombo_updateSizeHint(self); /* [sizeHint] 与 _2 版同口径（文本宽变化）。 */
    xcombo_itemTextChanged(self, index, changed);
    XWidget_update((XWidget*)self);
}
void XComboBox_setItemText_2(XComboBox* self, int index, const char* text)
{
    const char* oldText;
    bool changed;
    if (!self || !text || index < 0 || index >= xcombo_countInternal(self))
        return;
    /* 根口径同 setItemText：外部模型的回写走 xcombo_roleIndexAt 的完整
       索引（= 镜像读的 `index(i, modelColumn, root)`）。 */
    if (xcombo_hasExternalModel(self)) {
        XModelIndex mi;
        XString* tmp;
        if (!xcombo_roleIndexAt(self, index, &mi)) return;
        tmp = XString_create_utf8(text);
        if (!tmp) return;
        (void)XAbstractItemModel_setDataRoleIndex(
            self->m_model, &mi, (int)XItemDataRole_DisplayRole, tmp);
        XClassDelete((XClass*)tmp);
        return;
    }
    oldText = self->m_items[index] ? XString_toUtf8(self->m_items[index])
                                   : "";
    changed = XStrcmp(oldText, text) != 0;
    XString_assign_utf8(self->m_items[index], text);
    xcombo_updateSizeHint(self); /* [sizeHint] 文本宽变化随刷新。 */
    xcombo_itemTextChanged(self, index, changed);
    XWidget_update((XWidget*)self);
}

void XComboBox_clear(XComboBox* self)
{
    int i;
    bool hadCurrent;
    if (!self) return;
    /* [Qt 对齐 2026-11-11] 外部模型：清空写回模型（removeRows 全量；
       rowsRemoved 槽收敛 currentIndex=-1）。 */
    if (xcombo_hasExternalModel(self)) {
        int rows = xcombo_countInternal(self);
        if (rows > 0) XAbstractItemModel_removeRows(self->m_model, 0, rows);
        return;
    }
    hadCurrent = (self->m_currentIndex != -1);
    for (i = 0; i < self->m_itemCount; ++i) {
        if (self->m_items[i]) XClassDelete((XClass*)self->m_items[i]);
        if (self->m_itemData && self->m_itemData[i]) {
            XClassDelete((XClass*)self->m_itemData[i]);
            self->m_itemData[i] = NULL;
        }
        if (self->m_itemIcons && self->m_itemIcons[i]) {
            XClassDelete((XClass*)self->m_itemIcons[i]);
            self->m_itemIcons[i] = NULL;
        }
        if (self->m_itemImages && self->m_itemImages[i]) {
            XClassDelete((XClass*)self->m_itemImages[i]);
            self->m_itemImages[i] = NULL;
        }
        if (self->m_itemSeparators) self->m_itemSeparators[i] = false;
    }
    self->m_itemCount = 0;
    self->m_currentIndex = -1;
    /* [2026-11-26 角色维度] 内部懒建模型的行结构跟随（与 insert/remove
       镜像块同源）：清空条目 ⇒ 模型行全删，逐角色条目随行释放（否则
       「清空后重填」会让新条目读到旧条目的角色值）。外部模型已在上方
       早退分支写回模型。 */
    if (self->m_model && self->m_modelOwned) {
        int rows = XAbstractItemModel_rowCount(self->m_model);
        if (rows > 0) XAbstractItemModel_removeRows(self->m_model, 0, rows);
    }
    /* 对标 QComboBox::clear（qcombobox.cpp:2935 removeRows）→ rowsRemoved
     * 模型空分支（qcombobox.cpp:1170-1173）setCurrentIndex(无效)：发射
     * currentIndexChanged(-1)/currentTextChanged("")；原无当前项则
     * indexChanged=false 不发射（QComboBoxPrivate::setCurrentIndex 去重）。 */
    if (hadCurrent)
        xcombo_changeCurrentIndex(self, -1);
    /* [P0-04 Qt 对齐] 清空属内容变化：仅 AdjustToContents 档失效重算。 */
    if (self->m_sizeAdjustPolicy ==
        (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContents) {
        self->m_sizeHintValid = false;
        xcombo_updateSizeHint(self); /* [sizeHint] 清空随刷新。 */
    }
    XWidget_update((XWidget*)self);
}

/* ==================== 弹出与选择 ==================== */

/* ==================== 补全弹层（复用下拉弹层承载） ==================== */

/** @brief 清除弹层行过滤（全部置可见；仅操作已创建的弹层视图，不在
 *  收起/显示路径上懒创建视图）。 */
static void xcombo_clearRowHidden(XComboBox* self)
{
    int i;
    if (!self || !self->m_popupView) return;
    for (i = 0; i < self->m_itemCount; ++i)
        XListView_setRowHidden(self->m_popupView, i, false);
}

/** @brief 依据行数重设弹层几何（组合框正下方，宽同组合框）。
 *  [屏幕适配 2026-10-07] 对标 Qt QComboBox::showPopup 的屏幕可用区判定
 *  （qcombobox.cpp：先取弹层锚点所在屏 availableGeometry，下方空间不足
 *  翻到组合框上方并把高度收缩到较大一侧）：下方剩余空间不足所需高度时
 *  改定位到组合框上方；高度钳到 min(所需高, max(下方空间, 上方空间))；
 *  x/y 钳进可用区。靠屏底的组合框弹出后条目不再溢出屏幕不可选。 */
/* [弹窗随转·屏缺席回退 2026-10-22] XScreen 未接线（fbdev 无窗口系统
 * 环境）时 screenAt/primaryScreen 恒 NULL——屏幕适配整块被跳过、弹层
 * 永不翻面/钳高（真机 armel-fbdev 探针实证 screen=(nil)）。几何事实
 * 源回退到显示驱动面板框：XWindow.c xwin_screenRect 既定口径「面板即
 * 屏幕」，XWindowDecoration.c 为同层包含 XPlatformDisplayDriver.h 先
 * 例。成功返回 true 并写 *out（未旋转面板框，逻辑域换算由调用方按
 * opener 旋转角统一换轴）。 */
static bool xcombo_fallbackScreenRect(XRect* out)
{
#if XGUI_ON && XPLATFORM_FBDEV_ON
    const XPlatformDisplayDriverOps* ops = XPlatformDisplayDriver_active();
    XPlatformDisplayInfo info;
    if (ops && ops->probe && ops->probe(&info) &&
        info.m_width > 0 && info.m_height > 0)
    {
        XRect_init(out, 0, 0, info.m_width, info.m_height);
        return true;
    }
#else
    (void)out;
#endif
    return false;
}
/** @brief 弹层宽度虚槽对外唯一入口：直接按虚表槽分派（用户 2026-11-14
 *         定案）。_base 只做空/虚表守卫 + 一次 XClassGetVirtualFunc 查槽
 *         分派，不承载业务；缺省业务（宽同控件）在本类挂表的 static
 *         VXComboBox_popupWidth。不再有无后缀同名公开入口；XFontComboBox
 *         槽内回落基类口径用 XClass_Parent(XComboBox,
 *         EXComboBox_PopupWidth, int(*)(const XComboBox*))。
 * @note  Qt 6.8 本机探针：120 宽普通 QComboBox 弹层宽 120；
 *        QFontComboBox 同控件宽下弹层宽 200（=120×5/3，屏宽 800 未触顶）。 */
int XComboBox_popupWidth_base(const XComboBox* self)
{
    if (!self || !XClassGetVtable((XClass*)self)) return 0;
    return XClassGetVirtualFunc(self, EXComboBox_PopupWidth,
                                int (*)(const XComboBox*))(self);
}

/** @brief 弹层宽度虚槽基类缺省实现（宽同控件；对标 QComboBox 弹层宽度）。 */
static int VXComboBox_popupWidth(const XComboBox* self)
{
    return self ? XWidget_width((const XWidget*)self) : 0;
}

static void xcombo_popupReposition(XComboBox* self, int rows)
{
    XListView* view;
    XPoint origin;
    XPoint g;
    XRect r;
    int wantH;
    XScreen* screen;
    XRect avail;
    bool haveAvail;
    int belowSpace;
    int aboveSpace;
    if (!self || !self->m_popupView) return;
    XRect_init(&avail, 0, 0, 0, 0); /* 探针防未初始化（screen NULL 时）。 */
    view = self->m_popupView;
    XWidget_setWindowFlags((XWidget*)view, (XWidgetFlags)XWindowType_Popup);
    origin.x = 0;
    origin.y = XWidget_height((XWidget*)self);
    /* [弹窗随转·逻辑全局 2026-10-22] 弹层顶层窗几何必须用**逻辑全局**坐
       标。XWidget_mapToGlobal 自 2026-10-18 旋转战役起返回**设备全局**
       坐标（窗口局部先做旋转正变换 R 再加原点，供 fbinput 输入/光标链
       使用；XWidget.c:5863 注明口径）；本函数把返回值当逻辑几何直接
       setGeometryRect，0° 时 R 恒等逐位一致，90/270° 则把弹层放到设备
       坐标处（真机昆仑通态实测：弹层错位到 geom=(687,284)，footprint
       恰压 combo 列——点开的释放沿误中弹层行再次换角，弹层闪现即逝、
       后续触控被错位弹层抓取吞掉）。此处改自持父链累加逻辑偏移 +
       顶层逻辑原点（与 XWidget_accumulateOffset 同口径，不施 R）：
       rot==0 时与 mapToGlobal 逐位一致；mapToGlobal 既有契约不动。
       【勘误 2026-10-22】原注「下方 screenAt/availableGeometry 亦逻辑域
       口径，随之归位」与事实不符：屏对象不随窗口旋转（XScreen.c 全文
       无旋转感知；fbdev 登记恒为未旋转面板框，XPlatformFramebuffer_
       posix.c 屏注册处），下方钳位已改按逻辑域换算，见下。 */
    XPoint_init(&g, 0, 0);
    {
        XWidget* top = XWidget_topLevelWidget((XWidget*)self);
        const XWidget* w = (const XWidget*)self;
        while (w && !w->m_isWindow) {
            g.x += w->m_windowRect.x;
            g.y += w->m_windowRect.y;
            w = (const XWidget*)XObject_parent((XObject*)w);
        }
        if (top) {
            g.x += top->m_windowRect.x;
            g.y += top->m_windowRect.y;
        }
    }
    g.x += origin.x;
    g.y += origin.y;
    /* [P3-56] 行高随 iconSize 涨（缺省 16px 恒等基线，视觉零差）。 */
    {
        int rowH = xcombo_popupItemHeight(self);
        XListView_setRowHeight(view, rowH);
        wantH = rows * rowH + 2;
    }
    /* [弹窗随转·逻辑域可见范围 2026-10-22] avail 是屏对象自身的未旋转
       矩形，而 g/弹层几何是 opener 逻辑全局域——90/270 两域轴对调，原
       样钳位即混域：1024x600 面板转竖屏后拿 avail(1024x600) 管
       600x1024 逻辑域，下半屏 belowSpace=600-g.y 变负无谓翻面、弹高被
       钳到 600-comboY（可见逻辑域实际 1024-comboY）、横向钳位恒不生
       效。屏缺席时回退显示驱动面板框（xcombo_fallbackScreenRect）。取
       得未旋转矩形后按 opener 顶层有效旋转角换轴（旋转只对调宽高、原
       点不随转，XWindowRotation.h 口径；与 demo wn_orientApply 的 R2
       钳位同源），得「当前窗口逻辑域可见范围」再参与翻面/钳高。弹层
       旋转继承 opener（XWindow show 路径重继承），换轴依据即 opener
       角；rot==0 恒等零扰动。 */
    screen = XGuiApplication_screenAt(&g);
    if (!screen)
        screen = XGuiApplication_primaryScreen();
    haveAvail = false;
    if (screen)
    {
        avail = XScreen_availableGeometry(screen);
        haveAvail = true;
    }
    else
    {
        haveAvail = xcombo_fallbackScreenRect(&avail);
    }
    if (haveAvail)
    {
        if (XWindow_rotationSwapsAxes(
                XWidget_contentRotationDegrees(
                    XWidget_topLevelWidget((XWidget*)self))))
        {
            int t = avail.width;
            avail.width = avail.height;
            avail.height = t;
        }
        belowSpace = avail.y + avail.height - g.y;
        aboveSpace = g.y - XWidget_height((XWidget*)self) - avail.y;
        /* 高度收缩：优先下方；下方不足且上方更宽裕则翻到上方。 */
        if (wantH > belowSpace)
        {
            if (aboveSpace > belowSpace)
            {
                int fitH = wantH;
                int minH = xcombo_popupItemHeight(self) + 2;
                if (fitH > aboveSpace) fitH = aboveSpace;
                if (fitH < minH) fitH = minH;
                g.y = g.y - XWidget_height((XWidget*)self) - fitH;
                wantH = fitH;
            }
            else if (belowSpace >= xcombo_popupItemHeight(self) + 2)
            {
                wantH = belowSpace;
            }
            /* 上下都放不下一行：保持下方原位（交由窗口裁剪，同旧口径）。 */
        }
        if (g.x < avail.x) g.x = avail.x;
        if (g.y < avail.y) g.y = avail.y;
    }
    /* [Qt 对齐 2026-11-11] 弹层宽走虚槽（基类=控件宽；XFontComboBox 的
       Qt 口径 min(控件宽×5/3, 屏宽) 由重载给出，qfontcombobox.cpp:526-537）。
       超屏时钳到可用区宽并把 x 收回可用区右界内。 */
    {
        int popupW = XComboBox_popupWidth_base(self);
        if (popupW < 1) popupW = XWidget_width((XWidget*)self);
        if (haveAvail) {
            if (popupW > avail.width) popupW = avail.width;
            if (popupW < 1) popupW = 1;
            if (g.x + popupW > avail.x + avail.width)
                g.x = avail.x + avail.width - popupW;
            if (g.x < avail.x) g.x = avail.x;
        }
        XRect_init(&r, g.x, g.y, popupW, wantH);
    }
    {
        /* 诊断探针（XGUI_ROT_DEBUG=1 开启；弹层逻辑域换轴验收用，
         * stderr，与 XWindow.c 探针同模式，收口保留环境门控）。 */
        static signed char dbg = -1;
        if (dbg < 0) dbg = (getenv("XGUI_ROT_DEBUG") != NULL);
        if (dbg)
            fprintf(stderr,
                    "[ROT] combo popup: rot=%d screen=%p haveAvail=%d "
                    "avail=(%d,%d %dx%d) "
                    "g=(%d,%d) rect=(%d,%d %dx%d)\n",
                    XWidget_contentRotationDegrees(
                        XWidget_topLevelWidget((XWidget*)self)),
                    (void*)screen, (int)haveAvail,
                    avail.x, avail.y, avail.width, avail.height,
                    g.x, g.y, r.x, r.y, r.width, r.height);
    }
    XWidget_setGeometryRect((XWidget*)view, &r);
    /* 独立顶层窗口无宿主帧泵：补全过滤态改尺寸后主动补一帧
       （show 路径由 xcombo_popupShow 负责首帧）。 */
    if (self->m_popupVisible)
        XWidget_flushBackingStore((XWidget*)view, NULL);
}

/** @brief 弹出弹层（几何 + popupShown/show/raise/首帧/模态抓取全流程；
 *  全量下拉与补全弹层共用）。rows < 1 时占 1 行（保持空列表既有可见
 *  弹层行为）。 */
static void xcombo_popupShow(XComboBox* self, int rows)
{
    XListView* view;
    if (!self || !self->m_popupView) return;
    view = self->m_popupView;
    if (rows < 1) rows = 1;
    /* [弹窗随转·opener 焦点 2026-10-18] 弹出前置 combo 持焦（对齐 Qt：
       QComboBox 点击弹出后自身持焦点，qcombobox.cpp popup 打开时
       d->comboBox()->setFocus()）：本控件默认 NoFocus（init :3606，
       不进 Tab 序），press 集中移焦不生效——弹层建柄（下方
       XWidget_show）的 owner 解析在 focusWindow（X11 平台层焦点依赖
       WM FocusIn，Xvfb/无 WM 恒缺）与 appFocusWidget（控件层焦点）
       两路全空时放弃 owner，连锁=弹层不继承 opener 内容旋转角（重开
       恒持首开角）且 Z 序失保护。显式 setFocus 直写控件层焦点，不改
       Tab 序（NoFocus 策略位保持），建柄 owner 解析的 appFocusWidget
       回退（XWidget_createWindow 弹窗随转·owner 兜底）由此接通。 */
    XWidget_setFocus((XWidget*)self);
    xcombo_popupReposition(self, rows);
    self->m_popupVisible = true;
    xcombo_emitInt(self, (size_t)XComboBox_popupShown_signal(self), 0);
    XWidget_show((XWidget*)view);
    /* 对标 Qt QWidgetPrivate::show_helper 的 Popup 分支（qwidget.cpp:
       8038-8043「new popups and tools need to be raised」）：弹层每次
       show 都必须置顶。XWidget_raise→XWindow_raise 当前为平台无关
       no-op（XWindow.c:2019 无平台 Z 序接口），而 X11 规范 MapWindow
       并不改堆叠序（x11protocol.txt MapWindow 节），弹层 X11 窗口若
       早于主窗口建立即永居其下——表现为「弹层已映射、缓冲有内容、
       屏幕不可见」。平台唯一置顶通道是 requestActivate→XRaiseWindow
       （XPlatformNativeWindow_posix.c:5144）；未映射窗口的激活在平台
       层挂起（m_deferredActivation，MapNotify 后补做），无 BadMatch。 */
    XWidget_activateWindow((XWidget*)view);
    XWidget_raise((XWidget*)view);
    /* 独立顶层窗口无宿主帧泵：主动完成首帧绘制上屏（参照 XMenu）。 */
    XWidget_flushBackingStore((XWidget*)view, NULL);
    /* 模态鼠标抓取（参照 XMenu）：公共层立即设置直投目标，使点击弹窗
       外部的事件也路由到弹窗（由 XComboPopupView 判定越界并收起）；
       平台 XGrabPointer 需要窗口完成映射，延迟到 1ms 精确定时器执行。
       键盘抓取同步建立（对标 Qt openPopup→grabForPopup 鼠标+键盘成对
       抓取，qapplication.cpp:3327-3339）——Esc/方向键直达弹层。 */
    XWidget_grabMouse((XWidget*)view);
    XWidget_grabKeyboard((XWidget*)view);
   
    if (self->m_grabTimer == XTIMER_INVALID_ID) {
        self->m_grabTimer = XObject_startTimer(
            (XObject*)self, 1u, XTimerType_PreciseTimer);
    }
    XWidget_update((XWidget*)self);
}

/** @brief 补全过滤刷新（对标 QCompleter setCompletionPrefix + popup）：
 *  按前缀（大小写不敏感）过滤弹层行并高亮；空前缀/无匹配不弹层或
 *  收起弹层；命中时复用下拉弹层（行隐藏承载过滤，行号仍为条目索引）。
 * @note  由编辑框 textEdited（仅用户编辑）驱动；程序化 setEditText
 *  不触发（对标 Qt 补全不响应程序化文本设置）。 */
static void xcombo_completionRefresh(XComboBox* self, const char* prefix)
{
    XListView* view;
    int matches = 0;
    int first = -1;
    int i;
    if (!self || !self->m_editable || !self->m_completerMode ||
        !self->m_lineEdit)
        return;
    if (!prefix) prefix = "";
    view = XComboBox_view(self); /* 懒创建并同步模型（复用下拉弹层）。 */
    if (!view) return;
    if (!prefix[0]) {
        if (self->m_popupVisible) XComboBox_hidePopup_base(self);
        return;
    }
    for (i = 0; i < self->m_itemCount; ++i) {
        bool hit = self->m_items[i] &&
                   xcombo_prefixMatchUtf8(XString_toUtf8(self->m_items[i]),
                                          prefix);
        XListView_setRowHidden(view, i, !hit);
        if (hit) {
            ++matches;
            if (first < 0) first = i;
        }
    }
    if (matches == 0) {
        /* 对标 QCompleter PopupCompletion：无匹配不弹层（弹层存活则
           收起，编辑文本不变）。 */
        if (self->m_popupVisible) XComboBox_hidePopup_base(self);
        return;
    }
    /* 高亮：上次补全行仍命中则粘滞，否则首个命中（对标 completer
       currentRow 跟随）。高亮行变化成对发射 highlighted 对（Qt：
       弹层视图 currentChanged → emitHighlighted，qcombobox.cpp:1076）。 */
    {
        int prevRow = self->m_completionRow;
        if (self->m_completionRow < 0 ||
            self->m_completionRow >= self->m_itemCount ||
            XListView_isRowHidden(view, self->m_completionRow))
            self->m_completionRow = (int16_t)first;
        XAbstractItemView_setCurrentIndex((XAbstractItemView*)view,
                                          self->m_completionRow,
                                          self->m_modelColumn);
        if (self->m_completionRow != prevRow)
            xcombo_emitHighlightedPair(self, self->m_completionRow);
    }
    self->m_completionActive = true;
    if (!self->m_popupVisible)
        xcombo_popupShow(self, matches);
    else
        xcombo_popupReposition(self, matches); /* 命中数变化改弹层高。 */
}

/** @brief Enter 采纳补全（对标 QCompleter activated → 编辑器回填 +
 *  QComboBoxPrivate::completerActivated → 置当前项 + emitActivated）。
 *  程序化回填不发射 textEdited，不会回环触发补全过滤。 */
static void xcombo_completionAccept(XComboBox* self)
{
    int row;
    if (!self || !self->m_editable || !self->m_lineEdit) return;
    row = self->m_completionRow;
    /* 〔SP-03〕补全采纳行域取根下可见行数。 */
    if (row < 0 || row >= xcombo_countInternal(self)) return;
    XComboBox_setEditText_2(self, XComboBox_itemText_2(self, row));
    XComboBox_setCurrentIndex(self, row);
    xcombo_emitActivatedPair(self, row);
    XComboBox_hidePopup_base(self);
}

/** @brief Up/Down/PageUp/PageDown 在命中行间移动高亮（对标 completer
 *  popup 键导航；边界钳制不环绕，步长为可见行数）。 */
static void xcombo_completionNavigate(XComboBox* self, int step)
{
    XListView* view = self ? self->m_popupView : NULL;
    int row;
    int remaining;
    int dir;
    if (!view || !self->m_completionActive) return;
    row = self->m_completionRow;
    /* 〔SP-03〕补全导航行域取根下可见行数。 */
    if (row < 0 || row >= xcombo_countInternal(self)) return;
    dir = step > 0 ? 1 : -1;
    remaining = step > 0 ? step : -step;
    while (remaining-- > 0) {
        int next = row + dir;
        while (next >= 0 && next < xcombo_countInternal(self) &&
               XListView_isRowHidden(view, next))
            next += dir;
        if (next < 0 || next >= xcombo_countInternal(self)) break;
        row = next;
    }
    if (row == self->m_completionRow) return;
    self->m_completionRow = (int16_t)row;
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)view, row,
                                      self->m_modelColumn);
    /* 对标 Qt：补全弹层（与全量弹层同一容器视图）的 currentChanged →
       emitHighlighted（qcombobox.cpp:1076）——键盘移动高亮行同样成对
       发射 highlighted/textHighlighted。 */
    xcombo_emitHighlightedPair(self, row);
    XWidget_update((XWidget*)view);
    /* 补主动上屏：弹层为独立顶层窗口无宿主帧泵，异步 PAINT 不保证
       上屏（复扫-5 N2 残2 同家族；先例 xcombo_popupReposition）。 */
    XWidget_flushBackingStore((XWidget*)view, NULL);
}

void XComboBox_showPopup(XComboBox* self)
{
    /* 对标 QComboBox::showPopup（public virtual，qcombobox.cpp:2621）：
     * 公共入口即基类实现；子类按 Qt 惯例只重载 `showPopup` 名下的行为
     * （本库以 `_base` 承载基类链）。 */
    XComboBox_showPopup_base(self);
}

void XComboBox_hidePopup(XComboBox* self)
{
    /* 对标 QComboBox::hidePopup（public virtual，qcombobox.cpp:2866）。 */
    XComboBox_hidePopup_base(self);
}

void XComboBox_showPopup_base(XComboBox* self)
{
    XListView* view;
    int rows;
    if (!self || self->m_popupVisible) return;
    /* 对标 Qt 6.8 qcombobox.cpp:2621-2625 `if (count() <= 0) return;`：
     * 无条目时不建弹层（本实现此前对空组合框也弹一行空列表）。
       〔SP-03〕count() 取根下可见行数（本地条目模型同样服从根）。 */
    if (xcombo_countInternal(self) <= 0) return;
    view = XComboBox_view(self);
    if (!view) return;
    xcombo_syncModel(self);
    /* 全量弹出前清残留过滤（补全收起时已清，此处兜底）：弹层为全量态。 */
    xcombo_clearRowHidden(self);
    self->m_completionActive = false;
    self->m_completionRow = -1;
    rows = xcombo_countInternal(self) < self->m_maxVisibleItems
        ? xcombo_countInternal(self)
        : self->m_maxVisibleItems;
    /* [2026-11-23 B28] maxVisibleItems==0：Qt 的弹层高度循环先计一行再
     * 按 `count >= maxVisibleItems` break（qcombobox.cpp:2677-2685）⇒
     * 实际仍显示 1 行；此处同口径保底 1 行（0 行弹层既无意义也与 Qt
     * 像素不符）。 */
    if (rows < 1) rows = 1;
    xcombo_popupShow(self, rows);
}

void XComboBox_hidePopup_base(XComboBox* self)
{
    if (!self || !self->m_popupVisible) return;
    self->m_popupVisible = false;
    /* 退出补全过滤态并清除行隐藏：下次全量弹出不残留隐藏行。 */
    self->m_completionActive = false;
    self->m_completionRow = -1;
    xcombo_clearRowHidden(self);
    /* 解除模态抓取：杀延迟抓取定时器 + 公共层/平台解抓（选择收起
       经 xcombo_viewActivatedSlot 亦走本路径）。 */
    xcombo_releaseGrab(self);
    if (self->m_popupView)
        XWidget_hide((XWidget*)self->m_popupView);
    /* 焦点回交（对标 Qt closePopup 的焦点还原，qapplication.cpp:
       3368-3377「active_window->focusWidget() 重新聚焦」）：弹出时
       activateWindow 曾把应用焦点窗口指向弹层窗口；收起后若焦点仍
       滞留弹层，按键会投递给已隐藏窗口，组合框所在顶层窗口重新
       激活以恢复按键链。 */
    {
        XWidget* host = XWidget_topLevelWidget((XWidget*)self);
        if (host && host->m_isWindow &&
            XGuiApplication_focusWindow() ==
                (XWindow*)XWidget_windowHandle((XWidget*)self->m_popupView))
            XWidget_activateWindow(host);
    }
    xcombo_emitInt(self, (size_t)XComboBox_popupHidden_signal(self), 0);
    XWidget_update((XWidget*)self);
}

bool XComboBox_popupVisible(const XComboBox* self)
{
    return self ? self->m_popupVisible : false;
}

/* ==================== 信号 ==================== */

void* XComboBox_activated_signal(XComboBox* self, int index)
{
    (void)index;
    return (void*)(size_t)XComboBox_activated_signal;
}
void* XComboBox_textActivated_signal(XComboBox* self, const char* text)
{
    (void)text;
    return (void*)(size_t)XComboBox_textActivated_signal;
}
void* XComboBox_highlighted_signal(XComboBox* self, int index)
{
    (void)index;
    return (void*)(size_t)XComboBox_highlighted_signal;
}
void* XComboBox_textHighlighted_signal(XComboBox* self, const char* text)
{
    (void)text;
    return (void*)(size_t)XComboBox_textHighlighted_signal;
}
void* XComboBox_currentIndexChanged_signal(XComboBox* self, int index)
{
    (void)index;
    return (void*)(size_t)XComboBox_currentIndexChanged_signal;
}
void* XComboBox_currentTextChanged_signal(XComboBox* self, const char* text)
{
    (void)text;
    return (void*)(size_t)XComboBox_currentTextChanged_signal;
}
void* XComboBox_editTextChanged_signal(XComboBox* self, const char* text)
{
    (void)text;
    return (void*)(size_t)XComboBox_editTextChanged_signal;
}
void* XComboBox_popupShown_signal(XComboBox* self)
{
    return (void*)(size_t)XComboBox_popupShown_signal;
}
void* XComboBox_popupHidden_signal(XComboBox* self)
{
    return (void*)(size_t)XComboBox_popupHidden_signal;
}

















/* ==================== Task 2.8：图标/数据/补全器 ==================== */

static XString** xcombo_ensureParallel(XString*** slot, int capacity)
{
    XString** arr;
    if (!slot) return NULL;
    if (!*slot) {
        arr = (XString**)XCalloc_System((size_t)(capacity > 0 ? capacity : 8),
                                        sizeof(XString*));
        if (arr) *slot = arr;
        return *slot;
    }
    return *slot;
}

/** @brief 图标路径落到本控件（平行图标数组 + 解码缓存 + 弹层装饰 +
 *         可编辑让位宽度），**不写模型**。
 * @details 拆出来的原因（[2026-11-26 角色维度]）：Qt 里 DecorationRole 是
 *          图标的事实源（qcombobox.cpp:1772-1780 itemIcon 即
 *          `model->data(index, DecorationRole)`），故本库
 *          - setItemIcon / setItemData(DecorationRole) ⇒ 先本地落盘再
 *            **写模型角色表**（两条入口同一事实源）；
 *          - 外部模型镜像读回 DecorationRole ⇒ 只调本函数（不写模型）。
 *          若镜像也走 setItemIcon（含写模型），一次 dataChanged 会再触发
 *          一次写 → 信号自激。
 * @param self 目标控件。 @param index 条目索引（越界静默返回）。
 * @param path 借用路径；NULL 清除（等价 Qt 空 QIcon）。
 * @return 无返回值。 */
static void xcombo_applyItemIconLocal(XComboBox* self, int index,
                                      const XString* path)
{
    XString* repl;
    if (!self || index < 0 || index >= self->m_itemCount) return;
    if (!self->m_itemIcons)
        xcombo_ensureParallel(&self->m_itemIcons, self->m_itemCapacity);
    if (!self->m_itemIcons) return;
    repl = path ? XString_create_copy(path) : NULL;
    if (path && !repl) return;
    if (self->m_itemIcons[index])
        XClassDelete((XClass*)self->m_itemIcons[index]);
    self->m_itemIcons[index] = repl;
    /* [P3-56] 旧解码图缓存即失效（重解码在下次取用），弹层装饰即时
       重放（装饰表借指针，不得留旧图）；NULL 路径同样走重放清旧装饰。 */
    if (self->m_itemImages && self->m_itemImages[index]) {
        XClassDelete((XClass*)self->m_itemImages[index]);
        self->m_itemImages[index] = NULL;
    }
    if (self->m_popupView)
        XAbstractItemView_setItemDecoration(
            (XAbstractItemView*)self->m_popupView, index, self->m_modelColumn,
            xcombo_itemImageAt(self, index));
    /* §B10：当前项图标变化 ⇒ 行编辑让位宽随之变（Qt dataChanged 分支
     * 覆盖当前行时回填行编辑并 updateLineEditGeometry，
     * qcombobox.cpp:1099-1105）。 */
    if (index == self->m_currentIndex)
        xcombo_syncLineEditGeometry(self);
}

void XComboBox_setItemIcon(XComboBox* self, int index, const XString* path)
{
    /* 〔SP-03〕条目可见界服从根。 */
    if (!self || index < 0 || index >= xcombo_countInternal(self)) return;
    /* ① 本地落盘（图标平行数组 = 内部图标缓存/绘制链取数处）。 */
    xcombo_applyItemIconLocal(self, index, path);
    /* ② [2026-11-26 角色维度] 同一格写 DecorationRole（Qt
       `model->setData(mi, icon, Qt::DecorationRole)`，
       qcombobox.cpp:2446-2453）：模型是角色值的唯一事实源，itemIcon 的
       平行数组降为它的内部缓存（读侧 itemData_3 优先模型）。内部模型
       由此懒建并对齐行数；外部模型直接写借用模型（Qt 同口径）。 */
    (void)xcombo_roleWriteAt(self, index, (int)XItemDataRole_DecorationRole,
                             path);
    /* [P0-04 Qt 对齐] 图标变更属内容变化（Qt 走 DecorationRole
     * dataChanged，qcombobox.cpp:1084-1096）：仅 AdjustToContents 档
     * 失效重算。 */
    if (self->m_sizeAdjustPolicy ==
        (uint8_t)XComboBoxSizeAdjustPolicy_AdjustToContents) {
        self->m_sizeHintValid = false;
        xcombo_updateSizeHint(self);
    }
    XWidget_update((XWidget*)self);
}
void XComboBox_setItemIcon_2(XComboBox* self, int index, const char* path)
{
    XString* tmp = NULL;
    if (path) {
        tmp = XString_create_utf8(path);
        if (!tmp) return;
    }
    XComboBox_setItemIcon(self, index, tmp);
    if (tmp) XClassDelete((XClass*)tmp);
}
const XString* XComboBox_itemIcon(const XComboBox* self, int index)
{
    /* 〔SP-03〕条目可见界服从根。 */
    if (!self || index < 0 || index >= xcombo_countInternal(self) ||
        !self->m_itemIcons)
        return NULL;
    return self->m_itemIcons[index];
}
const char* XComboBox_itemIcon_2(const XComboBox* self, int index)
{
    const XString* s;
    s = XComboBox_itemIcon(self, index);
    return s ? XString_toUtf8(s) : "";
}

/* ==================== 项数据的 role 维度（Qt itemData/setItemData） ====================
 * [2026-11-26 组合框页签] Qt 6.8 的 QComboBox 只有一套项数据入口，末参是
 * `int role = Qt::UserRole`（qcombobox.h:130），实现直通模型：
 * `model->data(itemData 用)/setData(setItemData 用)(model->index(index,
 * modelColumn, d->root), role)`（qcombobox.cpp:2273-2280 / 2459-2467）。
 * **[2026-11-26 角色单源收口] 本库同口径：角色值是模型的事实，写角色
 * 一律落到上面那个模型格（xcombo_roleCellAt → 内部模型的 m_roleCells /
 * 外部借用模型），读角色**优先模型**；组合框的平行数组只承担
 * - m_itemData：单参口 UserRole 的本地副本（保持 currentData/findData
 *   与既有调用面语义；模型不可写/无格可映射时它仍是唯一落点）；
 * - m_itemIcons：DecorationRole 的**内部图标缓存**（绘制链的取数处；
 *   每次写角色/镜像都从模型同一个值同步，不另立事实源）。
 * 分角色口径：
 * - UserRole ⇒ 写 m_itemData **并**写模型角色表；读模型优先、回落副本；
 *   （旧实现只进平行数组 ⇒ model()->data(UserRole) 恒空，与 Qt「模型
 *   单源」分裂——本轮修的就是这条）
 * - Display/Edit ⇒ 条目文本（Qt itemRole() 口径：可编辑取 EditRole、
 *   否则 DisplayRole，qcombobox.cpp:1435-1437）；
 * - DecorationRole ⇒ 条目图标路径（Qt 侧该角色值是 QIcon，本库按对齐
 *   矩阵 §2 形状差异第 7 类「QIcon→图标路径」窄化）：写 = 写模型角色表
 *   **并**落本地图标缓存（图标真进绘制链：闭态 CE_ComboBoxLabel 与弹层
 *   视图 DecorationRole 装饰，见上方 P3-56 段）；读 = 模型优先、回落
 *   缓存（无模型/模型不可写时仍读得到 setItemIcon 的路径）；
 * - 其余角色 ⇒ XAbstractItemModel 的 m_roleCells 逐角色表（GAP-05）。
 * 越界索引/负 role/超打包边界 role 一律 fail-closed 静默 no-op（读 NULL、
 * 写不落盘），与模型侧 dataRole/setItemData 的守卫同口径（不崩）。 */

/** @brief 条目索引 → 角色通道的模型索引（同 Qt 的
 *         `model->index(index, modelColumn, d->root)`）。
 * @details 口径与镜像（xcombo_mirrorModel）逐点同源：
 *          - 全量根 / 越界坐标（Qt 侧是无效 QModelIndex，镜像同样回退
 *            全量根）⇒ 平面合成索引 (index, modelColumn)（internalId=0，
 *            模型侧回落平面格，既有口径不变）；
 *          - 真实树根 ⇒ 该根下子索引（**含 internalId**；子行号连续走
 *            indexTree，不连续走 childIndexAt 按父内位置取第 index 个）；
 *          - 有效叶子根（rowCount==0）⇒ 无索引可映射（返回 false；此种
 *            情形可见行数恒 0，条目界已先挡住）。
 * @param self 目标控件。 @param index 条目索引（镜像行）。
 * @param outIndex 输出模型索引（借用模型指针）。
 * @return true=已填出参；false=无对应索引/无模型/越界。 */
static bool xcombo_roleIndexAt(const XComboBox* self, int index,
                               XModelIndex* outIndex)
{
    XModelIndex rootIdx;
    XModelIndex child;
    if (!self || !self->m_model || index < 0 ||
        index >= xcombo_countInternal(self))
        return false;
    if (!xcombo_rootIsFull(self)) {
        rootIdx = XAbstractItemModel_indexTree(self->m_model, self->m_rootRow,
                                               self->m_rootCol, NULL);
        if (!XModelIndex_isValid(&rootIdx)) {
            /* 与镜像同口径：有效叶子根 ⇒ rowCount==0（被条目界挡住）；
               越界坐标 ⇒ Qt 的 QModelIndex 无效 ⇒ 等同全量根。 */
            if (XAbstractItemModel_index(self->m_model, self->m_rootRow,
                                         self->m_rootCol, NULL, NULL))
                return false;
        } else {
            child = xcombo_rootChildAt(self->m_model, &rootIdx, index,
                                       self->m_modelColumn);
            if (!XModelIndex_isValid(&child)) return false;
            if (outIndex) *outIndex = child;
            return true;
        }
    }
    if (outIndex)
        *outIndex = XModelIndex_make(index, self->m_modelColumn, 0,
                                     self->m_model);
    return true;
}

/** @brief 取角色写入要用的模型（内部模型按需懒建 + 行结构收口）。
 * @details 逐角色条目挂在模型行上 ⇒ 写角色前必须保证模型行数与条目数
 *          一致：内部模型懒建（xcombo_syncModel 按 m_itemCount 建维度并
 *          回填文本，幂等）；move/拷贝这类直接搬平行数组的路径可能让两者
 *          暂时脱节，此处按行数差补一次镜像。外部模型不动其内容（借用）。
 * @param self 目标控件。 @return 借用模型指针；分配失败/NULL 返回 NULL。 */
static XAbstractItemModel* xcombo_roleModelWrite(XComboBox* self)
{
    if (!self) return NULL;
    if (!self->m_model)
        xcombo_syncModel(self);
    else if (self->m_modelOwned &&
             XAbstractItemModel_rowCount(self->m_model) != self->m_itemCount)
        xcombo_syncModel(self);
    return self->m_model;
}

/** @brief 把一个角色值写进模型（Qt `model->setData(mi, value, role)` 的
 *         单角色简化；qcombobox.cpp:2459-2467）。
 * @details 索引走 xcombo_roleIndexAt（= 镜像读同一索引的口径）；内部模型
 *          按需懒建并对齐行数（xcombo_roleModelWrite）。子节点索引由
 *          setItemDataIndex 写节点角色表（按 internalId），平面合成索引
 *          回落既有虚槽 setItemData（兼容不变）。值为 NULL 擦除该角色
 *          条目（模型侧同口径）。越界/无索引可映射/分配失败一律 false 且
 *          **不**半写（fail-closed）。
 * @param self 目标控件。 @param index 条目索引（镜像行）。
 * @param role 角色编号（XItemDataRole）。 @param data 借用值，可 NULL。
 * @return true=已落盘；false=没写成（调用方可回落平行数组）。 */
static bool xcombo_roleWriteAt(XComboBox* self, int index, int role,
                               const XString* data)
{
    XAbstractItemModel* model;
    XModelIndex mi;
    XMap* map;
    const XString* v;
    bool ok;
    if (!self || index < 0 || index >= xcombo_countInternal(self))
        return false;
    model = xcombo_roleModelWrite(self);
    if (!model || !xcombo_roleIndexAt(self, index, &mi)) return false;
    /* 比较器显式转 XCompare（XMap 的 void* 口径）：不转会在 MSVC 报
       C4133 / GCC 报 -Wincompatible-pointer-types（函数指针形参族，
       XCompare_Define(int) 的实参类型是 const int*）。 */
    map = XMap_create(sizeof(int), sizeof(const XString*),
                      (XCompare)Xint_compare);
    if (!map) return false;
    v = data;   /* 借用入表：模型侧对其余角色深拷贝、NULL 值擦除条目。 */
    ok = XMap_insert_base((XMapBase*)map, &role, &v) &&
         XAbstractItemModel_setItemDataIndex(model, &mi, map);
    XClassDelete((XClass*)map);
    return ok;
}

/** @brief 读模型里的一个角色值（Qt `model->data(mi, role)` 的单角色
 *         简化；qcombobox.cpp:2273-2280）。
 * @details 索引与写入口/镜像逐点同源（xcombo_roleIndexAt），经
 *          dataRoleIndex 按 internalId 读（根下子行号不与顶层重合时不再
 *          读错平面格）。命中返回模型拥有的借用 XString*（调用方不得
 *          释放）；无索引可映射/未写过 ⇒ NULL（调用方回落平行数组）。
 * @param self 目标控件。 @param index 条目索引（镜像行）。
 * @param role 角色编号（XItemDataRole）。
 * @return 借用 XString*；无数据 NULL。 */
static const XString* xcombo_roleReadAt(const XComboBox* self, int index,
                                        int role)
{
    XModelIndex mi;
    if (!self || !self->m_model) return NULL;
    if (!xcombo_roleIndexAt(self, index, &mi)) return NULL;
    return XAbstractItemModel_dataRoleIndex(self->m_model, &mi, role);
}

void XComboBox_setItemData(XComboBox* self, int index, const XString* data)
{
    XString* repl;
    /* 〔SP-03〕条目可见界服从根（不可见条目不可写）。 */
    if (!self || index < 0 || index >= xcombo_countInternal(self)) return;
    if (!self->m_itemData)
        xcombo_ensureParallel(&self->m_itemData, self->m_itemCapacity);
    if (!self->m_itemData) return;
    repl = data ? XString_create_copy(data) : NULL;
    if (data && !repl) return;
    if (self->m_itemData[index])
        XClassDelete((XClass*)self->m_itemData[index]);
    self->m_itemData[index] = repl;
    /* [2026-11-26 角色单源] 同一格写 UserRole（Qt 的缺省 role 就是
       UserRole，走的正是模型：qcombobox.cpp:2459-2467）。平行数组保留为
       本地副本——模型不可写（派生模型拒写）/内部模型无格可映射
       （非零根）时读侧回落到它，单参入口语义不丢。 */
    (void)xcombo_roleWriteAt(self, index, (int)XItemDataRole_UserRole, data);
}
void XComboBox_setItemData_2(XComboBox* self, int index, const char* data)
{
    XString* tmp = NULL;
    if (data) {
        tmp = XString_create_utf8(data);
        if (!tmp) return;
    }
    XComboBox_setItemData(self, index, tmp);
    if (tmp) XClassDelete((XClass*)tmp);
}
void XComboBox_setItemData_3(XComboBox* self, int index, int role,
                             const XString* data)
{
    /* 〔SP-03〕条目可见界服从根。 */
    if (!self || index < 0 || index >= xcombo_countInternal(self)) return;
    if (role == (int)XItemDataRole_UserRole) {
        /* Qt 缺省 role：单参入口（本地副本 + 模型角色表，见 setItemData 注记；
           currentData/findData 与全部单参入口同源）。 */
        XComboBox_setItemData(self, index, data);
        return;
    }
    if (role == (int)XItemDataRole_DisplayRole ||
        role == (int)XItemDataRole_EditRole) {
        /* 条目文本通道：Qt 组合框的 Display/Edit 就是条目文本
           （itemRole()，qcombobox.cpp:1435-1437）；外部模型时 setItemText
           回写模型列。**NULL = 擦除该角色**（Qt：setItemData 直通
           model->setData；QStandardItemModel 对无效 QVariant 走
           QStandardItem::setData 的 `values.erase(it)`，随后 data() 无效 ⇒
           itemText 变空串，qstandarditemmodel.cpp:889-912/3024-3033）。
           旧实现 NULL 直接 return（no-op），与 Qt 相反（2026-11-26 复核）。 */
        if (data) {
            XComboBox_setItemText(self, index, data);
        } else {
            XString* empty = XString_create_utf8("");
            if (empty) {
                XComboBox_setItemText(self, index, empty);
                XClassDelete((XClass*)empty);
            }
        }
        return;
    }
    if (role == (int)XItemDataRole_DecorationRole) {
        /* 装饰通道 = 条目图标（对齐矩阵 §2 第 7 类 QIcon→图标路径窄化）。
           [2026-11-26 角色单源] Qt 的 setItemIcon 与
           setItemData(DecorationRole) 是**同一条通道**：都写
           `model->setData(mi, icon, DecorationRole)`（qcombobox.cpp:
           2451 / :2459-2467），itemIcon 又正是
           `model->data(mi, DecorationRole)`（:1772-1780）。本库因此：
           ① 本地落图标缓存（绘制链取数处：闭态 CE_ComboBoxLabel 段按路径
              经 XIcon 解码绘制，弹层经 XAbstractItemView_setItemDecoration
              重放装饰——P3-56 段）；② 同一格写模型角色表（角色值的事实
              源，itemData_3 读侧优先它）。NULL 清除图标（等价 Qt 空
              QIcon，itemIcon(i).isNull() ⇒ 条目按无图标绘制），模型角色
              条目随之擦除。 */
        XComboBox_setItemIcon(self, index, data);
        return;
    }
    /* 其余角色：坐标即 Qt 的 `index(index, modelColumn, root)`，写进模型
       逐角色表（内部模型懒建/外部模型借用），与读侧/镜像同一口径。 */
    (void)xcombo_roleWriteAt(self, index, role, data);
}
void XComboBox_setItemData_4(XComboBox* self, int index, int role,
                             const char* data)
{
    XString* tmp = NULL;
    if (data) {
        tmp = XString_create_utf8(data);
        if (!tmp) return;
    }
    XComboBox_setItemData_3(self, index, role, tmp);
    if (tmp) XClassDelete((XClass*)tmp);
}
const XString* XComboBox_itemData(const XComboBox* self, int index)
{
    const XString* modelValue;
    /* 〔SP-03〕条目可见界服从根。 */
    if (!self || index < 0 || index >= xcombo_countInternal(self))
        return NULL;
    /* [2026-11-26 角色单源] UserRole 优先读模型（Qt `model->data(mi,
       Qt::UserRole)`，qcombobox.cpp:2273-2280）：外部模型直接给的
       UserRole 也读得到；模型侧无值（未写过/不可写模型）回落本地副本。 */
    modelValue = xcombo_roleReadAt(self, index, (int)XItemDataRole_UserRole);
    if (modelValue) return modelValue;
    if (!self->m_itemData) return NULL;
    return self->m_itemData[index];
}
const char* XComboBox_itemData_2(const XComboBox* self, int index)
{
    const XString* s;
    s = XComboBox_itemData(self, index);
    return s ? XString_toUtf8(s) : "";
}
const XString* XComboBox_itemData_3(const XComboBox* self, int index,
                                    int role)
{
    if (!self || index < 0 || index >= xcombo_countInternal(self)) return NULL;
    if (role == (int)XItemDataRole_UserRole)
        return XComboBox_itemData(self, index);
    if (role == (int)XItemDataRole_DisplayRole ||
        role == (int)XItemDataRole_EditRole) {
        /* == itemText(i)（Qt itemData(i, itemRole()) 直取条目文本，
           qcombobox.cpp:1435-1437）；空文本项为空 XString（非 NULL）。 */
        return self->m_items ? self->m_items[index] : NULL;
    }
    if (role == (int)XItemDataRole_DecorationRole) {
        /* [2026-11-26 角色单源] 优先模型角色表（== Qt
           `model->data(mi, DecorationRole)`，qcombobox.cpp:1772-1780）；
           模型无值（未写过/外部模型只给了 setItemIcon 之外的路径）回落
           本地图标缓存（m_itemIcons，即 itemIcon(i)）。未设图标返回
           NULL（等价 Qt 无效/空 QIcon）。 */
        {
            const XString* modelValue = xcombo_roleReadAt(
                self, index, (int)XItemDataRole_DecorationRole);
            if (modelValue) return modelValue;
        }
        return XComboBox_itemIcon(self, index);
    }
    {
        /* 〔SP-03〕其余角色经完整索引按 internalId 读（子节点不落平面格）。 */
        XModelIndex mi;
        if (!xcombo_roleIndexAt(self, index, &mi)) return NULL;
        return XAbstractItemModel_dataRoleIndex(self->m_model, &mi, role);
    }
}
const char* XComboBox_itemData_4(const XComboBox* self, int index, int role)
{
    const XString* s;
    s = XComboBox_itemData_3(self, index, role);
    return s ? XString_toUtf8(s) : "";
}

const XString* XComboBox_currentData(const XComboBox* self)
{
    return XComboBox_itemData(self, XComboBox_currentIndex(self));
}

int XComboBox_findData(const XComboBox* self, const XString* data)
{
    if (!self || !data) return -1;
    /* 等价 findData(data, UserRole, MatchExactly|MatchCaseSensitive)（Qt 缺省）。 */
    return XComboBox_findData_3(self, XString_toUtf8(data),
                                (unsigned)(XComboBoxMatchExactly |
                                           XComboBoxMatchCaseSensitive));
}
int XComboBox_findData_2(const XComboBox* self, const char* data)
{
    return XComboBox_findData_3(self, data,
                                (unsigned)(XComboBoxMatchExactly |
                                           XComboBoxMatchCaseSensitive));
}
int XComboBox_findData_3(const XComboBox* self, const char* data,
                         unsigned flags)
{
    /* 单参缺省 role 恒 UserRole（QComboBox::findData 的 Qt 缺省）。 */
    return XComboBox_findData_4(self, data, (int)XItemDataRole_UserRole,
                                flags);
}

int XComboBox_findData_4(const XComboBox* self, const char* data, int role,
                         unsigned flags)
{
    XComboMatchCtx ctx;
    int i;
    int result = -1;
    if (!self || !data || role < 0) return -1;
    /* 逐条目取指定角色的项数据（[2026-11-26 角色单源] 经 itemData_3：
       模型角色表优先、本地副本回落——Qt 的 findData 就是模型
       `match(start, role, data, 1, flags)`，qcombobox.cpp:1569-1577）；
       匹配口径与 findText_3 同源（同一 XComboMatchCtx：正则/通配一次
       编译，无效模式 fail-closed）。 */
    xcombo_matchCtxInit(&ctx, data, flags);
    /* 〔SP-03〕搜索域取根下可见行数。 */
    for (i = 0; i < xcombo_countInternal(self); ++i) {
        const XString* value = XComboBox_itemData_3(self, i, role);
        if (!value) continue;
        if (xcombo_matchUtf8(XString_toUtf8(value), data, &ctx)) {
            result = i;
            break;
        }
    }
    xcombo_matchCtxClear(&ctx);
    return result;
}

#if XTABLEWIDGET_ON
/** @brief 补全器采纳联动（[P0-54] 对标 QComboBoxPrivate::completerActivated，
 *  qcombobox.cpp:1246-1273）：按采纳文本命中条目 → 行编辑回填 + 置当前项
 *  + 发射 activated/textActivated 对 + 收下拉弹层（复用
 *  xcombo_completionAccept 口径）。文本未命中条目表时不置当前项（补全器
 *  自备模型的词条不属于本组合框，Qt 的 findText 回落同返回 -1 不动）。
 *  [2026-12-11] 下方两个槽共同承担该联动：index 槽暂存完成行、text 槽消费。 */
/** @brief 补全器 activatedIndex(QModelIndex) 到达：暂存完成列表行，等紧随
 *  的 activated(QString) 一起消费（Qt 的连接顺序：activated(index) 先于
 *  activated(text)，qcompleter.cpp:874-875）。 */
static void xcombo_completerActivatedIndexSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    if (!self || !args) return;
    XVarList_args_1(args, int, row);
    self->m_completerActivatedRow = row;
}

static void xcombo_completerActivatedSlot(XObject* receiver, XVarList* args)
{
    XComboBox* self = (XComboBox*)receiver;
    XCompleter* comp;
    const XString* text = NULL;
    const char* utf8;
    int row = -1;
    if (!self || !self->m_editable || !self->m_lineEdit) return;
    /* XVarList_args_1 宏声明 const XString* const textArg（块作用域），
       不能与外层同名 pre-declare；解包后拷入 text，args 为空时保持 NULL，
       行映射分支仍可独立工作。 */
    if (args) {
        XVarList_args_1(args, XString*, textArg);
        text = textArg;
    }
    comp = XComboBox_completer(self);
    /* 优先按 Qt QComboBoxPrivate::completerActivated 的语义把完成列表行
       映射回源模型行（qcombobox.cpp:207-229 的 proxy->mapToSource）；旧
       实现只按文本回查，大小写敏感补全器/自备模型词条都会认错行。 */
    if (comp && self->m_completerActivatedRow >= 0) {
        /* Qt 只在补全器源模型**就是组合框模型**时直接取源行；自备模型
           走文本回查（qcombobox.cpp:213-226 的 else 分支）。 */
        if (XCompleter_model(comp) == XComboBox_model(self) &&
            XCompleter_setCurrentRow(comp, self->m_completerActivatedRow)) {
            int src = XCompleter_currentIndex(comp);
            if (src >= 0 && src < xcombo_countInternal(self)) row = src;
        }
        self->m_completerActivatedRow = -1; /* 一次采纳只消费一次。 */
    }
    if (row < 0) {
        /* 回落：仅有文本载荷（调用方直接 emit activated(text)）时按
           matchFlags 的 caseSensitivity 回查。 */
        utf8 = text ? XString_toUtf8(text) : NULL;
        row = utf8 ? xcombo_findTextMatch(self, utf8) : -1;
    }
    if (row < 0) return;
    XComboBox_setEditText_2(self, XComboBox_itemText_2(self, row));
    XComboBox_setCurrentIndex(self, row);
    xcombo_emitActivatedPair(self, row);
    XComboBox_hidePopup_base(self);
}
#endif /* XTABLEWIDGET_ON */

void XComboBox_setCompleter(XComboBox* self, XCompleter* completer)
{
    XCompleter* old;
    if (!self) return;
    /* [P0-54 Qt 对齐] 非可编辑/无行编辑直接忽略（qcombobox.cpp:1953-1956
     * 的 `if (!d->lineEdit) { qWarning(...); return; }` 静默等价）。 */
    if (!self->m_editable || !self->m_lineEdit) return;
    old = XLineEdit_completer(self->m_lineEdit);
    if (old == completer) return;
#if XTABLEWIDGET_ON
    /* 替换/解除：摘除旧补全器的 activated 联动（XObject_connect_1 不去重，
       先断后连防叠加）并清其对本组合框的关联位（借用卫生）。 */
    if (old) {
        XObject_disconnect((XObject*)old,
                             XSignal(XCompleter_activated_signal),
                             (XObject*)self, xcombo_completerActivatedSlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XCompleter_activatedIndex_signal),
                             (XObject*)self,
                             xcombo_completerActivatedIndexSlot);
        if (XCompleter_widget(old) == (XWidget*)self)
            XCompleter_setWidget(old, NULL);
    }
    self->m_completerActivatedRow = -1;
    /* [P0-54] 行编辑承载补全链路（前缀过滤/补全弹层/键导航），等价
     * Qt d->lineEdit->setCompleter(c)；NULL 同样经此清除（解除必须真的
     * 摘掉行编辑指针——completer() 从行编辑派生，否则解除无效）。 */
    XLineEdit_setCompleter(self->m_lineEdit, completer);
    if (completer) {
        /* Qt 6.8 qcombobox.cpp:1950-1963 的 setCompleter **不**给外部补全器
           挂模型（只有 setEditable 创建的默认补全器在 :1867 用 d->model
           构造）。此前本入口无条件 setModel 会把用户自备的词条模型悄悄
           换成组合框条目模型，属语义越界；删除该行为，模型由调用方负责。 */
        /* 对标 Qt：activated(index) + activated(text) → 置当前项 + 发射
           activated 对（前者优先映射源行，后者作文本回落）。 */
        XObject_connect((XObject*)completer,
                          XSignal(XCompleter_activatedIndex_signal),
                          (XObject*)self,
                          xcombo_completerActivatedIndexSlot,
                          XConnectionType_Direct);
        XObject_connect((XObject*)completer,
                          XSignal(XCompleter_activated_signal),
                          (XObject*)self, xcombo_completerActivatedSlot,
                          XConnectionType_Direct);
        /* 对标 Qt 末尾 c->setWidget(this)（qcombobox.cpp:1960-1961）：行
           编辑安装先置行编辑，此处覆盖为组合框——补全弹层锚到组合框。 */
        XCompleter_setWidget(completer, (XWidget*)self);
        /* completerMode 降级承载（见头注）：安装即置位；completer 在装
           期间内建前缀过滤停用（xcombo_editTextEditedSlot 闸），避免
           双层弹层。setCompleter(NULL) 不动本开关（显式意图保留）。 */
        self->m_completerMode = true;
    }
#else
    (void)old;
    (void)completer;
#endif /* XTABLEWIDGET_ON */
}
XCompleter* XComboBox_completer(const XComboBox* self)
{
    /* [P0-54 Qt 对齐] 读内嵌行编辑（qcombobox.cpp:1973-1977）——
     * 单一事实源在行编辑控制器，本组合框不再存第二份。 */
    if (!self || !self->m_lineEdit) return NULL;
    return XLineEdit_completer(self->m_lineEdit);
}

void XComboBox_setIconSize(XComboBox* self, int size)
{
    int i;
    if (!self || size <= 0 || size == (int)self->m_iconSize) return;
    self->m_iconSize = (int16_t)size;
    /* [P3-56] 解码缓存按旧尺寸落盘 ⇒ 全清（懒重解码），装饰立即重放。 */
    if (self->m_itemImages) {
        for (i = 0; i < self->m_itemCount; ++i) {
            if (self->m_itemImages[i]) {
                XClassDelete((XClass*)self->m_itemImages[i]);
                self->m_itemImages[i] = NULL;
            }
        }
    }
    xcombo_syncDecorations(self);
    /* §B10：图标尺寸变 ⇒ 行编辑让位宽变。[返工 P1 2026-11-15 订正引证]
     * Qt 的 setIconSize（qcombobox.cpp:1682-1691）只做 view()->setIconSize
     * + 清 sizeHint + updateGeometry，**不**直接调 updateLineEditGeometry
     * （此前注释误称「尾随」）；行编辑几何由下一次 updateLineEditGeometry
     * 收口。X 的行编辑几何是显式管理（子控件 setGeometry 模型，非绘制期
     * subControlRect 现算），图标尺寸变了必须当场同步——语义等价 Qt 的
     * 「下一次收口」结果，不是逐行对标（updateLineEditGeometry 本体在
     * qcombobox.cpp:1262-1279）。 */
    xcombo_syncLineEditGeometry(self);
    /* [P0-04 Qt 对齐] setIconSize 无条件失效重算（qcombobox.cpp:1685-1691：
     * view()->setIconSize(size); d->sizeHint = QSize(); updateGeometry()）。 */
    self->m_sizeHintValid = false;
    xcombo_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}
int XComboBox_iconSize(const XComboBox* self)
{ return self ? self->m_iconSize : 0; }

#endif /* XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON */

#endif /* XGUI_ON */
