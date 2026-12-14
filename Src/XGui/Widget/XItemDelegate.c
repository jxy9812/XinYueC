/**
 * @file       XItemDelegate.c
 * @brief      XItemDelegate 条目委托实现（编辑器四虚槽默认路径 + 内嵌行
 *             文本编辑器 + commitData/closeEditor 信号）。
 * @details    默认实现对标 Qt 6.8 QStyledItemDelegate 的缺省编辑器工厂：
 *             行文本编辑器（XLineEdit 本地派生 XItemLineEditor，参照
 *             XComboBox 内嵌 XComboEdit 方案）装载 EditRole 文本并全选、
 *             回写 EditRole 通路、按条目矩形整格摆放；编辑器键盘语义
 *             （Return/Enter 与 Tab/Backtab 提交关闭、Esc 放弃关闭、
 *             失焦提交关闭）对标 QStyledItemDelegate::eventFilter。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XItemDelegate.h"

/* [SP-06 2026-12-04] EditRole 文本 ↔ 编辑器类型值的格式串与族判别已移入
 * XItemEditorFactory.c 的值属性注册表（内建族惰性登记），本文件不再需要
 * 数值/日期解析头与各控件族头。 */
#include "XGuiConfig.h"
#include "XLineEdit.h"
#include "XItemEditorFactory.h"
#include "XObject.h"  /* XObject_deleteLater / installEventFilter / emitSignal。 */
#include "XMemory.h"
#include "XClass.h"
#include "XVarList.h"
#include "XEvent.h"
#include "XEventType.h"
#include "XStyleOption.h"  /* XStyleOptionViewItem / XStyleOptionViewItem_init（paint/sizeHint 选项）。 */
#include "XStyle.h"        /* 缺省 Paint 的 drawCheck/drawFocus 经样式绘制
                            * （XStyle_subElementRect_base/drawPrimitive_base/
                            * defaultStyle；头内本体按 XSTYLE_ON 裁剪）。 */
#include "XPainter.h"      /* XPainter_save/restore/setClipRect（绘制裁剪）。 */
#include "XIcon.h"         /* 缺省 Paint 的装饰（图标）绘制（XIcon_isNull/pixmap）。 */
#include "XPixmap.h"       /* 同上（图标像素图承载）。 */
#include "XCommonStyle.h"  /* 缺省 Paint 的文本省略（XCommonStyle_elideText）。 */
#include "XStringUtils.h"  /* [LISTWRAP 2026-12-10] XStrlen/XStrncat（末可见
                            * 行省略号的行文本拼装；同 XCommonStyle.c 用法）。 */
#include "XTextLayout.h"   /* [Qt 对齐 2026-11-18] WrapText 换行布局（行表/
                            * 总高/行内对齐；QTextLayout 的有界子集）。 */
#include "XTextOption.h"   /* 换行模式（WrapAtWordBoundaryOrAnywhere）。 */

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 绘制与测量的共用常量（绘制与测宽同源同参） ==================== */

/** @brief 装饰（图标）与文本起笔之间的间隙（像素）。
 *  @details 缺省 Paint 的装饰占位 `contentX += dw + 4` 与缺省 sizeHint
 *           的装饰占位宽（图标宽 + 本值）**同源**——图标不得压住文本，
 *           绘制与测宽用同一份常量，不得各写一份。 */
#define XIID_DECO_GAP 4

/** @brief 装饰缺省尺寸（option 未给 m_decorationSize 时的兜底，像素）。
 *  @details 缺省 Paint 的 `dw/dh` 与缺省 sizeHint 的装饰矩形兜底同源。
 *           「未给」按 Qt 的 QSize 有效性判据判定：任一轴 **负** ⇒ 未设置
 *           ⇒ 取本兜底；任一轴 **零** ⇒ 显式空盒（QSize(0,0) 有效但
 *           QIcon::pixmap 为空图）⇒ 不绘制、不占位。 */
#define XIID_DECO_FALLBACK 16

/* ==================== 信号发射助手 ==================== */

