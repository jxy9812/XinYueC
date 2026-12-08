/**
 * @file       XLineEdit.h
 * @brief      XLineEdit 单行文本编辑控件（对标 Qt 6.8 QLineEdit 全部公共 API）。
 * @details    功能范围：
 *             - 编辑引擎：文本/光标/选区/撤销/剪贴板/输入掩码/校验/回显
 *               状态机/IME/命中测试/键盘分派全部迁入私有控制器
 *               XLineControl（对标 Qt 6.8 QLineEdit 持 QWidgetLineControl
 *               的壳-控制器关系），本控件为壳：持有控制器、编排事件与
 *               绘制、维护壳属性并转发控制器信号为公开信号；
 *             - 文本编辑：可打印字符插入、Backspace/Delete、方向/Home/
 *               End 光标移动（按 UTF-8 字符边界，控制器内部以字节偏移
 *               存储）、Ctrl 快捷键族（全选/复制/剪切/粘贴/撤销/重做）；
 *             - 回显模式：Normal / NoEcho / Password / PasswordEchoOnEdit
 *               （数值与 Qt 6.8 QLineEdit::EchoMode 完全一致）；焦点状态
 *               由壳推送控制器（PasswordEchoOnEdit 三态）；
 *             - maxLength 钳位、readOnly 只读、placeholder 占位提示
 *               （空文本时灰显）、alignment 对齐、frame 边框开关；
 *             - 选区：Shift+方向键扩展、setSelection、控制器绘制反色
 *               高亮；
 *             - 撤销/重做：控制器命令差量栈（对标 Qt 按字分组/按删除段
 *               分组）；
 *             - 剪贴板：cut/copy/paste 经控制器（XClipboard，模式
 *               Clipboard）；
 *             - 校验与掩码：validator 函数指针（本控件公开 API 面，经
 *               适配钩子下发控制器）、inputMask 字符串（控制器全套
 *               parse/mask/clear/strip/find 语义）；
 *             - 光标竖线（焦点内常显，与迁移前行为一致；闪烁为控制器
 *               既有能力，壳暂不启用以保持行为不变）；文本超宽时水平
 *               滚动跟随光标（滚动钳位留壳，光标→X 取控制器）；
 *             - 补全器：setCompleter/completer（借用 XCompleter，不拥
 *               有）；安装后把补全器的 widget 关联到本编辑框，键盘输
 *               入路径由控制器 complete() 推进补全状态；
 *             - 输入法：inputMethodEvent 经控制器 processInputMethodEvent
 *               （提交串整串直插语义不变，preedit 组合区为控制器增量）；
 *             - 信号：textChanged(const char*)、textEdited(const char*)、
 *               cursorPositionChanged(int,int)、returnPressed()、
 *               editingFinished()、selectionChanged()、inputRejected()。
 * @note       模块总开关 XLINEEDIT_ON 定义于 XGuiConfig.h；=0 时裁剪
 *             全部公共 API。依赖 XWIDGET_ON、XPALETTE_ON、XPAINTER_ON、
 *             XLINECONTROL_ON（控制器关闭时本控件无法编译）。剪贴板能
 *             力依赖控制器（XCLIPBOARD_ON/XGUIAPPLICATION_ON）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XLINEEDIT_H
#define XLINEEDIT_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XString.h"
#include "XPainter.h"
#include "XAlignment.h"
#include "XAction.h"
#include "XLineControl.h"
#include "XValidator.h"   /* §validator：XValidator 抽象基类（类型化校验入口）。 */
#if XSTYLE_ON
#include "XStyleOption.h"
#endif /* XSTYLE_ON */
#if XMENU_ON
#include "XMenu.h"
#endif /* XMENU_ON */

#if XWIDGET_ON && XLINEEDIT_ON && !XLINECONTROL_ON
#error "XLineEdit 需要私有控制器 XLineControl（XGuiConfig.h: XLINECONTROL_ON）"
#endif

/** @brief XCompleter 前向声明（补全器见 XCompleter.h；借用，不拥有）。 */
typedef struct XCompleter XCompleter;

#if XWIDGET_ON && XLINEEDIT_ON

/**
 * @brief      内置 action 位置（对标 QLineEdit::ActionPosition，数值一致）。
 */
typedef enum XLineEditActionPosition
{
    XLineEditActionPosition_Leading = 0,   /**< 文本起始侧（左侧）。 */
    XLineEditActionPosition_Trailing = 1   /**< 文本末尾侧（右侧）。 */
} XLineEditActionPosition;

/** @brief 内置 action 最大数量（超出忽略）。 */
#ifndef XLINEEDIT_MAX_ACTIONS
#define XLINEEDIT_MAX_ACTIONS 8
#endif

/**
 * @brief      回显模式（对标 QLineEdit::EchoMode，数值完全一致）。
 * @details    Normal 正常回显；NoEcho 完全不显示；Password 全部显示
 *             '*'；PasswordEchoOnEdit 在编辑（获得焦点）时正常回显、
 *             失焦后按 Password 显示。状态位存于控制器，由壳在焦点
 *             变化时推送（updatePasswordEchoEditing）。
 */
typedef enum XLineEditEchoMode
{
    XLineEditEchoMode_Normal = 0,           /**< 正常回显。 */
    XLineEditEchoMode_NoEcho = 1,           /**< 不回显（空显示）。 */
    XLineEditEchoMode_Password = 2,         /**< 密码回显（全部 '*'）。 */
    XLineEditEchoMode_PasswordEchoOnEdit = 3 /**< 编辑中回显、失焦后密码回显。 */
} XLineEditEchoMode;

/**
 * @brief      光标移动风格（对标 Qt::CursorMoveStyle，数值一致）。
 * @details    LogicalMoveStyle 按文本逻辑顺序移动；VisualMoveStyle 按
 *             视觉方向移动。单行 LTR 布局下两风格行为一致（控制器
 *             语义）。
 */
typedef enum XLineEditCursorMoveStyle
{
    XLineEditCursorMoveStyle_LogicalMoveStyle = 0, /**< 逻辑移动风格。 */
    XLineEditCursorMoveStyle_VisualMoveStyle = 1   /**< 视觉移动风格。 */
} XLineEditCursorMoveStyle;

/**
 * @brief      校验结果状态（对标 QValidator::State，数值一致）。
 */
typedef enum XLineEditValidatorState
{
    XLineEditValidatorState_Invalid = 0,       /**< 无效：输入被拒绝。 */
    XLineEditValidatorState_Intermediate = 1,  /**< 中间态：编辑期间允许。 */
    XLineEditValidatorState_Acceptable = 2     /**< 可接受。 */
} XLineEditValidatorState;

/**
 * @brief      文本校验回调（对标 QValidator::validate 的 C 适配）。
 * @param      self 被校验的编辑框对象（借用）。
 * @param      text 待校验的完整文本（UTF-8，借用，NUL 结尾）。
 * @param      userData setValidator 时传入的上下文（借用）。
 * @return     校验结果状态；返回 Invalid 的编辑被拒绝并发射 inputRejected。
 */