static void xide_emitEditor(XItemDelegate* self, size_t signal,
                            XWidget* editor)
{
    XVarList* args = XVarList_Create(XVar(XWidget*, editor));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xide_emitEditorHint(XItemDelegate* self, size_t signal,
                                XWidget* editor, int hint)
{
    XVarList* args = XVarList_Create(XVar(XWidget*, editor),
                                     XVar(int, hint));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* ==================== 默认虚槽实现（对标 QStyledItemDelegate 缺省编辑器） ==================== */

static XVtable* XItemLineEditor_class_init(void);

/* [SP-06 2026-12-04] 编辑器值读写统一走注册表（XItemEditorFactory 的
 * XItemEditorFactory_editorValueText / _setEditorValueText）：按编辑器类表
 * 沿 vtable 父链查 getter/setter。内建族（行编辑/勾选/自旋/日期/时间/
 * 日期时间）由工厂模块惰性登记，自定义族由调用方登记；未登记族安全跳过
 * （不崩、不污模型）。对标 Qt qitemdelegate.cpp:498-533 的
 * `editor->metaObject()->userProperty()` 反射；此前按控件族硬编码的
 * 判别 if 链已拆除（族判别与 Qt QVariant::toString 格式串一并落在工厂
 * 模块，与「工厂已知族」同源）。 */

static void VXItemDelegate_defaultSetEditorData(XItemDelegate* self,
                                                XWidget* editor,
                                                XAbstractItemView* view,
                                                int row, int col);
static void VXItemDelegate_defaultSetModelData(XItemDelegate* self,
                                               XWidget* editor,
                                               XAbstractItemView* view,
                                               int row, int col);

/*
 * 内嵌行文本编辑器（XItemLineEditor）：XLineEdit 不可直接修改，参照
 * XComboBox 内嵌 XComboEdit 方案本地派生。持有发起视图与所属委托回指，
 * 拦截编辑结束键并经委托信号走视图提交/关闭闭环（对标 Qt 缺省编辑器
 * 由 QStyledItemDelegate::eventFilter 拦截结束键的壳-过滤关系）。
 */
XCLASS_DEFINE_BEGING(XItemLineEditor)
XCLASS_DEFINE_EXTEND_END(XItemLineEditor, XLineEdit)

/** @brief 委托内嵌行编辑器对象；m_base 必须是第一个成员。 */
typedef struct XItemLineEditor
{
    XLineEdit m_base;                 /**< 基类成员（嵌 XLineEdit）；必须是第一个。 */
    XAbstractItemView* m_view;        /**< 发起编辑的视图（借用；可为 NULL）。 */
    XItemDelegate* m_delegate;        /**< 所属委托（借用；信号发射源）。 */
} XItemLineEditor;

static void VXItemLineEditor_keyPressEvent(XWidget* self, XEvent* event);
static void VXItemLineEditor_focusOutEvent(XWidget* self, XEvent* event);

/** @brief 键盘：Return/Enter 与 Tab/Backtab 提交并关闭（NoHint/
 *         EditNextItem/EditPreviousItem，提交分支）；Esc 放弃关闭
 *         （RevertModelCache，放弃分支）；其余键交基类控制器正常编辑
 *         （对标 QStyledItemDelegate::eventFilter 的结束键拦截）。 */
static void VXItemLineEditor_keyPressEvent(XWidget* self, XEvent* event)
{
    XItemLineEditor* edit = (XItemLineEditor*)self;
    XItemDelegate* delegate;
    XKeyEvent* ke;
    int key;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) {
        XClass_Parent(XLineEdit, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    delegate = edit->m_delegate;
    ke = (XKeyEvent*)event;
    key = XKeyEvent_key(ke);
    if (!delegate || !edit->m_view) {
        XClass_Parent(XLineEdit, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    if (key == (int)XKey_Return || key == (int)XKey_Enter) {
        /* 提交分支：commitData（落模型）→ closeEditor(NoHint)。 */
        XItemDelegate_commitData_signal(delegate, (XWidget*)edit);
        XItemDelegate_closeEditor_signal(
            delegate, (XWidget*)edit, XItemDelegateEndEditHint_NoHint);
        XEvent_accept(event);
        return;
    }
    if (key == (int)XKey_Escape) {
        /* 放弃分支：仅 closeEditor(RevertModelCache)，不写模型。 */
        XItemDelegate_closeEditor_signal(
            delegate, (XWidget*)edit,
            XItemDelegateEndEditHint_RevertModelCache);
        XEvent_accept(event);
        return;
    }
    if (key == (int)XKey_Tab || key == (int)XKey_Backtab) {
        /* 提交分支 + 编辑链：Tab→下一项、Backtab→上一项（对标 Qt）。 */
        XItemDelegate_commitData_signal(delegate, (XWidget*)edit);
        XItemDelegate_closeEditor_signal(
            delegate, (XWidget*)edit,
            key == (int)XKey_Tab
                ? XItemDelegateEndEditHint_EditNextItem
                : XItemDelegateEndEditHint_EditPreviousItem);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XLineEdit, EXWidget_KeyPressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 失焦：先走基类回显状态推送，再在会话未关闭时经提交分支关闭
 *         （对标 Qt 编辑器失焦 → closeEditor(NoHint) 提交关闭；
 *         m_editClosing 门禁抑制视图主动关闭时的重入）。 */
static void VXItemLineEditor_focusOutEvent(XWidget* self, XEvent* event)
{
    XItemLineEditor* edit = (XItemLineEditor*)self;
    XAbstractItemView* view;
    XClass_Parent(XLineEdit, EXWidget_FocusOutEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!edit || !edit->m_view || !edit->m_delegate) return;
    view = edit->m_view;
    if (view->m_editClosing) return;
    if (view->m_editor != (XWidget*)edit) return;
    XItemDelegate_closeEditor_signal(
        edit->m_delegate, (XWidget*)edit, XItemDelegateEndEditHint_NoHint);
}

/** @brief 内嵌行编辑器子类虚表：覆写按键与失焦，其余继承 XLineEdit。 */
static XVtable* XItemLineEditor_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XItemLineEditor)
    XVTABLE_INHERIT_XCLASS(XLineEdit);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXItemLineEditor_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusOutEvent,
                             VXItemLineEditor_focusOutEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 创建编辑器：工厂链（显式工厂 → 应用替换的进程缺省工厂）→
 *         内嵌行编辑器缺省路径（父控件=视图，对象移交视图托管）。 */
static XWidget* VXItemDelegate_defaultCreateEditor(XItemDelegate* self,
                                                   XAbstractItemView* view,
                                                   int row, int col)
{
    XItemLineEditor* editor;
    const XItemEditorFactory* factory;
    (void)row;
    (void)col;
    if (!view) return NULL;
    /* [B7 2026-12-08 补 factory 回落链] Qt 事实源：
     *   - qitemdelegate.cpp:472-487：`const QItemEditorFactory *factory =
     *     d->f; if (factory == nullptr) factory =
     *     QItemEditorFactory::defaultFactory(); QWidget *w =
     *     factory->createEditor(index.data(Qt::EditRole).userType(), parent);
     *     if (w) w->setFocusPolicy(Qt::WheelFocus);`（QStyledItemDelegate
     *     同口径：qstyleditemdelegate.cpp:59-62 的
     *     `factory ? factory : defaultFactory()` 与 :412-421 的 createEditor）；
     *   - qitemeditorfactory.cpp:138-146：工厂内 creatorMap 未命中时若非
     *     自身则回落 `defaultFactory()->createEditor(...)`（该环已由
     *     XItemEditorFactory_createEditor 实现）。
     * 旧实现只走 `d->f`（显式设置的工厂），`d->f == nullptr ⇒
     * defaultFactory()` 这一环缺失 —— 应用经 setDefaultFactory() 换装的
     * 进程缺省工厂对「未设委托工厂」的委托完全无效（Qt 文档明示新缺省
     * 工厂对既有与新委托都生效）。现补齐该环。
     * 仍登记的有界差异（不翻行，矩阵行维持「映射」）：
     *   ① userType 恒 10（QString）：模型 EditRole 只有 XString 文本通道，
     *      表达不了 QVariant 的 `EditRole.userType()` —— 形状差异；
     *   ② 内建缺省工厂（XDefaultItemEditorFactory）不进入本分支：其
     *      QString 编辑器是同族裸 XLineEdit，而本库缺省编辑路径由内嵌
     *      XItemLineEditor 承载（Return/Esc/Tab 键处理、主题类名
     *      XItemLineEditor、虚拟键盘族判定均依赖它）⇒ 「内建缺省」等价于
     *      本库的内嵌编辑器缺省路径（QExpandingLineEdit 的 X 等价物）；
     *   ③ 工厂链全落空（显式/缺省工厂均无产出）⇒ Qt 返回 nullptr（视图
     *      不开编辑器），本库回落内嵌行编辑器（保证编辑可用）——
     *      fail-open 方向的有界差异。
     * [SP-06 2026-12-04] 类型协商保持现状：仍按 userType=10 向工厂要编辑器
     * ——模型 EditRole 只有 XString 文本通道，表达不了 Qt QVariant 的
     * userType，这是**形状差异**（登记，不翻）。委托侧的值读写键已改为
     * 编辑器**类表**注册表（与 userType 解耦，见 XItemEditorFactory.h 的
     * 值属性编解码注册表段）：自定义工厂返回任意控件，只要调用方登记了
     * getter/setter 即可装初值/回写。 */
    factory = self ? self->m_itemEditorFactory : NULL;
    if (!factory && !XItemEditorFactory_defaultFactoryIsBuiltin())
        factory = XItemEditorFactory_defaultFactory();
    if (factory)
    {
        XWidget* w = XItemEditorFactory_createEditor(
            factory, 10 /* QMetaType::QString */, (XWidget*)view);
        if (w)
        {
            /* Qt :484-487：工厂产出的编辑器统一设 WheelFocus。 */
            XWidget_setFocusPolicy(w, XWidgetFocusPolicy_WheelFocus);
            /* [2026-11-24 F5] 装提交链过滤器（Qt 视图把委托装成编辑器
             * 事件过滤器，qabstractitemview.cpp:4487）。内嵌 XItemLineEditor
             * 自带键处理，不经此分支。 */
            XObject_installEventFilter((XObject*)w, (XObject*)self);
            return w;
        }
    }
    editor =
        (XItemLineEditor*)XMemory_malloc(sizeof(*editor),
                                         XCLASS_DEFAULT_MEMORY_TYPE);
    if (!editor) return NULL;
    XMemset(editor, 0, sizeof(*editor));
    XLineEdit_init(&editor->m_base, (XWidget*)view, 0);
    XClassSetVtable(editor, XItemLineEditor);
    editor->m_view = view;
    editor->m_delegate = self;
    Set_Class_Memory(editor, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(editor, true);
    return (XWidget*)editor;
}

/** @brief 销毁编辑器：对标 Qt 缺省 destroyEditor 的延迟销毁
 *         （qabstractitemdelegate.cpp:237-241 `editor->deleteLater()`）。 */
static void VXItemDelegate_defaultDestroyEditor(XItemDelegate* self,
                                                XWidget* editor)
{
    (void)self;
    if (!editor) return;
    XObject_deleteLater((XObject*)editor);
}

/** @brief 装载初值：EditRole 文本经编辑器族的注册编解码写入（行编辑族
 *         写入后全选，对标 QExpandingLineEdit 的 selectAllOnFocus——键入
 *         即整体替换原值）。 */
static void VXItemDelegate_defaultSetEditorData(XItemDelegate* self,
                                                XWidget* editor,
                                                XAbstractItemView* view,
                                                int row, int col)
{
    const char* text;
    (void)self;
    if (!editor || !view) return;
    text = XAbstractItemView_itemText(view, row, col,
                                      XItemDataRole_EditRole);
    if (!text) text = "";
    /* [SP-06 2026-12-04] 通用值属性写（对齐 Qt qitemdelegate.cpp:498-512
     * `editor->setProperty(userProperty, v)`）：查编辑器族登记表，
     * 未登记族返回 false ⇒ 安全跳过（不装初值、不碰编辑器）。 */
    (void)XItemEditorFactory_setEditorValueText(editor, text);
}

/** @brief 回写模型：编辑器族的注册编解码读出 EditRole 文本后写模型
 *         setData（发射 dataChanged 驱动视图刷新，对标 Qt 提交链
 *         setModelData）。 */
static void VXItemDelegate_defaultSetModelData(XItemDelegate* self,
                                               XWidget* editor,
                                               XAbstractItemView* view,
                                               int row, int col)
{
    const char* text;
    char buf[64];
    if (!editor || !view) return;
    /* [SP-06 2026-12-04] 通用值属性读（对齐 Qt qitemdelegate.cpp:521-533
     * 读 userProperty）：未登记族返回 NULL ⇒ 跳过（不写模型、不发尺寸
     * 提示信号）。 */
    text = XItemEditorFactory_editorValueText(editor, buf, sizeof(buf));
    if (!text) return;
    XAbstractItemView_setItemText(view, row, col,
                                  XItemDataRole_EditRole, text);
    /* 回写可能改变条目文本 ⇒ 尺寸提示可能变化：对标 QAbstractItemDelegate
     * 的 sizeHintChanged 语义（委托确知尺寸提示变化时发射）在本缺省路径
     * 的落点。 */
    XItemDelegate_sizeHintChanged_signal(self, row, col);
}

/** @brief 摆放几何：条目矩形整格（对标 Qt 缺省 editor->setGeometry
 *         (option.rect)）。 */
static void VXItemDelegate_defaultUpdateEditorGeometry(
    XItemDelegate* self, XWidget* editor, const XRect* cellRect)
{
    (void)self;
    if (!editor || !cellRect) return;
    XWidget_setGeometryRect(editor, cellRect);
}

/* ==================== 绘制面（paint/sizeHint，本批接通） ==================== */

/* ==================== 条目文本布局（WrapText 共用，[Qt 对齐 2026-11-18]） ==================== */

/** @brief 取 option 的显示文本（m_text 优先，其次基类 m_text；借用）。 */
static const char* xiid_optionText(const XStyleOptionViewItem* option)
{
    if (!option) return NULL;
    if (option->m_text) return option->m_text;
    return option->m_base.m_text;
}

/** @brief 解析文本字体：显式 font > option->m_font > NULL（缺省字体）。 */
static const XFont* xiid_optionFont(const XStyleOptionViewItem* option,
                                    const XFont* font)
{
    if (font) return font;
    return option ? option->m_font : NULL;
}

/**
 * @brief 取条目显示文本（对标 Qt `index.data(Qt::DisplayRole)`）。
 * @details ① option 自带文本优先（option->m_text，其次 m_base.m_text）——
 *          绘制路径已把模型文本填进 option；② option 无文本时经**视图**
 *          取模型 DisplayRole 文本：Qt 的 sizeHint 走 **index**（模型数据）
 *          而非 option（qitemdelegate.cpp:416-421 的 displayRect 取数），
 *          框架侧 (view,row,col) 即 index 的等价物（列宽测算路径给的
 *          option 不带文本，见 XTableView.c 的 resizeColumnToContents）。
 * @param option 条目样式选项（借用；可空）。
 * @param view   发起测算的视图（借用；可空）。
 * @param row    行号。
 * @param col    列号。
 * @return 借用文本指针；无文本返回 NULL。
 */
static const char* xiid_itemDisplayText(const XStyleOptionViewItem* option,
                                        XAbstractItemView* view, int row,
                                        int col)
{
    const char* text = xiid_optionText(option);
    if (text && text[0]) return text;
    if (!view) return NULL;
    text = XAbstractItemView_itemText(view, row, col,
                                      XItemDataRole_DisplayRole);
    return (text && text[0]) ? text : NULL;
}

/** @brief 解析模型 SizeHintRole 的尺寸文本（"宽x高"，如 "123x45"）。
 *
 *  **为什么是文本**：Qt 的 SizeHintRole 承载 QVariant<QSize>；本库模型
 *  的 role 通道（`XAbstractItemModel_dataRole` / `setItemData`）只承载
 *  `XString`，故 QSize 以十进制文本 `"<宽>x<高>"` 表达（'x'/'X' 分隔，
 *  两侧空白忽略）。这是**唯一的模型 role 13 通道**——视图 role 叠加表
 *  （CheckState/TextAlignment/Font/Decoration）不承载尺寸。
 *
 *  @param text UTF-8 尺寸文本（借用；可空）。
 *  @param out  输出尺寸（非空；失败时保持原值）。
 *  @return 解析成功返回 true（宽高均 ≥0 且文本全量消费）。
 *
 *  @note 负值/小数点/多余尾串一律判失败（Qt 的 QSize 只接受整数，且
 *        本通道没有额外的单位后缀语义）⇒ 调用方回落布局分支，不让畸形
 *        文本冒充尺寸。数值上限 1e6 防溢出（远超任何合理控件尺寸）。
 */
static bool xiid_parseSizeHintText(const char* text, XSize* out)
{
    const char* p = text;
    int width = 0;
    int height = 0;
    int digits = 0;
    if (!text || !out) return false;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p < '0' || *p > '9') return false;
    while (*p >= '0' && *p <= '9') {
        if (width > 1000000) return false;
        width = width * 10 + (int)(*p - '0');
        ++p;
        ++digits;
    }
    if (digits == 0) return false;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != 'x' && *p != 'X') return false;
    ++p;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p < '0' || *p > '9') return false;
    digits = 0;
    while (*p >= '0' && *p <= '9') {
        if (height > 1000000) return false;
        height = height * 10 + (int)(*p - '0');
        ++p;
        ++digits;
    }
    if (digits == 0) return false;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '\0') return false;
    out->width = width;
    out->height = height;
    return true;
}

/** @brief 垂直对齐偏移（对标 Qt alignedRect 的垂直分支）。
 *  @details Top=0；VCenter 居中；其余（含未置垂直位）按 Bottom 且
 *           **额外留 2px 下内边距**——Bottom 基线 = 格底 − descent − 2，
 *           与 XTableView 历史单行基线（`y + cellH - 6`；缺省字体
 *           descent=4）逐像素一致，wrap=true（缺省）时短文本不会相对
 *           改造前下移 2px。多行时该 2px 同时成为上下对称的呼吸位
 *           （行高测算在换行时补 2×XTV_CONTENT_VMARGIN）。 */
static int xiid_verticalOffset(uint32_t alignment, int availH, int textH)
{
    if (alignment & XPAINTER_TEXT_ALIGN_TOP) return 0;
    if (alignment & XPAINTER_TEXT_ALIGN_VCENTER) return (availH - textH) / 2;
    if (alignment & XPAINTER_TEXT_ALIGN_BOTTOM) return availH - textH - 2;
    /* [L4717 2026-12-01] 无竖直位 = 顶对齐（换行路径缺省剔掉基类
     * initViewItemOption 写入的 VCENTER 位后落到本分支）：Qt 的
     * QStyle::alignedRect 对无竖直位的对齐不调整 y（qstyle.cpp:2171-
     * 2187）。此前无位回退「底对齐−2」（与显式 Bottom 同流），缺省与
     * 显式无法区分；现显式 BOTTOM 单列保留原值，缺省（视图侧已剔
     * VCENTER，见 XListView/XTableView 的换行选项构造）落顶对齐。 */
    return 0;
}

/** @brief 绘制文本的 UTF-8 字节区间 [start,end)（单行；分块避免长行截断）。
 *  @details XPainter 只提供 NUL 结尾的单行绘人口（XPainter_drawText），
 *           本助手按 ≤127 字节分块拷贝到栈缓冲，块边界回退到 UTF-8 码点
 *           起始字节；每块以 XPainter_textWidthRange 累计 x 推进（与
 *           绘制同一字体/度量链），长行不会因固定缓冲被截掉。
 *  @param painter   绘制器（字体已由调用方设好）。
 *  @param text      整段文本（借用；区间来自 XTextLayout 行表，不含 '\n'）。
 *  @param start     行首字节偏移（含）。
 *  @param end       行尾字节偏移（排他）。
 *  @param x         行首笔 x。
 *  @param baselineY 行基线 y。
 *  @param color     ARGB32 文本色。
 */
static void xiid_drawTextRange(XPainter* painter, const char* text,
                               int start, int end, int x, int baselineY,
                               uint32_t color)
{
    char buf[128];
    const XFont* font;
    if (!painter || !text || start < 0 || end <= start) return;
    font = XPainter_font(painter);
    while (start < end) {
        int chunkEnd = start + (int)sizeof(buf) - 1;
        if (chunkEnd > end) chunkEnd = end;
        /* 不切断 UTF-8 码点：块尾落在续字节（10xxxxxx）上时回退。 */
        while (chunkEnd > start && chunkEnd < end &&
               (((unsigned char)text[chunkEnd]) & 0xC0u) == 0x80u)
            --chunkEnd;
        if (chunkEnd <= start) chunkEnd = end; /* 防守：保证前进。 */
        XMemcpy(buf, text + start, (size_t)(chunkEnd - start));
        buf[chunkEnd - start] = '\0';
        XPainter_drawText(painter, x, baselineY, buf, color);
        x += XPainter_textWidthRange(font, text, start, chunkEnd);
        start = chunkEnd;
    }
}

/** @brief 换行路径左右内缩（像素）＝ PM_FocusFrameHMargin + 1。
 *  @details [L4717 2026-12-01] 对标 Qt 换行可用宽算式——
 *           `textMargin = pixelMetric(PM_FocusFrameHMargin) + 1`、
 *           `textRect = rect.adjusted(textMargin, 0, -textMargin, 0)`
 *           （qitemdelegate.cpp:619-620；QCommonStylePrivate::
 *           viewItemDrawText 同式，qcommonstyle.cpp:1045-1046）。
 *           X 框架该度量同返回 dpiScaled(2)（XCommonStyle.c:4520-4521；
 *           +1 先例 XCommonStyle.c:4609）⇒ 缺省每侧 3px、换行可用宽 =
 *           rect − 6。只服务 WrapText 分支（drawText 的 availW /
 *           paint_base 的起笔 / displayRect / XTreeView、XTableView 换行
 *           测高同源同参）；单行路径仍用 XITEMDELEGATE_TEXT_HMARGIN
 *           （常量未改，单行像素零漂移）。
 */
static int xiid_wrapHMargin(void)
{
#if XSTYLE_ON
    XStyle* style = XStyle_defaultStyle();
    int pm = style ? XStyle_pixelMetric_base(style,
                                            XStylePM_FocusFrameHMargin, NULL)
                   : 0;
    return (pm > 0 ? pm : 2) + 1;
#else
    return XITEMDELEGATE_TEXT_HMARGIN;
#endif /* XSTYLE_ON */
}

void XItemDelegate_drawText(XPainter* painter,
                            const XStyleOptionViewItem* option,
                            uint32_t textColor, int contentX,
                            const XFont* font)
{
    XRect rect;
    const char* text;
    const XFont* useFont;
    int availW;
    uint32_t flags;
    if (!painter || !option) return;
    rect = option->m_base.m_rect;
    text = xiid_optionText(option);
    if (rect.width <= 0 || rect.height <= 0 || !text || !text[0]) return;
    /* [L4717 2026-12-01] 共享表达式按 features 分叉：换行分支右内缩 =
     * PM_FocusFrameHMargin+1（起笔侧已由调用方扣同一内缩，见
     * paint_base 的 drawText 调用点）；单行分支保持历史口径（右内缩
     * XITEMDELEGATE_TEXT_HMARGIN，像素零漂移）。 */
    if (option->m_features & XStyleOptionViewItemFeature_WrapText)
        availW = rect.x + rect.width - contentX - xiid_wrapHMargin();
    else
        availW = rect.x + rect.width - contentX - XITEMDELEGATE_TEXT_HMARGIN;
    if (availW <= 0) return;
    useFont = xiid_optionFont(option, font);
    if (useFont) XPainter_setFont(painter, useFont);
    flags = option->m_displayAlignment &
            (XPAINTER_TEXT_ALIGN_HORIZONTAL_MASK |
             XPAINTER_TEXT_ALIGN_VERTICAL_MASK);
    if (option->m_features & XStyleOptionViewItemFeature_WrapText) {
        /* 换行（对标 QItemDelegate::drawDisplay 的 wrap 分支，
         * qitemdelegate.cpp:621-651）：布局引擎按列宽逐行断行，本函数只
         * 按行表落墨。模式取 WrapAtWordBoundaryOrAnywhere（任务书口径；
         * XTextLayout 已实现「词界优先、超长词内任意断」的两段式）。
         *
         * [LISTWRAP 2026-12-10] 溢出截行 + 末可见行省略号（对标缺省链
         * QCommonStylePrivate::calculateElidedText，
         * qcommonstyle.cpp:889-962 / viewItemDrawText :1040-1060）：
         * QListView::wordWrap 文档（qlistview.cpp:1671-1684）明写
         * "It will print ellipsis for text that cannot be shown"——旧行为
         * 整段逐行落墨、行高装不下时下一行被条目裁剪「腰斩」且无省略
         * 号，未兑现该契约。现按可见高度截行：
         * ① 整行在条目顶外（行底 ≤ rect.y）跳过（calculateElidedText
         *    的 above visible rect 分支，:920-924）；
         * ② 整行在条目底外（行顶 ≥ rect 底）停画（below visible text
         *    can stop，:960-961）；
         * ③ 「末可见行」= 最后一行**完整可见**（行底 ≤ rect 底）且其后
         *    还有行——对其打省略号（Qt :944 `text += QChar(0x2026)` 后
         *    :947 按 textElideMode 省略到可用宽；省略号走既有
         *    XCommonStyle_elideText）；其后各行一律不画（腰斩行消灭）。
         *    行高连一行都装不下时退化为首个可见行打省略号。
         *    整段装得下（末行完整可见且其后无行）⇒ 全部逐行原样画、
         *    无省略号（与改造前逐像素一致；XTableView/XTreeView 的 wrap
         *    自动行高 ≥ 整段高，不走本截行分支，语义零漂移）。
         *  有界差异（登记）：Qt 的省略落点随对齐分叉——VCenter 用
         *  viewItemTextLayout 的 maxHeight 截断取「最后完整可见行」
         *  （qcommonstyle.cpp:878-885），Top 用「下一行可见不足半行」
         *  半行规则（:931-936）且 Qt 无逐条目裁剪、省略行可溢出到相邻
         *  条目带；X 的缺省 Paint 逐条目裁剪（本文件 paint_base 的
         *  m_clipPainting IntersectClip）下统取「最后完整可见行」，省略
         *  号恒落在条目内可见带。
         *  另一有界差异：Qt 缺省链条目高随 wrap 经委托 sizeHint 扩到整
         *  段高（viewItemSize，qcommonstyle.cpp:970-1024）；X 的
         *  XListView 缺省委托不覆写 SizeHint ⇒ 行高保持槽位下限
         *  （XListView.c xlv_rowHeightAt），溢出场景即本分支的截行+
         *  省略号（「行高不扩」已登记为有界差异）。 */
        XTextLayout layout;
        XTextOption textOpt;
        int lineCount;
        int totalH;
        int y0;
        int rectBottom;
        int elideIndex;
        int i;
        XTextOption_init(&textOpt);
        XTextOption_setWrapMode(&textOpt,
                                XTextOptionWrap_WordBoundaryOrAnywhere);
        XTextOption_setAlignment(&textOpt,
                                 (int)(flags &
                                       XPAINTER_TEXT_ALIGN_HORIZONTAL_MASK));
        XTextLayout_init(&layout);
        XTextLayout_setText_utf8(&layout, text, -1);
        XTextLayout_setFont(&layout, useFont);
        XTextLayout_setTextOption(&layout, &textOpt);
        XTextLayout_setLineWidth(&layout, availW);
        lineCount = XTextLayout_lineCount(&layout);
        totalH = XTextLayout_totalHeight(&layout);
        y0 = rect.y + xiid_verticalOffset(flags, rect.height, totalH);
        rectBottom = rect.y + rect.height;
        /* 先定省略行：最后一行完整可见且其后还有行的行下标；找不到
         * （行高装不下一行）取首个可见行。 */
        elideIndex = -1;
        {
            int lastFull = -1;
            int firstVisible = -1;
            for (i = 0; i < lineCount; ++i) {
                XTextLayoutLine line;
                int lineTop;
                if (!XTextLayout_lineAt(&layout, i, &line)) continue;
                lineTop = y0 + line.m_y;
                if (lineTop + line.m_height <= rect.y) continue;
                if (lineTop >= rectBottom) break;
                if (firstVisible < 0) firstVisible = i;
                if (lineTop + line.m_height <= rectBottom) lastFull = i;
            }
            if (lastFull >= 0 && lastFull + 1 < lineCount)
                elideIndex = lastFull;
            else if (lastFull < 0 && firstVisible >= 0)
                elideIndex = firstVisible;
            /* lastFull 为末行（其后无行）⇒ 整段装得下或截断发生在头部
             * （底对齐）⇒ 不打省略号（calculateElidedText 同判）。 */
        }
        for (i = 0; i < lineCount; ++i) {
            XTextLayoutLine line;
            int lineTop;
            if (!XTextLayout_lineAt(&layout, i, &line)) continue;
            lineTop = y0 + line.m_y;
            if (lineTop + line.m_height <= rect.y) continue;
            if (lineTop >= rectBottom) break;
            if (i == elideIndex) {
                /* 末可见行：行文本 += U+2026 后按 m_textElideMode 省略
                 * 到可用宽（Qt :944-947 同序）。XCommonStyle_elideText 只
                 * 在截断时补省略号 ⇒ U+2026 必须先手工拼上：行+dots 装
                 * 得下时保留为「截断指示」、装不下时被省略扫描裁掉并由
                 * 其自补的省略号接管——两种结局恒有省略号。 */
                char lineBuf[256];
                char elideBuf[256];
                const char* shown;
                int len = line.m_end - line.m_start;
                if (len > (int)sizeof(lineBuf) - 8)
                    len = (int)sizeof(lineBuf) - 8;
                while (len > 0 &&
                       ((((unsigned char)text[line.m_start + len]) &
                         0xC0u) == 0x80u))
                    --len;   /* 不切断 UTF-8 码点（同 xiid_drawTextRange）。 */
                XMemcpy(lineBuf, text + line.m_start, (size_t)len);
                lineBuf[len] = '\0';
                XStrncat(lineBuf, "\xe2\x80\xa6",
                         (size_t)(sizeof(lineBuf) - 1));
#if XSTYLE_ON
                shown = XCommonStyle_elideText(elideBuf,
                                               (int)sizeof(elideBuf),
                                               lineBuf,
                                               (int)option->m_textElideMode,
                                               availW,
                                               XPainter_font(painter));
#else
                shown = lineBuf;
                (void)elideBuf;
#endif /* XSTYLE_ON */
                xiid_drawTextRange(painter, shown, 0, (int)XStrlen(shown),
                                   contentX + line.m_x,
                                   lineTop + line.m_baseline, textColor);
                break;   /* 省略行之后不再画（腰斩行消灭）。 */
            }
            xiid_drawTextRange(painter, text, line.m_start, line.m_end,
                               contentX + line.m_x,
                               lineTop + line.m_baseline, textColor);
        }
        XClassDeinit((XClass*)&layout);
        return;
    }
    {
        /* 单行（既有口径，像素零漂移）：按 m_textElideMode 省略后
         * drawTextRect 对齐绘制；对齐缺省左/底与历史基线一致。 */
        XRect textRect;
        char elideBuf[256];
        const char* shown;
        if (!(flags & XPAINTER_TEXT_ALIGN_HORIZONTAL_MASK))
            flags |= XPAINTER_TEXT_ALIGN_LEFT;
        if (!(flags & XPAINTER_TEXT_ALIGN_VERTICAL_MASK))
            flags |= XPAINTER_TEXT_ALIGN_BOTTOM;
#if XSTYLE_ON
        shown = XCommonStyle_elideText(elideBuf, (int)sizeof(elideBuf), text,
                                       (int)option->m_textElideMode, availW,
                                       XPainter_font(painter));
#else
        shown = text;
        (void)elideBuf;
#endif /* XSTYLE_ON */
        XRect_init(&textRect, contentX, rect.y, availW, rect.height);
        XPainter_drawTextRect(painter, &textRect, flags, shown, textColor);
    }
}

int XItemDelegate_textHeight(const XStyleOptionViewItem* option, int width,
                             const XFont* font)
{
    const char* text;
    const XFont* useFont;
    if (!option) return 0;
    text = xiid_optionText(option);
    if (!text || !text[0]) return 0;
    useFont = xiid_optionFont(option, font);
    if ((option->m_features & XStyleOptionViewItemFeature_WrapText) &&
        width > 0) {
        XTextLayout layout;
        XTextOption textOpt;
        int height;
        XTextOption_init(&textOpt);
        XTextOption_setWrapMode(&textOpt,
                                XTextOptionWrap_WordBoundaryOrAnywhere);
        XTextOption_setAlignment(
            &textOpt, (int)(option->m_displayAlignment &
                            XPAINTER_TEXT_ALIGN_HORIZONTAL_MASK));
        XTextLayout_init(&layout);
        XTextLayout_setText_utf8(&layout, text, -1);
        XTextLayout_setFont(&layout, useFont);
        XTextLayout_setTextOption(&layout, &textOpt);
        XTextLayout_setLineWidth(&layout, width);
        height = XTextLayout_totalHeight(&layout);
        XClassDeinit((XClass*)&layout);
        return height;
    }
    return XPainter_textHeight(useFont);
}

/**
 * @brief 缺省 Paint 虚槽（对标 QItemDelegate::paint 的最小真实绘制）。
 *
 *        **Qt 6.8 原文（qitemdelegate.cpp:366-436）**：
 *        `QItemDelegate::paint` 依次做
 *        `painter->save(); if (d->clipPainting) painter->setClipRect(opt.rect);`
 *        → 取 DecorationRole/CheckStateRole/DisplayRole → `doLayout` →
 *        `drawBackground` / `drawCheck` / `drawDecoration` / `drawDisplay` /
 *        `drawFocus` → `painter->restore()`。
 *        即**基类 paint 是真绘制**，不是空操作。
 *
 *        本实现取其「最小子集」落墨（自造编码下 option 已带的字段）：
 *        ① **背景/选中态**：BackgroundRole 纯色（option.m_backgroundColor）
 *           优先；否则选中态按调色板 Highlight 铺底（未选中不铺底——
 *           Qt 的 drawBackground 也只在有背景刷或选中时铺）。
 *        ①½ **勾选框**（[2026-11-28 drawCheck 接线] 对标 Qt drawCheck，
 *           qitemdelegate.cpp:730-767）：option.m_features 带
 *           HasCheckIndicator 时，经
 *           `XStyle_subElementRect_base(SE_ItemViewItemCheckIndicator)`
 *           取矩形、`drawPrimitive(PE_IndicatorItemViewItemCheck)` 落墨，
 *           state 按 m_checkState（0/1/2 → Off/NoChange/On）并**清
 *           HasFocus**（Qt `opt.state &= ~State_HasFocus`——勾选框不吃
 *           焦点态）；**带 HasCheckIndicator 才画**（m_checkState 单独
 *           存在不画，同 Qt 的 features 闸）。顺序在背景与装饰之间
 *           （Qt drawBackground → drawCheck → drawDecoration）。
 *        ② **装饰（图标）**：option.m_icon 非空且非空图标时按
 *           m_decorationSize 取像素图画在条目左缘。
 *        ③ **文本**：option.m_text 优先、其次 option.m_base.m_text；
 *           按 m_textElideMode 省略（XCommonStyle_elideText，模式编号与
 *           Qt::TextElideMode 一致）、按 m_displayAlignment 对齐；
 *           **[Qt 对齐 2026-11-18]** option.m_features 置
 *           XStyleOptionViewItemFeature_WrapText 时改走 XTextLayout 换行
 *           （按条目宽逐行排布，等价 QItemDelegate::drawDisplay 的
 *           `QTextOption` wrap 分支），否则维持单行省略；
 *           文本色取调色板 WindowText/HighlightedText（选中态取后者）。
 *           本段同时记录**显示矩形**（displayRect = 文本实际绘制区：
 *           单行 = drawText 省略分支矩形、换行 = 换行文本区；无文本则
 *           无效）——④ 的焦点框取数同源。
 *        ④ **焦点框**（[2026-11-28 drawFocus 接线] 对标 Qt drawFocus，
 *           qitemdelegate.cpp:703-722）：state 带 HasFocus 且显示矩形
 *           有效时，构造 `XStyleOptionFocusRect`（rect = displayRect，
 *           state |= KeyboardFocusChange|Item，backgroundColor =
 *           Highlight(选中)/Window，色组 Enabled→Active/Disabled——同
 *           XCommonStyle CE_ItemViewItem 焦点分支，qcommonstyle.cpp:
 *           216-227）→ `drawPrimitive(PE_FrameFocusRect)`。无文本 ⇒
 *           显示矩形无效 ⇒ 不画（Qt displayRect 为空 QRect 时的同款
 *           `!rect.isValid()` 早退）。
 *        （[delegate-gate 2026-11-28] **缺省 Paint 是四视图条目内容的统一
 *          渲染路径**：XTableView / XTableWidget / XListView / XTreeWidget
 *          的 paintEvent 逐格解析生效委托（XAbstractItemView_resolveDelegate）
 *          并经 XItemDelegate_paint_base 分派——**缺省委托（未覆写 Paint）
 *          也被消费**（paintOverridden 闸已拆除，视图不再自绘条目内容），
 *          对标 Qt「视图只画行底/网格/分支，条目内容一律
 *          itemDelegateForIndex(index)->paint」的统一调用
 *          （qtableview.cpp:1054 / qlistview.cpp:1078 / qtreeview.cpp:1852）。
 *          本槽的勾选/焦点段由此进入缺省视图路径：HasCheckIndicator
 *          特征位与 State_HasFocus 由各视图 option 构造点转发。）
 *
 *        **状态作用域**：本槽整体被一次 `painter->save()` … `painter->
 *        restore()` 包裹（对齐 Qt qitemdelegate.cpp:376-378/435）⇒ 字体、
 *        画笔、裁剪与变换**原样复原**给调用方；特别地，用 option 字体
 *        画完文本后**不做** `XPainter_setFont(painter, NULL)`（那复位的是
 *        **默认**字体而非调用方原字体，与 Qt 的 save/restore 语义不符）。
 *
 *        **与既有视图绘制的关系（[delegate-gate 2026-11-28] 翻新）**：
 *        条目**内容**绘制统一归委托（缺省槽即本实现，覆写者替代本实现），
 *        视图保留行底色/交替色/网格线/行分隔线/表头/树分支（对标 Qt 的
 *        PE_PanelItemViewRow 与 drawBranches 都归视图）⇒ 不存在
 *        「视图自绘 + 委托绘制」双画。`XItemDelegate_paintOverridden`
 *        保留为「是否覆写 Paint」的信息性判定（sizeHint 消费闸等仍用），
 *        **不再是**视图 paintEvent 的消费闸。
 *
 * @param self   目标委托。
 * @param painter 绘制器（已平移到视图局部原点）。
 * @param option 条目样式选项（矩形/状态/字体/调色板/文本/对齐/省略模式/
 *               图标/背景色）。
 * @param view   发起绘制的视图（提供模型数据与角色取数）。
 * @param row    行号。
 * @param col    列号。
 */
static void VXItemDelegate_defaultPaint(XItemDelegate* self, XPainter* painter,
                                        XStyleOptionViewItem* option,
                                        XAbstractItemView* view, int row,
                                        int col)
{
    XRect rect;
    XRect displayRect = { 0, 0, 0, 0 };   /**< 显示矩形（文本绘制区；无文本=无效）。 */
    uint32_t state;
    uint32_t bg = 0;
    uint32_t ink = 0;
    const char* text;
    int contentX;   /* 装饰/文本起笔（= rect.x 起步；勾选段按勾选矩形右缘
                     * 推进——Qt doLayout 的 check → decoration → display
                     * 非叠布局）。 */
    bool saved = false;
    (void)self;
    (void)view;
    (void)row;
    (void)col;
    if (!painter || !option) return;
    rect = option->m_base.m_rect;
    if (rect.width <= 0 || rect.height <= 0) return;
    state = option->m_base.m_state;
    contentX = rect.x;
    /* Qt 6.8 的**整体包裹**（对标 `painter->save(); if (d->clipPainting)
     * painter->setClipRect(opt.rect);` … `painter->restore();`，
     * qitemdelegate.cpp:376-378/435）：save/restore 覆盖**字体、画笔、
     * 裁剪与变换** ⇒ 本槽用 option 字体画完文本后由 restore 复原调用方
     * 的字体（**不做** `XPainter_setFont(painter, NULL)`——那会复位成
     * 默认字体而非调用方原字体，Qt 的 save/restore 语义不含此副作用）。
     * 缺省实现自持这一层，避免状态泄漏给后续格/网格线（paint_base 对
     * 「派生类覆写 Paint」的那条路径另有一层同款裁剪）。
     * [局部刷新 2026-11-29] 裁剪算子取 **IntersectClip** 而非
     * ReplaceClip：Qt 侧 `setClipRect` 虽按 Replace 记入 painter 状态，
     * 但有效裁剪恒为「状态裁剪 ∩ 系统裁剪」——系统裁剪由绘制引擎按
     * 控件更新区先设（qwidget 的 backingstore 裁剪），控件无法用
     * ReplaceClip 越过它。本库的等价「系统裁剪」只在 paintTree 里经
     * XPainter_setSurfaceClipRect 建立；直接派发 paintEvent 的路径
     * （离屏 grab / 局部重绘单测）没有这层兜底 ⇒ 委托一次 ReplaceClip
     * 就把调用方（视图）刚设的脏区裁剪整体换掉，条目内容落墨逃出脏区
     * （XTreeWidget/XTableView 的 partialPaint 锁实测：脏区外整行
     * 高亮像素）。IntersectClip 在「调用方无裁剪」时按引擎口径退化为
     * Replace（XPainter_setClipRect 的等价分支，XItemDelegatePaintAlignTest
     * 的 clipAtEntryRect == opt.rect 仍成立），有裁剪时把条目绘制收在
     * 「调用方裁剪 ∩ opt.rect」内 —— 与 Qt 的有效裁剪语义逐位一致。 */
    saved = XPainter_save(painter);
#if XPAINTER_CLIP_ON
    if (saved && self && self->m_clipPainting)
        XPainter_setClipRect(painter, &rect,
                             XPainterClipOperation_IntersectClip);
#endif /* XPAINTER_CLIP_ON */

    /* ① 背景/选中态（对标 Qt drawBackground，qitemdelegate.cpp:428）。 */
    if (option->m_backgroundColor)
        bg = option->m_backgroundColor;
    else if (state & XStyleState_Selected) {
        XColor c = XPalette_color(&option->m_base.m_palette,
                                  XPaletteColorGroup_Current,
                                  XPaletteColorRole_Highlight);
        bg = XColor_rgba(&c);
    }
    if (bg) XPainter_fillRect(painter, &rect, bg);

    /* ①½ 勾选框（[2026-11-28 drawCheck 接线] 对标 Qt drawCheck，
     *    qitemdelegate.cpp:730-767）：**features 带 HasCheckIndicator 才
     *    画**（Qt 的 `vopt->features & HasCheckIndicator` 闸，m_checkState
     *    单独存在不画）；矩形经样式子元素 SE_ItemViewItemCheckIndicator，
     *    绘制原语 PE_IndicatorItemViewItemCheck；state 按 m_checkState
     *    （0/1/2 → Off/NoChange/On，值域同 XItemCheckState）映射并**清
     *    HasFocus**（Qt `opt.state &= ~QStyle::State_HasFocus`——勾选框
     *    不吃焦点态）。选项按基类子对象拷贝（Qt `QStyleOptionViewItem
     *    opt(option)` 的基类子集），m_type 记本原语（X 侧「本次绘制针对
     *    哪个元素」约定，同 XCommonStyle.c:4162 的 CE_ItemViewItem 勾选
     *    分支）。矩形无效不画（Qt `!rect.isValid()` 早退）。样式取
     *    视图控件样式、空则全局默认（Qt `widget ? widget->style() :
     *    QApplication::style()`，qitemdelegate.cpp:760-761）。 */
#if XSTYLE_ON
    if (option->m_features & XStyleOptionViewItemFeature_HasCheckIndicator)
    {
        XStyle* style = view ? XWidget_style((const XWidget*)view) : NULL;
        if (!style) style = XStyle_defaultStyle();
        if (style)
        {
            XRect checkRect = XStyle_subElementRect_base(
                style, XStyleSE_ItemViewItemCheckIndicator,
                &option->m_base, (const XWidget*)view);
            if (checkRect.width > 0 && checkRect.height > 0)
            {
                /* [gate1 2026-12-11 ASan unknown-crash 根修] 禁止基类切片：
                 * 旧实现 `XStyleOption check = option->m_base;` 只拷 872 B
                 * 基类，但 m_optionType 仍写着 ViewItem（952 B）⇒ 下游
                 * XStyleSheetStyle_drawPrimitive → XStyleOption_copyAny 按
                 * 类型整份读 952 B，越过栈对象（ASan: READ 952 @
                 * XStyleOption.c:522，栈帧变量 check 仅 872 B）。
                 * 按 XStyleOption.h「避免基类切片」的唯一正确入口：
                 * 先整份拷进 XStyleOptionAny（联合体容量覆盖 ViewItem），
                 * 再以基类视图改绘制字段——m_optionType 与实存对象一致，
                 * 下游按类型整份读取不再越界。 */
                XStyleOptionAny checkAny;
                XStyleOption* check = &checkAny.m_base;
                XStyleOption_copyAny(&checkAny, (const XStyleOption*)option);
                check->m_type = XStylePE_IndicatorItemViewItemCheck;
                check->m_rect = checkRect;
                check->m_state &= ~(uint32_t)XStyleState_HasFocus;
                if (option->m_checkState == 2)
                    check->m_state |= XStyleState_On;
                else if (option->m_checkState == 1)
                    check->m_state |= XStyleState_NoChange;
                else
                    check->m_state |= XStyleState_Off;
                XStyle_drawPrimitive_base(
                    style, XStylePE_IndicatorItemViewItemCheck, check,
                    painter, (const XWidget*)view);
                /* 布局推进（Qt doLayout 的 checkRect → decoration →
                 * display 链，qitemdelegate.cpp:807-840）：勾选框画完后
                 * 把装饰/文本起笔推到勾选矩形右缘 + 间隙——缺省槽此前
                 * 装饰/文本仍从 rect.x 起笔，带勾选格会与勾选框叠画
                 * （[delegate-gate 2026-11-28] 起该槽被四视图逐格消费，
                 * 勾选格成为常态路径，必须与 Qt 同序不叠）。 */
                contentX = checkRect.x + checkRect.width + XIID_DECO_GAP;
            }
        }
    }
#endif /* XSTYLE_ON */

    /* ② 装饰（图标）（对标 Qt drawDecoration，qitemdelegate.cpp:430）。
     *    尺寸与间隙取共用常量（XIID_DECO_FALLBACK / XIID_DECO_GAP）——
     *    缺省 sizeHint 的装饰矩形与本处**同源同参**（绘制与测宽一致）。
     *    起笔 = contentX + 2（无勾选时 contentX == rect.x ⇒ 与既有像素
     *    逐位一致；带勾选时接在勾选矩形之后，不叠画）。
     *    [iconSize(0,0) 2026-11-29] 盒尺寸按 Qt 的 QSize 有效性语义解析：
     *    任一轴 **负** = 未设置（整组回落 PM 兜底 16）；任一轴 **零** =
     *    显式空盒（有效但不可见）⇒ `QIcon::pixmap(QSize(0,0))` 返回空
     *    pixmap、drawDecoration 不落墨。改前按 `> 0` 判 ⇒ (0,0) 被当成
     *    「未给尺寸」回落 16×16，setIconSize(0,0) 成了死开关
     *    （XTableView.iconSizeScalesDefaultDecoration 步骤③ 实测：图标
     *    仍按兜底盒绘制）。 */
    if (option->m_icon && !XIcon_isNull(option->m_icon)) {
        XSize deco = option->m_decorationSize;
        int dw;
        int dh;
        if (deco.width < 0 || deco.height < 0) {
            dw = XIID_DECO_FALLBACK;
            dh = XIID_DECO_FALLBACK;
        } else {
            dw = deco.width;
            dh = deco.height;
        }
        if (dw > 0 && dh > 0) {
            XPixmap pixmap;
            XPixmap_init(&pixmap);
            XIcon_pixmap(option->m_icon, dw, dh,
                         (state & XStyleState_Enabled) ? XIconMode_Normal
                                                       : XIconMode_Disabled,
                         XIconState_Off, &pixmap);
            XPainter_drawPixmap(painter, &pixmap, contentX + 2,
                                rect.y + (rect.height - dh) / 2);
            XClassDeinit((XClass*)&pixmap);
            contentX += dw + XIID_DECO_GAP;
        }
    }
    /* ②½ 装饰回落通道（[delegate-gate 2026-11-28] 打开缺省委托 paint 消费
     *    闸的配套取数）：option.m_icon 未携带时，按 Qt QItemDelegate::paint
     *    的取数模式**委托自持**向模型/视图的 DecorationRole 通道取装饰
     *    （Qt `d->rect(option, index, Qt::DecorationRole)`，
     *    qitemdelegate.cpp:382→:430；视图只下发 option，图标由委托取）。
     *    本库裸视图（XTableView/XListView）的装饰通道是
     *    XAbstractItemView_itemDecoration（借用 XImage*，
     *    XAbstractItemView.c:1980）与 m_icon（XIcon*）无桥接承载 ⇒ 缺省
     *    Paint 经 view/row/col 直取并按 Qt QIcon::pixmap 的「等比装入盒」
     *    语义画（盒 = m_decorationSize = initViewItemOption 的
     *    iconSize / PM_SmallIconSize 口径，无值回落 XIID_DECO_FALLBACK）。
     *    XTableWidget 的条目图标本就是 XIcon*（XTableWidgetItem_icon），
     *    由调用方经 option.m_icon 下发，不走本回落。row/col 负值与越界由
     *    itemDecoration 的 role 表界检兜住（返回 NULL，零开销）。 */
    if ((!option->m_icon || XIcon_isNull(option->m_icon)) && view) {
        const XImage* deco =
            (const XImage*)XAbstractItemView_itemDecoration(view, row, col);
        if (deco) {
            int iw = XImage_width(deco);
            int ih = XImage_height(deco);
            XSize box = option->m_decorationSize;
            int bw;
            int bh;
            /* [iconSize(0,0) 2026-11-29] 与上方 m_icon 分支同口径：负轴 =
             * 未设置（回落兜底盒），零轴 = 显式空盒（不绘制；下方
             * `bw > 0 && bh > 0` 门直接跳过）。 */
            if (box.width < 0 || box.height < 0) {
                bw = XIID_DECO_FALLBACK;
                bh = XIID_DECO_FALLBACK;
            } else {
                bw = box.width;
                bh = box.height;
            }
            if (iw > 0 && ih > 0 && bw > 0 && bh > 0) {
                int destX;
                int destY;
                if (bw > rect.width) bw = rect.width;
                if (bh > rect.height) bh = rect.height;
                if (bw > 0 && bh > 0) {
                    /* 等比装入盒（QIcon::pixmap 保纵横比、多余方向留空）。 */
                    if (iw * bh > ih * bw) {
                        destX = bw;
                        destY = (int)((int64_t)ih * bw / iw);
                    } else {
                        destY = bh;
                        destX = (int)((int64_t)iw * bh / ih);
                    }
                    if (destX < 1) destX = 1;
                    if (destY < 1) destY = 1;
                    {
                        XRect target;
                        XRect source;
                        XRect_init(&target, contentX + 2,
                                   rect.y + (rect.height - destY) / 2,
                                   destX, destY);
                        XRect_init(&source, 0, 0, iw, ih);
                        if (destX == iw && destY == ih)
                            XPainter_drawImage(painter, deco, target.x,
                                               target.y);
                        else
                            XPainter_drawImageRect(painter, &target, deco,
                                                   &source);
                    }
                    contentX += bw + XIID_DECO_GAP;
                }
            }
        }
    }

    /* ③ 文本（对标 Qt drawDisplay，qitemdelegate.cpp:431）。[Qt 对齐
     * 2026-11-18] 文本绘制/省略/换行收敛到 XItemDelegate_drawText：单行
     * 沿用原「elide + drawTextRect」像素口径；option 带 WrapText 特征位
     * （QAbstractItemView::initViewItemOption 的 wrapItemText 分支，
     * qabstractitemview.cpp:3926-3927；XTableView setWordWrap 置位）时由
     * XTextLayout 按条目宽换行逐行落墨。 */
    text = option->m_text ? option->m_text : option->m_base.m_text;
    if (text && text[0]) {
        XColor tc;
        if (state & XStyleState_Selected)
            tc = XPalette_color(&option->m_base.m_palette,
                                XPaletteColorGroup_Current,
                                XPaletteColorRole_HighlightedText);
        else
            tc = XPalette_color(&option->m_base.m_palette,
                                XPaletteColorGroup_Current,
                                XPaletteColorRole_WindowText);
        ink = XColor_rgba(&tc);
        /* [Qt 对齐 2026-11-18] 换行路径左右内边距都扣（与
         * XItemDelegate_textHeight 的可用宽同源）；单行路径保持历史
         * 起笔位置（contentX，不额外加左内边距，像素零漂移）。
         * [L4717 2026-12-01] 换行内缩改按 Qt textMargin 算式（每侧
         * PM_FocusFrameHMargin+1，缺省 3px ⇒ 可用宽 rect−6，
         * qitemdelegate.cpp:619-620）；XItemDelegate_drawText 内部的
         * availW 右内缩与本起笔同源同参（xiid_wrapHMargin 单源）。 */
        if (option->m_features & XStyleOptionViewItemFeature_WrapText) {
            int wrapInset = xiid_wrapHMargin();
            XItemDelegate_drawText(painter, option, ink,
                                   contentX + wrapInset, option->m_font);
            /* 显示矩形（[2026-11-28 drawFocus 接线]）＝文本实际绘制区，
             * 与 XItemDelegate_drawText 两个分支的几何**同源同参**（单行
             * availW = 右缘 − 起笔 − 右内边距；换行左右各扣一个内缩），
             * 不新写第二套布局；无文本保持全零无效矩形（Qt displayRect
             * 在无 DisplayRole 时为空 QRect 的同款语义）。 */
            displayRect.x = contentX + wrapInset;
            displayRect.width = rect.x + rect.width - displayRect.x -
                                wrapInset;
        } else {
            XItemDelegate_drawText(painter, option, ink, contentX,
                                   option->m_font);
            displayRect.x = contentX;
            displayRect.width = rect.x + rect.width - contentX -
                                XITEMDELEGATE_TEXT_HMARGIN;
        }
        displayRect.y = rect.y;
        displayRect.height = rect.height;
        /* 字体**不**在此复位：整体 save/restore 收口（Qt 的
         * `painter->restore()`，qitemdelegate.cpp:435）会把调用方的字体
         * 原样复原；`XPainter_setFont(painter, NULL)` 复位的是**默认**
         * 字体（XPainter.c 的 NULL 分支），会吃掉调用方字体。 */
    }
    /* ④ 焦点框（[2026-11-28 drawFocus 接线] 对标 Qt drawFocus，
     *    qitemdelegate.cpp:703-722）：state 带 HasFocus 且显示矩形有效
     *    才画（Qt `(option.state & State_HasFocus) == 0 || !rect.isValid()
     *    早退`）。选项构造对标 `o.QStyleOption::operator=(option)`——Qt
     *    只拷 state/direction/rect/fontMetrics/palette/styleObject 六字段
     *    （qstyleoption.cpp:191-200，**不**拷 optionType/type，故派生结构
     *    的 SO_FocusRect 标记得以保留），此处逐字段同拷（省整结构 952
     *    字节拷贝，逐格热路径）；m_optionType 已由
     *    XStyleOptionFocusRect_init 置 SO_FocusRect（样式层
     *    xcs_focusRectColor 据**此**读 m_backgroundColor，XCommonStyle.c:
     *    642-646），rect = displayRect（QItemDelegate 语义：框在文本区，
     *    非 QCommonStyle CE_ItemViewItem 的整格口径），state |=
     *    KeyboardFocusChange|Item，backgroundColor = Highlight(选中)/
     *    Window（色组 Enabled→Active/Disabled，同 XCommonStyle.c:4214-
     *    4222 的 CE_ItemViewItem 焦点分支，qcommonstyle.cpp:216-227）。 */
#if XSTYLE_ON
    if ((state & XStyleState_HasFocus) && displayRect.width > 0 &&
        displayRect.height > 0)
    {
        XStyle* style = view ? XWidget_style((const XWidget*)view) : NULL;
        if (!style) style = XStyle_defaultStyle();
        if (style)
        {
            XStyleOptionFocusRect foc;
            XStyleOptionFocusRect_init(&foc, XStylePE_FrameFocusRect);
            foc.m_base.m_state = option->m_base.m_state;
            foc.m_base.m_direction = option->m_base.m_direction;
            foc.m_base.m_fontMetrics = option->m_base.m_fontMetrics;
            foc.m_base.m_palette = option->m_base.m_palette;
            foc.m_base.m_styleObject = option->m_base.m_styleObject;
            foc.m_base.m_rect = displayRect;
            foc.m_base.m_state |= XStyleState_KeyboardFocusChange |
                                  XStyleState_Item;
            {
                XPaletteColorGroup cg =
                    (state & XStyleState_Enabled)
                        ? XPaletteColorGroup_Active
                        : XPaletteColorGroup_Disabled;
                XColor bgc = XPalette_color(
                    &option->m_base.m_palette, cg,
                    (state & XStyleState_Selected)
                        ? XPaletteColorRole_Highlight
                        : XPaletteColorRole_Window);
                foc.m_backgroundColor = XColor_rgba(&bgc);
            }
            XStyle_drawPrimitive_base(style, XStylePE_FrameFocusRect,
                                      &foc.m_base, painter,
                                      (const XWidget*)view);
        }
    }
#endif /* XSTYLE_ON */
    /* 状态作用域收口（Qt 的 `painter->restore()`，qitemdelegate.cpp:435）：
     * 字体/画笔/裁剪/变换一并复原。 */
    if (saved) XPainter_restore(painter);
}

/**
 * @brief 缺省 SizeHint 虚槽（对标 Qt 6.8 QItemDelegate::sizeHint）。
 *
 *        **Qt 6.8 原文**（qitemdelegate.cpp:448-462）：
 *        ```cpp
 *        QSize QItemDelegate::sizeHint(const QStyleOptionViewItem &option,
 *                                      const QModelIndex &index) const
 *        {
 *            Q_D(const QItemDelegate);
 *            QVariant value = index.data(Qt::SizeHintRole);
 *            if (value.isValid())
 *                return qvariant_cast<QSize>(value);
 *            QRect decorationRect = rect(option, index, Qt::DecorationRole);
 *            QRect checkRect = rect(option, index, Qt::CheckStateRole);
 *            QRect displayRect = d->displayRect(index, option, decorationRect, checkRect);
 *            doLayout(option, &checkRect, &decorationRect, &displayRect, true);
 *            return (decorationRect|displayRect|checkRect).size();
 *        }
 *        ```
 *        即「① **SizeHintRole 优先** → ② 否则按装饰/勾选/显示三个矩形布局
 *        后返回**并集尺寸**，**不是 0×0 哨兵**。
 *        **本机 Qt 6.8.0 offscreen 探针实测**（QStandardItemModel +
 *        QItemDelegate/QStyledItemDelegate 对 DisplayRole 文本取 sizeHint）：
 *        样式 fusion、`PM_FocusFrameHMargin=2`（⇒ Qt 的 textMargin=3）、
 *        `QFontMetrics::height()=17`（ascent 14 + descent 3）、
 *        `horizontalAdvance("Hello")=29`；Qt 内部 QTextLayout 的行高/自然宽
 *        为 18/30 ⇒ `QItemDelegate::sizeHint("Hello")` = 30 + 4×textMargin
 *        = **42×18**、缺省视图委托 `QStyledItemDelegate::sizeHint("Hello")`
 *        = 30 + 2×textMargin = **36×18**、带 `SizeHintRole(123,45)` 直接
 *        返回 **123×45**、带 16×16 图标 = **64×18** ⇒ 缺省槽必须返**非零**。
 *
 *        **本实现的映射**（保留框架子集，差异逐条写明）：
 *        ① **SizeHintRole**〔2026-11-24 V1 已接线〕：委托经**视图的模型**
 *           读 role 13（`XAbstractItemModel_dataRole(view->m_model, row, col,
 *           XItemDataRole_SizeHintRole)`），值按文本 "宽x高" 解析
 *           （本库模型 role 通道只承载 XString，见 xiid_parseSizeHintText），
 *           解析成功即**直接返回该尺寸**——对齐 Qt 的「模型声明尺寸直接
 *           返回」。此前该分支不可达（视图 role 表只承载 CheckState/
 *           TextAlignment/Font/Decoration 四槽；模型 role 13 无尺寸承载），
 *           故旧注记「框架级缺口」已作废。另：XTableWidgetItem 的
 *           SizeHintRole（XTableWidget.c:1107-1129）仍由 XTableWidget 自绘
 *           侧消费（收窄文本可用宽，XTableWidget.c:5742），不经本委托。
 *        ② **布局矩形**（实现说明；复用**缺省 Paint 的绘制几何**——装饰
 *           占位与文本起笔同源同参，不新写第二套布局）：
 *           - 显示矩形 = 文本自然宽 × 字体行高（ascent+descent，与
 *             XTableView/XTreeView 的行高口径同源，见 XTableView.c 的
 *             xtv_measureRowContentHeight）；
 *           - 装饰矩形 = option.m_icon 的实际尺寸（缺省 16×16，与缺省 Paint
 *             同源），占位宽 = 图标宽 + 间隙（与绘制 `contentX += dw + 4`
 *             同值）；
 *           - 勾选矩形：框架的**委托绘制路径不画勾选框**（勾选框由视图侧
 *             自绘承担，见本文件缺省 Paint 的 @note）⇒ 本子集不计勾选占位
 *             （＝XItemDelegate.h 的 sizeHint_base @note ③）。
 *        ③ **边距归属**（与 Qt 的口径差异，必读；＝XItemDelegate.h 的
 *           sizeHint_base @note ②）：Qt 把样式边距
 *           （`PM_FocusFrameHMargin + 1`）算进**委托**的 sizeHint
 *           （QItemDelegate 为 4×textMargin），视图直接采用该尺寸作段宽；
 *           本框架的视图在委托尺寸之外**自己**叠加单元格内边距
 *           （XTableView 的 2×XTV_CONTENT_HMARGIN=8，且
 *           XTV_CONTENT_HMARGIN == XITEMDELEGATE_TEXT_HMARGIN == 4）⇒ 缺省
 *           sizeHint 报**内容尺寸**（不含样式边距），避免与视图内边距重复
 *           计入（否则每列宽 +2×textMargin，框架表格整体横向漂移）。两侧
 *           相加后的段宽口径与 Qt 的 QStyledItemDelegate（视图缺省委托）
 *           同量级：Qt 段宽 = 文本宽 + 2×textMargin，本框架 = 文本宽 + 8。
 *        ④ **无字体可依时返回 0×0**（度量接口不接受空字体——无字体对象时
 *           量的是字体单位而非像素；详见 @return 段；＝XItemDelegate.h 的
 *           sizeHint_base @note ④）。
 *        ⑤ **WrapText 时只给单行字体行高**（＝XItemDelegate.h 的
 *           sizeHint_base @note ⑤）：Qt 的 sizeHint 在 wrapText 下
 *           按 `option.rect.width()` 返**排版总高**（qitemdelegate.cpp:112-136
 *           的 textLayoutBounds + :817-819 的 doLayout 高度调整）；框架缺省
 *           槽只给**单行**字体行高——换行文本的总高由**视图侧**测出
 *           （`XItemDelegate_textHeight`，与绘制同源的 XTextLayout）并与
 *           委托高度取最大（XTableView.c 的 xtv_measureRowContentHeight /
 *           XTreeView.c 的同名函数），故**最终行高与 Qt 一致**，且委托不把
 *           同一行文本再排版一次（不新写第二套布局）。
 *
 * @param self   目标委托（未用；保留签名与虚表一致）。
 * @param option 条目样式选项（矩形/字体/文本/装饰/特性位）。
 * @param view   发起测算的视图（提供模型 DisplayRole 文本与缺省字体；可空）。
 * @param row    行号。
 * @param col    列号。
 * @return 条目尺寸（像素）；宽 = 文本自然宽 + 装饰占位；高 = 字体行高与
 *         装饰高的较大者（无文本无装饰时宽 0、高仍为字体行高——对齐 Qt
 *         「无文本也给字体行高」的 doLayout 口径，qitemdelegate.cpp:817-819
 *         `if (textRect->height() == 0 && (!hasPixmap || !hint))
 *          textRect->setHeight(option.fontMetrics.height());`）。
 *         **无字体可依**（option.m_font 空且无视图）时返回 0×0：度量接口
 *         不接受空字体（无字体对象时量的是字体单位而非像素，量级失真），
 *         此时「无从测尺寸」⇒ 0×0（视图侧 `if (sh.width > content)` 不
 *         干预，沿用既有口径）。
 */
static XSize VXItemDelegate_defaultSizeHint(XItemDelegate* self,
                                            XStyleOptionViewItem* option,
                                            XAbstractItemView* view, int row,
                                            int col)
{
    XSize size = { 0, 0 };
    const char* text;
    const XFont* font;
    XFont viewFont;
    bool hasViewFont = false;
    int textW = 0;
    int lineH = 0;
    int decoW = 0;
    int decoH = 0;

    (void)self;
    if (!option) return size;

    /* ① SizeHintRole 优先（对标 Qt 6.8 `QItemDelegate::sizeHint` 首段，
     *    qitemdelegate.cpp:452-454：`QVariant value = index.data(
     *    Qt::SizeHintRole); if (value.isValid()) return
     *    qvariant_cast<QSize>(value);`）。
     *    本库模型 role 通道承载 XString（XAbstractItemModel_dataRole），
     *    QSize 以文本 **"宽x高"** 编码（如 "123x45"；两侧空白忽略），
     *    解析成功即**直接返回该尺寸**（不再做文本/装饰布局）。
     *    无法解析（含老模型未写 role 13）⇒ 落 ② 布局分支——不让畸形值
     *    冒充尺寸（与 Qt「无效 QVariant 才落布局」同向）。
     *    〔2026-11-24 V1 接线〕此前该分支因「通用通道无 role 13 承载」
     *    不可达；GAP-05 的 m_roleCells 已能读写任意 role ⇒ 本处真消费。 */
    if (view && view->m_model &&
        XAbstractItemModel_hasIndex(view->m_model, row, col)) {
        const XString* roleValue = XAbstractItemModel_dataRole(
            view->m_model, row, col, XItemDataRole_SizeHintRole);
        if (roleValue) {
            const char* roleText = XString_toUtf8(roleValue);
            if (xiid_parseSizeHintText(roleText, &size)) return size;
        }
    }

    /* 字体解析：option.m_font 优先；缺省回落**视图字体**（对标 Qt 的
     *    `initStyleOption` 把 option.font 初始化为视图/应用字体）。
     *    注意：XPainter 的度量接口不接受空字体（无字体对象时度量走
     *    字体单位而非像素，量级完全失真），故必须先解析出可用字体。 */
    font = xiid_optionFont(option, NULL);
    if (!font && view) {
        viewFont = XWidget_font((XWidget*)view);
        hasViewFont = true;
        font = &viewFont;
    }
    if (!font) return size;   /* 无字体 ⇒ 无从测尺寸 ⇒ 0×0（"无意见"）。 */

    /* ② 显示矩形：文本自然宽 × 字体行高（对标 Qt 的 displayRect /
     *    textRectangle：宽 = 文本自然宽，高 = 字体行高）。 */
    text = xiid_itemDisplayText(option, view, row, col);
    lineH = XPainter_textAscent(font) + XPainter_textDescent(font);
    if (text) textW = XPainter_textWidth(font, text);

    /* 装饰矩形（对标 Qt `rect(option, index, Qt::DecorationRole)`）：
     *    option.m_icon 的实际尺寸；未给 m_decorationSize（负轴）时按缺省
     *    Paint 的同一兜底值 16×16；**零轴 = 显式空盒** ⇒ 装饰不占宽高
     *    （与缺省 Paint 的绘制口径同源：QIcon::pixmap(0,0) 为空图，
     *    drawDecoration 不落墨也不推进文本起笔）。 */
    if (option->m_icon && !XIcon_isNull(option->m_icon)) {
        XSize deco = option->m_decorationSize;
        if (deco.width < 0 || deco.height < 0) {
            decoW = XIID_DECO_FALLBACK;
            decoH = XIID_DECO_FALLBACK;
        } else {
            decoW = deco.width;
            decoH = deco.height;
        }
    }

    /* ③ 并集尺寸（对标 Qt 的 `(decorationRect|displayRect|checkRect).size()`
     *    去掉勾选矩形——框架委托绘制路径不画勾选框，见 @note ②）。 */
    size.width = textW + (decoW > 0 ? decoW + XIID_DECO_GAP : 0);
    size.height = lineH;
    if (decoH > size.height) size.height = decoH;
    if (hasViewFont) XClassDeinit((XClass*)&viewFont);
    return size;
}

/* ==================== 类初始化与生命周期 ==================== */

static void VXItemDelegate_deinit(XItemDelegate* self);

/** @brief 析构：委托自身无资源，仅分派父类析构。 */
static void VXItemDelegate_deinit(XItemDelegate* self)
{
    if (!self) return;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

/** @brief 工厂编辑器的事件过滤器（对标 Qt QAbstractItemView 把委托装成
 *         编辑器事件过滤器 + QAbstractItemDelegate::editorEventFilter，
 *         qabstractitemview.cpp:4487 / qabstractitemdelegate.cpp:413-470）。
 *  @details 工厂产出的普通控件没有内嵌 XItemLineEditor 的键处理 ⇒ 此前
 *           Return/Esc/Tab/失焦都不提交也不关闭（终审 medium 发现 F5）。
 *           本过滤器按 Qt 键表转发：Return/Enter/Tab/Backtab ⇒ commitData
 *           + closeEditor(NoHint/EditNext/EditPrevious)；Escape ⇒
 *           closeEditor(RevertModelCache)；FocusOut ⇒ commitData +
 *           closeEditor(NoHint)。键被处理后吞掉（返 true），其余放行。 */
static bool VXItemDelegate_eventFilter(XObject* self, XObject* watched,
                                       XEvent* event)
{
    XItemDelegate* d = (XItemDelegate*)self;
    XWidget* editor = (XWidget*)watched;
    if (!d || !editor || !event) return false;
    switch (XEvent_type(event))
    {
    case XEVENT_TYPE_KEY_PRESS:
    {
        int key = XKeyEvent_key((XKeyEvent*)event);
        if (key == (int)XKey_Return || key == (int)XKey_Enter)
        {
            XItemDelegate_commitData_signal(d, editor);
            XItemDelegate_closeEditor_signal(
                d, editor, XItemDelegateEndEditHint_NoHint);
            XEvent_accept(event);
            return true;
        }
        if (key == (int)XKey_Escape)
        {
            XItemDelegate_closeEditor_signal(
                d, editor, XItemDelegateEndEditHint_RevertModelCache);
            XEvent_accept(event);
            return true;
        }
        if (key == (int)XKey_Tab || key == (int)XKey_Backtab)
        {
            XItemDelegate_commitData_signal(d, editor);
            XItemDelegate_closeEditor_signal(
                d, editor,
                key == (int)XKey_Tab
                    ? XItemDelegateEndEditHint_EditNextItem
                    : XItemDelegateEndEditHint_EditPreviousItem);
            XEvent_accept(event);
            return true;
        }
        break;
    }
    case XEVENT_TYPE_FOCUS_OUT:
        /* 正在关闭/已隐藏的编辑器不再提交（否则 Esc 走 RevertModelCache 关闭
         * 时，hide 触发的失焦会把「放弃」二次提交成「保存」）。 */
        if (XWidget_isHidden(editor)) break;
        XItemDelegate_commitData_signal(d, editor);
        XItemDelegate_closeEditor_signal(d, editor,
                                         XItemDelegateEndEditHint_NoHint);
        break;
    default:
        break;
    }
    return false;
}

XVtable* XItemDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XItemDelegate)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter, VXItemDelegate_eventFilter);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXItemDelegate_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_CreateEditor,
                             VXItemDelegate_defaultCreateEditor);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_DestroyEditor,
                             VXItemDelegate_defaultDestroyEditor);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SetEditorData,
                             VXItemDelegate_defaultSetEditorData);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SetModelData,
                             VXItemDelegate_defaultSetModelData);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_UpdateEditorGeometry,
                             VXItemDelegate_defaultUpdateEditorGeometry);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, VXItemDelegate_defaultPaint);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint,
                             VXItemDelegate_defaultSizeHint);
    return XVTABLE_DEFAULT;
}

void XItemDelegate_init(XItemDelegate* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XItemDelegate);
    /* 对标 Qt QItemDelegatePrivate() : f(nullptr), clipPainting(true)：
     * 裁剪缺省开启、编辑器工厂缺省 NULL（走内嵌行编辑器缺省路径）。 */
    self->m_clipPainting = true;
    self->m_itemEditorFactory = NULL;
}

XItemDelegate* XItemDelegate_create_ex(XMemoryType memory)
{
    XItemDelegate* self =
        (XItemDelegate*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XItemDelegate_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 编辑器生命周期（查表分派；对外唯一入口 _base，
   用户 2026-11-14 定案） ==================== */

XWidget* XItemDelegate_createEditor_base(XItemDelegate* self,
                                         XAbstractItemView* view,
                                         int row, int col)
{
    XItemDelegate_CreateEditorFunc fn;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return NULL;
    fn = (XItemDelegate_CreateEditorFunc)XVtableGetFunc(
        XClassGetVtable(self), EXItemDelegate_CreateEditor, void*);
    if (!fn) return NULL;
    return fn(self, view, row, col);
}

void XItemDelegate_destroyEditor_base(XItemDelegate* self, XWidget* editor)
{
    XItemDelegate_DestroyEditorFunc fn;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return;
    fn = (XItemDelegate_DestroyEditorFunc)XVtableGetFunc(
        XClassGetVtable(self), EXItemDelegate_DestroyEditor, void*);
    if (!fn) return;
    fn(self, editor);
}

void XItemDelegate_setEditorData_base(XItemDelegate* self, XWidget* editor,
                                      XAbstractItemView* view, int row,
                                      int col)
{
    XItemDelegate_SetEditorDataFunc fn;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return;
    fn = (XItemDelegate_SetEditorDataFunc)XVtableGetFunc(
        XClassGetVtable(self), EXItemDelegate_SetEditorData, void*);
    if (!fn) return;
    fn(self, editor, view, row, col);
}

void XItemDelegate_setModelData_base(XItemDelegate* self, XWidget* editor,
                                     XAbstractItemView* view, int row,
                                     int col)
{
    XItemDelegate_SetModelDataFunc fn;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return;
    fn = (XItemDelegate_SetModelDataFunc)XVtableGetFunc(
        XClassGetVtable(self), EXItemDelegate_SetModelData, void*);
    if (!fn) return;
    fn(self, editor, view, row, col);
}

void XItemDelegate_updateEditorGeometry_base(XItemDelegate* self,
                                             XWidget* editor,
                                             const XRect* cellRect)
{
    XItemDelegate_UpdateEditorGeometryFunc fn;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return;
    fn = (XItemDelegate_UpdateEditorGeometryFunc)XVtableGetFunc(
        XClassGetVtable(self), EXItemDelegate_UpdateEditorGeometry, void*);
    if (!fn) return;
    fn(self, editor, cellRect);
}

/* ==================== 绘制面（paint/sizeHint；对外唯一入口 _base） ==================== */

bool XItemDelegate_hasClipping(const XItemDelegate* self)
{
    /* 对标 Qt QItemDelegate::hasClipping（qitemdelegate.cpp:325-327）：
     * return d->clipPainting; 缺省 true。 */
    return self ? self->m_clipPainting : false;
}

void XItemDelegate_setClipping(XItemDelegate* self, bool clip)
{
    /* 对标 Qt QItemDelegate::setClipping（qitemdelegate.cpp:331-334）：
     * d->clipPainting = clip; 仅承载开关，不做绘制。 */
    if (!self) return;
    self->m_clipPainting = clip;
}

XItemEditorFactory* XItemDelegate_itemEditorFactory(const XItemDelegate* self)
{
    /* 对标 Qt QItemDelegate::itemEditorFactory（qitemdelegate.cpp:565-568）：
     * return d->f; 未设置返回 NULL（对齐"未设置则走默认工厂"的指针语义）。 */
    return self ? self->m_itemEditorFactory : NULL;
}

void XItemDelegate_setItemEditorFactory(XItemDelegate* self,
                                        XItemEditorFactory* factory)
{
    /* 对标 Qt QItemDelegate::setItemEditorFactory（qitemdelegate.cpp:578-581）：
     * d->f = factory; 仅承载指针（借用），不析构。 */
    if (!self) return;
    self->m_itemEditorFactory = factory;
}

void XItemDelegate_paint_base(XItemDelegate* self, XPainter* painter,
                              XStyleOptionViewItem* option,
                              XAbstractItemView* view, int row, int col)
{
    XItemDelegate_PaintFunc fn;
    bool clipped = false;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return;
    fn = (XItemDelegate_PaintFunc)XVtableGetFunc(XClassGetVtable(self),
                                                 EXItemDelegate_Paint, void*);
    if (!fn) return;
    /* 绘制裁剪（对标 Qt QItemDelegate::paint 的
     * `painter->save(); if (d->clipPainting) painter->setClipRect(opt.rect);`
     * … `painter->restore();`，qitemdelegate.cpp:375-377/434）。只在派生
     * 委托确实覆写 Paint（槽≠缺省实现）时**额外**施加——缺省槽自持
     * save/clip/restore（VXItemDelegate_defaultPaint 内），两层不叠加；
     * 绘制结束必 restore，不把裁剪泄漏给后续格/网格线。
     * 裁剪开关编译期关闭（XPAINTER_CLIP_ON=0）时 setClipRect 与其操作枚举
     * 都不存在 ⇒ 整段守卫掉（该配置下 hasClipping 仍可读写，只是无绘制
     * 消费方，语义即 qt 的 `if (d->clipPainting)` 被编译掉）。
     * [局部刷新 2026-11-29] 与缺省槽同口径取 IntersectClip（Qt 的有效
     * 裁剪 = 状态裁剪 ∩ 系统裁剪；无调用方裁剪时引擎退化为 Replace）：
     * ReplaceClip 会把视图刚设的脏区裁剪换掉 ⇒ 委托落墨逃出脏区。 */
#if XPAINTER_CLIP_ON
    if (painter && option && self->m_clipPainting &&
        fn != VXItemDelegate_defaultPaint) {
        clipped = XPainter_save(painter);
        if (clipped)
            XPainter_setClipRect(painter, &option->m_base.m_rect,
                                 XPainterClipOperation_IntersectClip);
    }
#else
    (void)clipped;
#endif /* XPAINTER_CLIP_ON */
    fn(self, painter, option, view, row, col);
    if (clipped) XPainter_restore(painter);
}

bool XItemDelegate_paintOverridden(const XItemDelegate* self)
{
    /* 精确判定：比对虚表 Paint 槽与缺省实现（非"子类即接管"，避免只覆写
     * 编辑器虚槽的子类被误判为接管绘制）。VXItemDelegate_defaultPaint 为本
     * 翻译单元静态符号，链接期可见。
     * [delegate-gate 2026-11-28] 视图 paintEvent 的**消费闸已拆除**（四
     * 视图缺省路径一律走 XItemDelegate_paint_base，缺省槽也被消费）——
     * 本判定保留为信息性查询（「该委托是自带绘制还是继承缺省槽」），
     * XItemDelegate_paint_base 仍按它决定是否额外施加条目裁剪。 */
    void* slot;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return false;
    slot = XVtableGetFunc(XClassGetVtable(self), EXItemDelegate_Paint, void*);
    return slot != (void*)VXItemDelegate_defaultPaint;
}

XSize XItemDelegate_sizeHint_base(XItemDelegate* self,
                                  XStyleOptionViewItem* option,
                                  XAbstractItemView* view, int row, int col)
{
    XItemDelegate_SizeHintFunc fn;
    XSize zero = { 0, 0 };
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
        return zero;
    fn = (XItemDelegate_SizeHintFunc)XVtableGetFunc(
        XClassGetVtable(self), EXItemDelegate_SizeHint, void*);
    if (!fn) return zero;
    return fn(self, option, view, row, col);
}

/* ==================== 信号 ==================== */

void* XItemDelegate_commitData_signal(XItemDelegate* self, XWidget* editor)
{
    xide_emitEditor(self, (size_t)XItemDelegate_commitData_signal, editor);
    return (void*)(size_t)XItemDelegate_commitData_signal;
}

void* XItemDelegate_closeEditor_signal(XItemDelegate* self, XWidget* editor,
                                       int hint)
{
    xide_emitEditorHint(self, (size_t)XItemDelegate_closeEditor_signal,
                        editor, hint);
    return (void*)(size_t)XItemDelegate_closeEditor_signal;
}

/** @brief 发射两 int 载荷信号（sizeHintChanged 的行/列）。 */
static void xide_emitInt2(XItemDelegate* self, size_t signal, int a, int b)
{
    XVarList* args = XVarList_Create(XVar(int, a), XVar(int, b));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

void* XItemDelegate_sizeHintChanged_signal(XItemDelegate* self, int row,
                                           int col)
{
    /* 真实发射点：缺省 setModelData（见 VXItemDelegate_defaultSetModelData）。 */
    xide_emitInt2(self, (size_t)XItemDelegate_sizeHintChanged_signal, row,
                  col);
    return (void*)(size_t)XItemDelegate_sizeHintChanged_signal;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