typedef struct XLineEdit XLineEdit;
typedef XLineEditValidatorState (*XLineEditValidatorFunc)(
    XLineEdit* self, const char* text, void* userData);

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XLineEdit)
XCLASS_DEFINE_EXTEND_END(XLineEdit, XWidget)

/**
 * @brief      XLineEdit 单行编辑控件对象；m_class 必须是第一个成员。
 * @details    壳-控制器分工（对标 Qt QLineEdit → QWidgetLineControl）：
 *             编辑逻辑（文本缓冲、光标/选区、撤销栈、回显状态机、输入
 *             掩码、校验、IME、剪贴板、命中测试、键盘分派、补全联动与
 *             绘制数据）全部由 m_control 指向的 XLineControl 持有；壳仅
 *             保留：
 *             - m_control：编辑控制器（拥有；init 创建，deinit 销毁）；
 *             - m_placeholder：占位提示文本（固定缓冲，空文本时绘制）；
 *             - m_viewOffset：水平滚动偏移（像素；滚动钳位留壳，光标
 *               →X 由控制器提供）；
 *             - m_frame/m_alignment/m_textMargins：面板与文本区属性；
 *             - m_finishedPending：自上次 editingFinished 后用户是否编
 *               辑过（壳失焦门禁，对标 Qt d->edited）；
 *             - m_clearButtonEnabled/m_clearButtonRect：清除按钮本体；
 *             - m_tripleClickTimer/m_tripleClick：三击全选窗口定时器与
 *               双击坐标快照（双击后窗口期内同一位置再次按下时全选全文；
 *               对标 QLineEditPrivate::tripleClick/tripleClickTimer）；
 *             - m_validator/m_validatorUserData：校验回调公开 API 面
 *               （经适配钩子下发控制器，回调 self 恒为壳指针）；
 *             - m_actions/m_actionPositions/m_actionCount：内置 action
 *               槽（对标 QLineEditPrivate side widget 体系）。
 *             调用者不得手工修改字段；一律走公开 API。
 */
typedef struct XLineEdit
{
    XWidget m_class;                 /**< 基类成员；必须是第一个，由 XClass 管理，
                                          禁止手工修改。 */
    XLineControl* m_control;         /**< 编辑控制器（拥有；对标 Qt d->control）。 */
    XString* m_placeholder;         /**< 占位提示（对象拥有）。 */
    int     m_viewOffset;            /**< 水平滚动偏移（像素，滚动钳位留壳）。 */
    bool    m_frame;                 /**< 是否绘制边框。 */
    int     m_alignment;             /**< 文本对齐（XAlignment 组合）。 */
    XMargins m_textMargins;          /**< 文本边距（像素）。 */
    bool    m_finishedPending;       /**< 自上次 editingFinished 后用户是否编辑过
                                          （对标 Qt QLineEditPrivate::edited；程序化
                                          setText 同 Qt 置位，见 setText 注释）。 */
    bool    m_finishOnFocusOut;      /**< 失焦必发 editingFinished（对标 Qt 视图
                                          delegate 编辑器语义：QAbstractItemDelegate
                                          eventFilter 在 editor FocusOut 时无条件
                                          commitData+closeEditor，不问有无编辑）；
                                          缺省 false=Qt 裸 QLineEdit 语义（未编辑
                                          失焦不发）。表格/列表 cellWidget 编辑器
                                          场景由宿主开启。 */
    bool    m_clearButtonEnabled;    /**< 清除按钮开关（点击清空文本）。 */
    XRect   m_clearButtonRect;       /**< 清除按钮命中矩形（绘制时记录）。 */
    XLineEditValidatorFunc m_validator;  /**< 校验回调（借用；NULL=无）。 */
    void*   m_validatorUserData;     /**< 校验回调上下文（借用）。 */
    XAction* m_actions[XLINEEDIT_MAX_ACTIONS]; /**< 内置 action 槽（借用指针）。 */
    uint8_t  m_actionPositions[XLINEEDIT_MAX_ACTIONS]; /**< 各 action 位置。 */
    uint8_t  m_actionCount;          /**< 已注册 action 数。 */
    XTimerId m_tripleClickTimer;     /**< 三击全选窗口定时器（XTIMER_INVALID_ID
                                          =未启动；对标 QLineEditPrivate::
                                          tripleClickTimer）。 */
    XPoint  m_tripleClick;           /**< 双击坐标快照（对标 QLineEditPrivate::
                                          tripleClick）。 */
    XTimerId m_dndTimerId;           /**< 拖出启动定时器（XTIMER_INVALID_ID=未启动；
                                          对标 QLineEditPrivate::dndTimer，
                                          setDragEnabled + 选区内按下时布防）。 */
    XPoint  m_mousePressPos;         /**< 左键按下坐标（拖出距离判定基准，对标
                                          QLineEditPrivate::mousePressPos）。 */
    XValidator* m_validatorObject;   /**< §validator 尾部追加（结构体新增字段
                                          一律尾部追加 + init 显式清零）：
                                          类型化校验器借用指针（NULL=无）。
                                          setValidator_2 落位；与旧函数指针
                                          m_validator 互斥——两入口各清对方，
                                          保证控制器单一事实源。借用，不拥有，
                                          生命周期由调用方覆盖使用期；deinit/
                                          copy/move 同 §B10 口径清零。 */
} XLineEdit;

/* ==================== 生命周期 ==================== */

/**
 * @brief      获取 XLineEdit 虚函数表（首次调用时构建单例虚表）。
 * @details    继承 XWidget 虚表，重载键盘/IME/鼠标/焦点/绘制/变更/
 *             定时器事件槽与 copy/move/deinit。
 * @return     虚函数表单例指针（库内部管理，借用；不得释放）。
 */
XVtable* XLineEdit_class_init(void);
/**
 * @brief      初始化 XLineEdit 单行编辑控件（对标 QLineEdit(parent)
 *             构造）。
 * @details    基类部分由 XWidget_init 清零初始化，壳字段逐一赋初值：
 *             创建私有编辑控制器 XLineControl 与空占位文本；默认绘制
 *             边框、左对齐、StrongFocus、悬停高亮与输入法接入位开启、
 *             清除按钮关闭。目标可为未初始化内存，由本函数完成完整
 *             初始化。
 * @param      self 目标控件指针；指向一段未初始化的 XLineEdit 存储；
 *             传入 NULL 时不执行任何操作。
 * @param      parent 父控件指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     无返回值；控制器分配失败时控件仍完成初始化（编辑功能
 *             不可用，文本 API 按空文本处理）。
 */
void XLineEdit_init(XLineEdit* self, XWidget* parent, XWidgetFlags flags);
/** @brief 创建堆对象便捷宏：以默认内存类型调用 XLineEdit_create_ex。 */
#define XLineEdit_create(parent, flags) XLineEdit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      创建 XLineEdit 堆对象（对标 QLineEdit(parent) 构造）。
 * @param      memory 内存分配器类型（XMemoryType）。
 * @param      parent 父控件指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新建对象指针（默认状态同 XLineEdit_init；调用方以
 *             XClassDelete 释放）；分配失败返回 NULL。
 */
XLineEdit* XLineEdit_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/* ==================== 父类 XWidget API 宏转发（对齐库内 XRadioButton 惯例） ==================== */

#define XLineEdit_setEnabled(self, enabled) XWidget_setEnabled((XWidget*)(self), (enabled))
#define XLineEdit_isEnabled(self) XWidget_isEnabled((const XWidget*)(self))
#define XLineEdit_setVisible(self, visible) XWidget_setVisible((XWidget*)(self), (visible))
#define XLineEdit_isVisible(self) XWidget_isVisible((const XWidget*)(self))
#define XLineEdit_show(self) XWidget_show((XWidget*)(self))
#define XLineEdit_hide(self) XWidget_hide((XWidget*)(self))
#define XLineEdit_raise(self) XWidget_raise((XWidget*)(self))
#define XLineEdit_lower(self) XWidget_lower((XWidget*)(self))
#define XLineEdit_setGeometry(self, x, y, w, h) XWidget_setGeometry((XWidget*)(self), (x), (y), (w), (h))
#define XLineEdit_setGeometryRect(self, rect) XWidget_setGeometryRect((XWidget*)(self), (rect))
#define XLineEdit_x(self) XWidget_x((const XWidget*)(self))
#define XLineEdit_y(self) XWidget_y((const XWidget*)(self))
#define XLineEdit_width(self) XWidget_width((const XWidget*)(self))
#define XLineEdit_height(self) XWidget_height((const XWidget*)(self))
#define XLineEdit_resize(self, w, h) XWidget_resize((XWidget*)(self), (w), (h))
#define XLineEdit_move(self, x, y) XWidget_move((XWidget*)(self), (x), (y))
#define XLineEdit_update(self) XWidget_update((XWidget*)(self))
#define XLineEdit_updateRect(self, rect) XWidget_updateRect((XWidget*)(self), (rect))
#define XLineEdit_setParent(self, parent, flags) XWidget_setParent((XWidget*)(self), (parent), (flags))
#define XLineEdit_parentWidget(self) XWidget_parentWidget((const XWidget*)(self))
#define XLineEdit_setFocus(self) XWidget_setFocus((XWidget*)(self))
#define XLineEdit_clearFocus(self) XWidget_clearFocus((XWidget*)(self))
#define XLineEdit_hasFocus(self) XWidget_hasFocus((const XWidget*)(self))
#define XLineEdit_setFocusPolicy(self, policy) XWidget_setFocusPolicy((XWidget*)(self), (policy))
#define XLineEdit_setAttribute(self, attribute, on) XWidget_setAttribute((XWidget*)(self), (attribute), (on))
#define XLineEdit_testAttribute(self, attribute) XWidget_testAttribute((const XWidget*)(self), (attribute))
#define XLineEdit_setContentsMargins(self, l, t, r, b) XWidget_setContentsMargins((XWidget*)(self), (l), (t), (r), (b))
#define XLineEdit_contentsMargins(self) XWidget_contentsMargins((const XWidget*)(self))
#define XLineEdit_setWindowFlags(self, flags) XWidget_setWindowFlags((XWidget*)(self), (flags))
#define XLineEdit_updateGeometry(self) XWidget_updateGeometry((XWidget*)(self))


/* ==================== 文本（对标 QLineEdit public API） ==================== */

/**
 * @brief      查询文本（对标 QLineEdit::text）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     内部文本的借用指针（UTF-8，NUL 结尾）；self 为 NULL 时
 *             返回空字符串。返回指针不得释放或修改，生命周期同 self
 *             及下一次文本修改前的状态。设置了输入掩码时按控制器
 *             stripString 语义剥离未填占位（对标 Qt）。
 */
const char* XLineEdit_text(const XLineEdit* self);
/**
 * @brief      查询按回显模式处理的显示文本（对标 QLineEdit::displayText）。
 * @details    返回控制器显示文本借用指针：NoEcho 为空串；Password /
 *             PasswordEchoOnEdit（非编辑态）为逐字符 '*'；显示文本随
 *             文本、回显模式、掩码与焦点状态（壳推送）自动刷新。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     显示文本借用指针（UTF-8）；self 为 NULL 时返回空字符串。
 *             返回指针不得释放或修改。
 */
const char* XLineEdit_displayText(const XLineEdit* self);
/**
 * @brief      设置文本（对标 QLineEdit::setText）。
 * @details    光标移到末尾、清除选区；**即使内容相同也照走**——清空
 *             撤销/重做历史、光标置文本末尾（对齐 Qt qlineedit_p.cpp:
 *             273-277 → qwidgetlinecontrol.cpp internalSetText 无条件
 *             `m_history.clear()` + `m_cursor = end`；本机 Qt 6.8 探针：
 *             setText 同文本后 undoAvailable 由 1 变 0、cursor 由 2 变 5），
 *             且不改变 isModified（edited 置 true，失焦会发 editingFinished）。
 * @note       〔2026-11-23 C3〕原「同文本早退」的项目偏差已撤销，恢复 Qt
 *             语义。周期性回填的调用方请自行做同值守卫（HSF 网络页
 *             `net_setTextIfChanged` 即此模式），不要依赖框架特判。
 * @param      self 目标编辑框；可为 NULL。
 * @param      text 新文本（UTF-8）；NULL 时忽略并保持原状态；函数不取得
 *             所有权。
 * @return     无返回值；self 为 NULL 或分配失败时保持原状态。
 */
void XLineEdit_setText(XLineEdit* self, const char* text);
/**
 * @brief      清空文本（对标 QLineEdit::clear）。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_clear(XLineEdit* self);
/**
 * @brief      在光标处插入文本（对标 QLineEdit::insert）。
 * @details    替换当前选区；按 maxLength 与 inputMask 过滤；插入成功
 *             视为用户编辑（置 modified、记录撤销、发射 textChanged
 *             与 textEdited）。与 Qt 一致不设 readOnly 门禁（只读只拦
 *             键盘路径，程序化编辑不受限；qlineedit.cpp insert 无守卫）。
 *             被掩码/长度/校验拒绝时由控制器发射 inputRejected。
 * @param      self 目标编辑框；可为 NULL。
 * @param      utf8 待插入文本（UTF-8）；可为 NULL。
 * @return     无返回值；全部字符被掩码/长度拒绝时不改变文本。
 */
void XLineEdit_insert(XLineEdit* self, const char* utf8);
/** @brief 查询占位提示文本（对标 QLineEdit::placeholderText；借用指针）。 */
const char* XLineEdit_placeholderText(const XLineEdit* self);
/** @brief 设置占位提示文本（对标 QLineEdit::setPlaceholderText；超长截断到 63 字符）。 */
void XLineEdit_setPlaceholderText(XLineEdit* self, const char* placeholder);

/* ==================== 编辑属性（对标 QLineEdit public API） ==================== */

/** @brief 查询只读状态（对标 QLineEdit::isReadOnly）。 */
bool XLineEdit_isReadOnly(const XLineEdit* self);
/** @brief 设置只读（对标 QLineEdit::setReadOnly；true 拒绝编辑键与输入）。 */
void XLineEdit_setReadOnly(XLineEdit* self, bool readOnly);
/** @brief 查询回显模式（对标 QLineEdit::echoMode）。 */
int XLineEdit_echoMode(const XLineEdit* self);
/**
 * @brief      设置回显模式并重绘（对标 QLineEdit::setEchoMode）。
 * @details    仅接受 XLineEditEchoMode 的 4 个合法值。Qt 6.8 语义
 *             （qlineedit.cpp:546-559 壳侧只改输入法提示位 +
 *             qwidgetlinecontrol_p.h:243-256 控制器侧只取消密码回显
 *             定时器、复位 m_passwordEchoEditing 并刷新显示文本）：
 *             **切换回显模式不动光标、不动选区**——本机 Qt 6.8 探针实测
 *             （文本 "abcdef"、光标 2、选区 [1,3) 下切 Password：
 *             光标仍 2、hasSelectedText 仍 1）。同时按 Qt 规则
 *             （qlineedit.cpp:551-556）自标注输入法提示位（按位翻转保留
 *             用户位）：Password/NoEcho 置 XInputMethodHint_HiddenText；
 *             非 Normal 置 XInputMethodHint_NoAutoUppercase|
 *             NoPredictiveText|SensitiveData。
 * @param      self 目标编辑框；可为 NULL。
 * @param      echoMode 目标回显模式（0..3）。
 * @return     无返回值；非法模式或未变化时保持原状态。
 */
void XLineEdit_setEchoMode(XLineEdit* self, int echoMode);
/** @brief 查询最大字符数（对标 QLineEdit::maxLength；默认 32767）。
 * @details Qt 6.8（qlineedit.cpp:347-375）：默认值 32767；setMaxLength(0)
 *          会把现有文本截断为空并禁止后续输入；负值原样保存（QString::
 *          left(负值) 保留整串，见 qwidgetlinecontrol.cpp:731-749）。
 *          实现走控制器单一路径（qwidgetlinecontrol.cpp:370-374
 *          `d->control->maxLength()` 同款）：负值由控制器字段承载，
 *          有掩码时返回掩码槽位数。 */
int XLineEdit_maxLength(const XLineEdit* self);
/**
 * @brief      设置最大字符数（对标 QLineEdit::setMaxLength）。
 * @details    超长现有文本截断并发射 textChanged；不改变 isModified。
 *             Qt 6.8 口径（qlineedit.cpp:376-380 → qwidgetlinecontrol_p.h:
 *             259-265：`m_maxLength = maxLength; setText(m_text);`）：
 *             - 0：现有文本被截断为空串，后续插入整体拒绝并发射
 *               inputRejected（本机 Qt 探针 maxLength=0 后 text 为空）；
 *             - 负值：**原样保存并直通控制器**（本机 Qt 6.8.0 offscreen
 *               探针：setMaxLength(-1)/(-3) 后 maxLength() 回读原值；文本
 *               不被截断——QString::left(n) 对负 n 返回整串，判定式
 *               `size_t(n) >= size_t(size())` 无符号化恒真，qstring.h:
 *               369-373）。控制器 negativeMaxLengthInputPath 已按同口径
 *               实现（负值=整串截断基准 + 插入溢出补发 inputRejected），
 *               壳层不再需要哨兵字段，读/写各走控制器单一路径；
 *             - 有输入掩码时**整次忽略**（qwidgetlinecontrol_p.h:259-261
 *               `if (m_maskData) return;`：不存值也不重设文本；maxLength
 *               由掩码槽位数决定，本机探针 mask '999.999' 下
 *               setMaxLength(3)/(-1) 后 maxLength() 恒为 7）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      maxLength 新上限（0=禁止输入；负值原样保存）。
 * @return     无返回值。
 * @note       有 inputMask 时整个调用被忽略（Qt qwidgetlinecontrol_p.h:
 *             259-265 的 `if (m_maskData) return;`），掩码长度即上限。
 */
void XLineEdit_setMaxLength(XLineEdit* self, int maxLength);
/** @brief 查询文本对齐（对标 QLineEdit::alignment；XAlignment 组合）。
 * @details Qt 默认 AlignLeading|AlignVCenter（qlineedit_p.h:125，本机探针
 *          0x81）；本库同数值（XAlignment_Left|XAlignment_VCenter）。 */
int XLineEdit_alignment(const XLineEdit* self);
/** @brief 设置文本对齐并重绘（对标 QLineEdit::setAlignment）。 */
void XLineEdit_setAlignment(XLineEdit* self, int alignment);
/** @brief 查询边框开关（对标 QLineEdit::hasFrame；默认 true 绘制凹陷边框）。 */
bool XLineEdit_hasFrame(const XLineEdit* self);
/** @brief 设置边框开关并重绘（对标 QLineEdit::setFrame）。 */
void XLineEdit_setFrame(XLineEdit* self, bool on);

#if XSTYLE_ON
/**
 * @brief      填充行编辑样式选项（对标 QLineEdit::initStyleOption）。
 * @details    逐项对齐 Qt 6.8 qlineedit.cpp:73-92：
 *             - 选项类型 = XStylePE_PanelLineEdit（Qt 为
 *               QStyleOptionFrame 的 PE_FrameLineEdit 场景）；
 *             - m_rect = 控件 contentsRect（Qt：option->rect =
 *               contentsRect()，不是整控件矩形）；
 *             - m_state 恒含 XStyleState_Sunken（Qt：
 *               option->state |= State_Sunken），只读时再置
 *               XStyleState_ReadOnly；另按控件实际态置
 *               Enabled/HasFocus/MouseOver；
 *             - m_text = 占位提示文本（Qt 该字段由样式层按需取，行编辑
 *               壳填入 placeholderText 供样式绘制水印）；
 *             - m_palette/字体度量取自控件。
 * @note       绘制路径（paintEvent 的面板分支）当前仍按自身需要填一
 *             份子集（不含 Sunken）——两者字段口径一致，改造绘制路径
 *             属可视回归风险，另行立项；本函数供样式/子类按 Qt 契约取
 *             完整选项。
 * @param      self   编辑框对象；可为 NULL（无操作）。
 * @param      option 输出选项（调用方栈上分配）；NULL 无操作。
 * @return     无返回值。
 */
void XLineEdit_initStyleOption(const XLineEdit* self, XStyleOption* option);
#endif /* XSTYLE_ON */
/**
 * @brief      查询是否启用清除按钮（对标 QLineEdit::isClearButtonEnabled）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     启用返回 true；self 为 NULL 返回 false。
 */
bool XLineEdit_isClearButtonEnabled(const XLineEdit* self);
/**
 * @brief      设置清除按钮开关（对标 QLineEdit::setClearButtonEnabled）。
 * @details    启用后文本非空时在右侧绘制小叉提示，点击清除文本（视为
 *             用户编辑：置 modified、记录撤销）。图标为内置简笔绘制，
 *             完整图标资源为后续扩展。
 * @param      self 目标编辑框；可为 NULL。
 * @param      enable true 启用，false 关闭。
 * @return     无返回值；变化后刷新绘制与尺寸提示。
 */
void XLineEdit_setClearButtonEnabled(XLineEdit* self, bool enable);
/**
 * @brief      设置失焦必发 editingFinished（对标 Qt 视图 delegate 编辑器
 *             的 FocusOut→commitData+closeEditor 语义）。
 * @details    缺省 false：裸 QLineEdit 语义，失焦仅当用户编辑过（textEdited
 *             已发生）才发 editingFinished。开启后失焦一律走
 *             hasAcceptableInput/fixup 门禁再发，宿主（如 XTableWidget
 *             的 cellWidget 编辑器）据此在失焦时无条件确认并收起编辑器。
 * @param      self 目标编辑框；可为 NULL。
 * @param      enable true=失焦必发；false=仅编辑过的失焦才发（缺省）。
 * @return     无返回值。
 */
void XLineEdit_setFinishOnFocusOut(XLineEdit* self, bool enable);
/**
 * @brief      设置文本校验回调（对标 QLineEdit::setValidator 的 C 适配）。
 * @details    校验回调为借用指针，函数不取得所有权；编辑产生的文本若
 *             校验为 Invalid 将被控制器回滚并发射 inputRejected；
 *             hasAcceptableInput 要求校验为 Acceptable。回调的 self
 *             参数恒为本编辑框（壳）指针。
 * @param      self 目标编辑框；可为 NULL。
 * @param      validator 校验回调；可为 NULL 清除校验。
 * @param      userData 回调上下文（借用）；随 validator 一起保存。
 * @return     无返回值。
 */
void XLineEdit_setValidator(XLineEdit* self, XLineEditValidatorFunc validator,
                            void* userData);
/**
 * @brief      查询校验回调（对标 QLineEdit::validator）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     已设置的回调；未设置或 self 为 NULL 返回 NULL。
 */
XLineEditValidatorFunc XLineEdit_validator(const XLineEdit* self);

/**
 * @brief      设置类型化校验器（对标 QLineEdit::setValidator(const
 *             QValidator*) 的 C 适配，§validator 统一消费入口）。
 * @details    与 Qt 的 `const QValidator*` 同义：入参是 XValidator 公共基类
 *             指针，编辑期校验经 XValidator_validate_base 分派、失焦门禁
 *             经 XValidator_fixup_base 分派。校验器为**借用**指针，控件不
 *             取得所有权、不解引用其派生字段；调用方须保证生命周期覆盖
 *             使用期，销毁控件前不要先销毁校验器（或先以 NULL 解绑）。
 *
 *             **为什么是 setValidator_2 而不是复用 setValidator**：本库旧
 *             的 `XLineEdit_setValidator(func, userData)` 是 C 函数指针
 *             回调入口（§B10 既有契约），调用面广；Qt 的 `const QValidator*`
 *             是另一种形参类型。按本仓重载拆分约定（同
 *             `XLineEdit_addAction_2`/`setTextMargins_2`），新的对象型入口
 *             命名 `_2`，旧入口逐字保留、不放宽、不改语义。两个入口互斥：
 *             任一入口落位都会清掉另一入口的接线，保证 XLineControl 只有
 *             一个 validate/fixup 单一事实源（XLineControl.c:2794-2804）。
 *             命名与 XComboBox/XAbstractSpinBox 的 `setValidator_2` 一致。
 * @param      self 目标编辑框；可为 NULL。
 * @param      validator XValidator 借用指针；NULL 清除类型化校验器。
 * @return     无返回值。
 * @see        XLineEdit_validatorObject, XLineEdit_setValidator
 */
void XLineEdit_setValidator_2(XLineEdit* self, XValidator* validator);
/**
 * @brief      查询类型化校验器（借用；未设置为 NULL）。
 * @details    与 XLineEdit_validator（函数指针版）是两读取面，互斥。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     XValidator 借用指针，不得释放；NULL=无类型化校验器。
 */
XValidator* XLineEdit_validatorObject(const XLineEdit* self);
/* sizeHint/minimumSizeHint 是 XWidget 虚函数（对标 QLineEdit::
 * sizeHint/minimumSizeHint 覆写）：业务体在 XLineEdit.c 的 static
 * VXLineEdit_sizeHint/minimumSizeHint 槽内并经 class_init 注册虚表，
 * 对外统一走基类 `*_base` 入口虚分派，本类不再另设无后缀公开函数
 * （《api命名风格》`*_base` 契约）。下列宏是按类型名调用的别名；
 * 实际是 XWidget 虚分派入口。 */
#define XLineEdit_sizeHint_base(self) \
    XWidget_sizeHint_base((const XWidget*)(self))
#define XLineEdit_minimumSizeHint_base(self) \
    XWidget_minimumSizeHint_base((const XWidget*)(self))

/**
 * @brief      在编辑框内部注册一个 action（对标 QLineEdit::addAction）。
 * @details    action 以 16px 图标区绘制在文本区起始/末尾侧（按
 *             iconText 显示文本）；点击该区触发 XAction_trigger。
 *             action 指针为借用（生命周期由调用方管理）；数量超过
 *             XLINEEDIT_MAX_ACTIONS 时忽略。
 * @param      self     编辑框对象；可为 NULL。
 * @param      action   要注册的 action（借用）；NULL 忽略。
 * @param      position 位置（XLineEditActionPosition）。
 * @return     无返回值。
 */
void XLineEdit_addAction(XLineEdit* self, XAction* action, int position);

/**
 * @brief      以图标路径创建并注册一个 action（对标 QLineEdit::
 *             addAction(const QIcon&, ActionPosition) 重载）。
 * @details    内部新建 XAction（图标经 XAction_setIcon 路径承载，Qt 为
 *             QIcon 对象）、注册到指定位置后返回；C 适配下新建的 action
 *             归调用方所有（生命周期由调用方管理；销毁前建议先从编辑框
 *             移除语义上等同——本控件对 action 仅持借用指针）。
 *             命名按本仓重载拆分约定：`(QIcon, ActionPosition)` 重载 =
 *             次入口 `_2`（P1-25，2026-11-13 由 addActionIcon 迁来）。
 * @param      self     编辑框对象；可为 NULL（返回 NULL）。
 * @param      iconPath 图标资源路径（UTF-8）；NULL 等价无图标。
 * @param      position 位置（XLineEditActionPosition）。
 * @return     新建的 action（调用方拥有）；分配失败或参数非法返回 NULL。
 */
XAction* XLineEdit_addAction_2(XLineEdit* self, const char* iconPath,
                               int position);

/**
 * @brief      查询光标竖线矩形（对标 QLineEdit::cursorRect）。
 * @details    返回控件本地坐标中光标竖线（1px 宽、文本行高）的矩形，
 *             与绘制一致（含边框/action 区偏移与水平滚动）；光标→X
 *             由控制器 cursorToX 提供，壳做 contents 偏移换算。
 * @param      self 编辑框对象；可为 NULL。
 * @return     光标矩形；self 为 NULL 时返回零矩形。
 */
XRect XLineEdit_cursorRect(const XLineEdit* self);

/** @brief 查询光标位置（对标 QLineEdit::cursorPosition；字符位置（字符索引，非字节） 0..strlen）。 */
int XLineEdit_cursorPosition(const XLineEdit* self);
/**
 * @brief      设置光标位置（对标 QLineEdit::setCursorPosition）。
 * @details    对齐 UTF-8 字符边界；清除选区（Qt 语义）。位置变化时发射
 *             cursorPositionChanged。越界规则照 Qt 6.8
 *             qwidgetlinecontrol_p.h::setCursorPosition 原文
 *             （`if (pos <= m_text.size()) moveCursor(qMax(0, pos));`）：
 *             **正数超出长度整次忽略（光标留在原位，不钳到末尾）**，
 *             负数按 0。
 * @param      self 目标编辑框；可为 NULL。
 * @param      position 目标字符位置（字符索引）；负数按 0，超出长度
 *             的调用被忽略。
 * @return     无返回值。
 */
void XLineEdit_setCursorPosition(XLineEdit* self, int position);
/**
 * @brief      查询指定像素位置的字符位置（对标 QLineEdit::cursorPositionAt）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @param      pos 编辑框局部坐标；可为 NULL（等价位置 0）。
 * @return     对应光标的 字符位置（字符索引，非字节）（0..strlen）；self 为 NULL 返回 0。
 */
int XLineEdit_cursorPositionAt(const XLineEdit* self, const XPoint* pos);

/* ==================== 光标移动与编辑键（对标 QLineEdit public API） ==================== */

/**
 * @brief      光标向后（右）移动（对标 QLineEdit::cursorForward）。
 * @details    steps 为字符数（默认 1）；负值等价向前移动。
 * @param      self 目标编辑框；可为 NULL。
 * @param      mark true 时保留锚点扩展选区（Shift+方向键语义）；
 *             false 时清除选区。
 * @param      steps 步数；省略按 1。
 * @return     无返回值。
 */
void XLineEdit_cursorForward(XLineEdit* self, bool mark, int steps);
/**
 * @brief      光标向前（左）移动（对标 QLineEdit::cursorBackward）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      mark true 时扩展选区，false 时清除选区。
 * @param      steps 步数；省略按 1；负值等价向后移动。
 * @return     无返回值。
 */
void XLineEdit_cursorBackward(XLineEdit* self, bool mark, int steps);
/**
 * @brief      光标按词向后（右）移动（对标 QLineEdit::cursorWordForward）。
 * @details    词定义为连续的非空白字符（UTF-8 字符边界）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      mark true 时扩展选区，false 时清除选区。
 * @return     无返回值。
 */
void XLineEdit_cursorWordForward(XLineEdit* self, bool mark);
/**
 * @brief      光标按词向前（左）移动（对标 QLineEdit::cursorWordBackward）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      mark true 时扩展选区，false 时清除选区。
 * @return     无返回值。
 */
void XLineEdit_cursorWordBackward(XLineEdit* self, bool mark);
/**
 * @brief      退格删除（对标 QLineEdit::backspace）。
 * @details    有选区时删除选区；否则删除光标前一个 UTF-8 字符。
 *             与 Qt 一致不设 readOnly 门禁（键盘路径由控制器分派守卫；
 *             qlineedit.cpp backspace 直通控制器）。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_backspace(XLineEdit* self);
/**
 * @brief      删除光标处字符（对标 QLineEdit::del）。
 * @details    有选区时删除选区；否则删除光标处一个 UTF-8 字符。
 *             与 Qt 一致不设 readOnly 门禁（同 backspace）。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_del(XLineEdit* self);
/**
 * @brief      光标移到行首（对标 QLineEdit::home）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      mark true 时扩展选区，false 时清除选区。
 * @return     无返回值。
 */
void XLineEdit_home(XLineEdit* self, bool mark);
/**
 * @brief      光标移到行尾（对标 QLineEdit::end）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      mark true 时扩展选区，false 时清除选区。
 * @return     无返回值。
 */
void XLineEdit_end(XLineEdit* self, bool mark);

/* ==================== 修改状态（对标 QLineEdit public API） ==================== */

/**
 * @brief      查询文本是否被用户修改过（对标 QLineEdit::isModified）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     用户编辑过返回 true；self 为 NULL 返回 false。
 */
bool XLineEdit_isModified(const XLineEdit* self);
/**
 * @brief      设置修改状态（对标 QLineEdit::setModified）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      modified 目标状态。
 * @return     无返回值。
 */
void XLineEdit_setModified(XLineEdit* self, bool modified);

/* ==================== 选区（对标 QLineEdit public API） ==================== */

/**
 * @brief      设置选区（对标 QLineEdit::setSelection）。
 * @details    start 为 字符位置（字符索引，非字节）；length 为字符数（可为负，负值
 *             表示向 start 左侧扩展）。选区变化发射 selectionChanged。
 *             start 非法（<0 或超出文本）时告警并忽略整个调用（Qt 语义，
 *             qlineedit.cpp setSelection 的 Q_UNLIKELY 分支），不做钳位。
 * @param      self 目标编辑框；可为 NULL。
 * @param      start 选区起点字符位置；非法（<0 或超出文本长度）时整次
 *             调用被忽略（不钳位）。
 * @param      length 选区长度（字符数）；0 表示清除选区。
 * @return     无返回值。
 */
void XLineEdit_setSelection(XLineEdit* self, int start, int length);
/**
 * @brief      查询是否存在选区（对标 QLineEdit::hasSelectedText）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     存在选区返回 true；self 为 NULL 返回 false。
 */
bool XLineEdit_hasSelectedText(const XLineEdit* self);
/**
 * @brief      查询选中文本（对标 QLineEdit::selectedText）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     新建堆拷贝（UTF-8，NUL 结尾），调用方必须用 XFree_System
 *             释放；无选区或分配失败返回 NULL。
 */
char* XLineEdit_selectedText(const XLineEdit* self);
/**
 * @brief      查询选区起点（对标 QLineEdit::selectionStart）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     起点 字符位置（字符索引，非字节）；无选区或 self 为 NULL 返回 -1。
 */
int XLineEdit_selectionStart(const XLineEdit* self);
/**
 * @brief      查询选区终点（对标 QLineEdit::selectionEnd）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     终点 字符位置（字符索引，非字节）；无选区或 self 为 NULL 返回 -1。
 */
int XLineEdit_selectionEnd(const XLineEdit* self);
/**
 * @brief      查询选区长度（对标 QLineEdit::selectionLength）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     选中字符数；无选区或 self 为 NULL 返回 0。
 */
int XLineEdit_selectionLength(const XLineEdit* self);
/**
 * @brief      清除选区（对标 QLineEdit::deselect）。
 * @details    锚点移到光标处；选区变化发射 selectionChanged。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_deselect(XLineEdit* self);
/**
 * @brief      全选（对标 QLineEdit::selectAll）。
 * @details    选区覆盖整个文本；选区变化发射 selectionChanged。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_selectAll(XLineEdit* self);

/* ==================== 撤销/重做（对标 QLineEdit public API） ==================== */

/**
 * @brief      查询是否可撤销（对标 QLineEdit::isUndoAvailable）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     撤销栈非空返回 true；self 为 NULL 返回 false。
 */
bool XLineEdit_isUndoAvailable(const XLineEdit* self);
/**
 * @brief      查询是否可重做（对标 QLineEdit::isRedoAvailable）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     重做栈非空返回 true；self 为 NULL 返回 false。
 */
bool XLineEdit_isRedoAvailable(const XLineEdit* self);
/**
 * @brief      撤销上一次用户编辑（对标 QLineEdit::undo）。
 * @details    恢复编辑前文本快照（当前文本压入重做栈）；发射
 *             textChanged；不清除选区锚点以外的编辑历史。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值；撤销栈为空时无操作。
 */
void XLineEdit_undo(XLineEdit* self);
/**
 * @brief      重做上一次撤销（对标 QLineEdit::redo）。
 * @details    恢复被撤销的文本（当前文本压入撤销栈）；发射 textChanged。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值；重做栈为空时无操作。
 */
void XLineEdit_redo(XLineEdit* self);

/* ==================== 剪贴板（对标 QLineEdit public API） ==================== */

/**
 * @brief      剪切选区文本到剪贴板（对标 QLineEdit::cut）。
 * @details    剪贴板经控制器（XClipboardMode_Clipboard）。无选区时无
 *             操作（Qt：hasSelectedText 才 copy+del，qlineedit.cpp:1377；
 *             密码类回显下 copy 通道防泄漏不写剪贴板）。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_cut(XLineEdit* self);
/**
 * @brief      复制选区文本到剪贴板（对标 QLineEdit::copy）。
 * @details    剪贴板机制同 cut；无选区时无操作。密码类回显下为防泄
 *             露不写剪贴板（控制器语义，对标 Qt）。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_copy(XLineEdit* self);
/**
 * @brief      从剪贴板粘贴文本到光标处（对标 QLineEdit::paste）。
 * @details    替换选区；按 maxLength 与 inputMask 过滤；粘贴视为用户
 *             编辑（置 modified、记录撤销）。剪贴板文本非空但全部
 *             被拒绝时发射 inputRejected。与 Qt 一致不设 readOnly 门禁
 *             （qlineedit.cpp paste 直通控制器）。
 * @param      self 目标编辑框；可为 NULL。
 * @return     无返回值。
 */
void XLineEdit_paste(XLineEdit* self);

#if XMENU_ON
/**
 * @brief      创建标准右键菜单（对标 QLineEdit::createStandardContextMenu）。
 * @details    条目与启用语义完全对齐 Qt 6.8：可编辑态为
 *             撤销/重做/分隔/剪切/复制/粘贴/删除/分隔/全选；只读态为
 *             复制/分隔/全选。剪切与复制仅在 echoMode 为 Normal 且存在
 *             选区时启用；粘贴在剪贴板文本非空时启用；全选在文本非空
 *             且未全选时启用。菜单对象名为 "qt_edit_menu"。返回的菜单
 *             所有权转移给调用方（调用方负责删除）。
 * @param      self 目标编辑框；可为 NULL（返回 NULL）。
 * @return     新菜单对象；创建失败返回 NULL。
 */
XMenu* XLineEdit_createStandardContextMenu(XLineEdit* self);
#endif /* XMENU_ON */

/* ==================== 其他属性（对标 QLineEdit public API） ==================== */

/**
 * @brief      查询拖拽开关（对标 QLineEdit::dragEnabled；默认 false）。
 * @details    真正参与拖放：编辑框 init 置 acceptDrops（Qt
 *             QLineEditPrivate::init 同款），dragEnter/dragMove/dragLeave/
 *             drop 四个事件槽按 qlineedit.cpp:2110-2168 实现（只读拒绝、
 *             仅接受 text/plain、拖动时移动光标、放置时在落点插入文本）。
 *             拖出（拖动选中文本）2026-11-23 C9 起同口径：选区内按下布防
 *             拖出定时器（startDragTime），移动越过 startDragDistance 或
 *             定时到期经 XPlatformDrag_exec 发起 Copy 拖出（mime = 选中
 *             文本），MoveAction 且非只读时删除选区（对齐
 *             QLineEditPrivate::drag，qlineedit_p.cpp:323-334）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     已启用返回 true；self 为 NULL 返回 false。
 */
bool XLineEdit_dragEnabled(const XLineEdit* self);
/**
 * @brief      设置拖拽开关（对标 QLineEdit::setDragEnabled）。
 * @details    只门控**拖出**（Qt 中同样只门控 mouseMoveEvent/按下布防，
 *             拖入由 acceptDrops 决定、与开关无关）。拖出通路见
 *             XLineEdit_dragEnabled 的 @details。
 * @param      self 目标编辑框；可为 NULL。
 * @param      b true 启用，false 关闭。
 * @return     无返回值。
 */
void XLineEdit_setDragEnabled(XLineEdit* self, bool b);
/**
 * @brief      查询光标移动风格（对标 QLineEdit::cursorMoveStyle）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     移动风格；self 为 NULL 返回 LogicalMoveStyle。
 */
int XLineEdit_cursorMoveStyle(const XLineEdit* self);
/**
 * @brief      设置光标移动风格（对标 QLineEdit::setCursorMoveStyle）。
 * @note       两种风格在 RTL 文本下方向键走向不同（VisualMoveStyle 下
 *             Right 按视觉方向前进），已按 Qt qwidgetlinecontrol.cpp:1759-1780
 *             落地（2026-11-26 S 批）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      style XLineEditCursorMoveStyle 取值。
 * @return     无返回值。
 */
void XLineEdit_setCursorMoveStyle(XLineEdit* self, int style);
/**
 * @brief      查询输入掩码（对标 QLineEdit::inputMask）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     掩码字符串借用指针（UTF-8）；未设置或 self 为 NULL 返回 ""。
 */
const char* XLineEdit_inputMask(const XLineEdit* self);
/**
 * @brief      设置输入掩码（对标 QLineEdit::setInputMask）。
 * @details    掩码字符集：0=数字必填、9=数字可选、#=数字/±/空格可选、
 *             A=字母必填、a=字母可选、N=字母数字必填、n=字母数字可选、
 *             X=任意字符必填、x=任意字符可选；其余字符为字面分隔符
 *             （不进入文本）；掩码尾部可带 ";占位符" 指定显示占位符
 *             （默认空格）。输入按掩码逐字符校验，显示按掩码过滤。
 * @param      self 目标编辑框；可为 NULL。
 * @param      inputMask 掩码字符串；可为 NULL 或空串清除掩码。
 * @return     无返回值。
 */
void XLineEdit_setInputMask(XLineEdit* self, const char* inputMask);
/**
 * @brief      查询输入是否满足校验与掩码（对标 QLineEdit::hasAcceptableInput）。
 * @details    文本非空、全部掩码必填位已填且每个字符匹配其位置类别、
 *     校验回调（若有）返回 Acceptable 时返回 true。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     可接受返回 true；self 为 NULL 返回 false。
 */
bool XLineEdit_hasAcceptableInput(const XLineEdit* self);

/**
 * @brief      输入法查询（带备用参数重载，对标 QLineEdit::inputMethodQuery
 *             (Qt::InputMethodQuery, QVariant) const；qlineedit.h:186）。
 * @details    Qt 6.8 的两参重载在 ImCursorPosition/ImAbsolutePosition/
 *             ImTextBeforeCursor/ImTextAfterCursor 四项上读取 argument 中的
 *             QPointF（qlineedit.cpp:1843-1890）：点有效时用
 *             xToPos(pt.x()) 代替当前光标位置，点为空时退回当前光标。
 *             本适配以 XVariant（XVariantType_User，载荷 XPointF，与
 *             XPlatformInputContext 的 User 点变体同口径）承载 argument，
 *             坐标为编辑框局部像素；位置结果沿用本实现的**字节偏移**
 *             口径（与单参查询及 surroundingText 同基）。
 * @note       与 Qt 的差别：Qt 两参重载对未列出的查询走
 *             QWidget::inputMethodQuery；本实现改为委托本类的单参查询
 *             实现（VXLineEdit_inputMethodQuery），行为等价且覆盖更全。
 * @param      self 目标编辑框；可为 NULL（返回 NULL，等价无效 QVariant）。
 * @param      property 查询项（XInputMethodQuery）。
 * @param      argument 备用参数（可为 NULL；非 User/XPointF 载荷按空点处理）。
 * @return     新建 XVariant（调用方以 XClassDelete 释放）；不支持返回 NULL。
 */
XVariant* XLineEdit_inputMethodQuery_2(const XLineEdit* self, int property,
                                       const XVariant* argument);
/**
 * @brief      设置文本边距（对标 QLineEdit::setTextMargins(int,int,int,int)）。
 * @details    边距影响文本绘制起点与尺寸提示（像素）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      left/top/right/bottom 四边边距（像素）。
 * @return     无返回值；变化后刷新绘制与尺寸提示。
 */
void XLineEdit_setTextMargins(XLineEdit* self, int left, int top,
                              int right, int bottom);
/**
 * @brief      设置文本边距（边距对象版本，对标 QLineEdit::setTextMargins(QMargins)）。
 * @param      self 目标编辑框；可为 NULL。
 * @param      margins 目标边距；可为 NULL（等价零边距）。
 * @return     无返回值。
 */
void XLineEdit_setTextMargins_2(XLineEdit* self, const XMargins* margins);
/**
 * @brief      查询文本边距（对标 QLineEdit::textMargins）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     当前边距值拷贝；self 为 NULL 返回零边距。
 */
XMargins XLineEdit_textMargins(const XLineEdit* self);

/* ==================== 补全器（对标 QLineEdit completer/setCompleter） ==================== */

/**
 * @brief      设置补全器（对标 QLineEdit::setCompleter；借用，不拥有）。
 * @details    安装时把补全器的关联控件设为本编辑框（对标 Qt 的
 *             completer->setWidget(this)）；替换或清除时若原补全器的
 *             关联控件仍是本编辑框则同步置空，避免悬挂借用。补全器仅
 *             保存借用指针，生命周期由调用方管理：销毁补全器前必须先
 *             以 NULL 调用本函数解绑。
 * @note       补全联动本体由控制器承载：键盘输入路径经控制器
 *             complete() 同步 completionPrefix 与内联补全
 *             （XTABLEWIDGET_ON 门控），弹出列表（popup）联动不在本
 *             控件内实现。
 * @param      self 目标编辑框；可为 NULL。
 * @param      completer 补全器借用指针；可为 NULL 表示解绑。
 * @return     无返回值；重复设置同一补全器为无操作。
 */
void XLineEdit_setCompleter(XLineEdit* self, XCompleter* completer);
/**
 * @brief      查询已安装的补全器（对标 QLineEdit::completer）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     补全器借用指针（不拥有）；未安装或 self 为 NULL 返回 NULL。
 */
XCompleter* XLineEdit_completer(const XLineEdit* self);

/* ==================== 信号（对标 QLineEdit signals） ==================== */

/**
 * @brief      textChanged(const char*) 信号标识（对标 QLineEdit::textChanged）。
 * @details    文本因任何原因变化（程序化或用户编辑）时由控件内部发射；
 *             参数为变化后的完整文本（UTF-8，借用）。发射源为控制器
 *             textChanged 信号的壳转发（发射点唯一，对标 Qt）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     不透明的信号标识；不得解引用或释放。
 */
void* XLineEdit_textChanged_signal(XLineEdit* self);
/**
 * @brief      textEdited(const char*) 信号标识（对标 QLineEdit::textEdited）。
 * @details    仅用户编辑（键盘/粘贴/清除按钮等）改变文本时发射；参数
 *             为变化后的完整文本。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     不透明的信号标识。
 */
void* XLineEdit_textEdited_signal(XLineEdit* self);
/**
 * @brief      cursorPositionChanged(int,int) 信号标识（对标
 *             QLineEdit::cursorPositionChanged）。
 * @details    光标位置变化（用户移动或 setCursorPosition）时发射；参数
 *             为旧位置与新位置（字符位置（字符索引，非字节））。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @param      oldPos 旧光标字节偏移（仅占位，本实现不用于发射判定）。
 * @param      newPos 新光标字节偏移（仅占位）。
 * @return     不透明的信号标识。
 */
void* XLineEdit_cursorPositionChanged_signal(XLineEdit* self, int oldPos,
                                             int newPos);
/**
 * @brief      发射 returnPressed()（Return 键）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     不透明的信号标识。
 */
void* XLineEdit_returnPressed_signal(XLineEdit* self);
/**
 * @brief      发射 editingFinished()（Return 键或失焦且自上次发射后
 *             有用户编辑）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     不透明的信号标识。
 */
void* XLineEdit_editingFinished_signal(XLineEdit* self);
/**
 * @brief      selectionChanged() 信号标识（对标 QLineEdit::selectionChanged）。
 * @details    选区变化（含建立/清除/范围改变）时发射。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     不透明的信号标识。
 */
void* XLineEdit_selectionChanged_signal(XLineEdit* self);
/**
 * @brief      inputRejected() 信号标识（对标 QLineEdit::inputRejected）。
 * @details    键盘输入被掩码/长度/校验拒绝，或剪贴板文本被完全拒绝时
 *             发射（发射点唯一：控制器 inputRejected 的壳转发）。
 * @param      self 编辑框对象借用指针；可为 NULL。
 * @return     不透明的信号标识。
 */
void* XLineEdit_inputRejected_signal(XLineEdit* self);

#endif /* XWIDGET_ON && XLINEEDIT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XLINEEDIT_H */
