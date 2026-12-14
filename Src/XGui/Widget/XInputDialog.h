/******************************************************************************
 * @file       XInputDialog.h
 * @brief      XInputDialog 输入对话框控件（对标 Qt 6.8 QInputDialog : QDialog）。
 * @details    继承 XDialog，提供文本/整数/浮点/下拉选择四种输入模式：
 *             - 静态便捷函数 getText/getMultiLineText/getInt/getDouble/
 *               getItem（有 XCoreApplication 实例时构造真实对话框并
 *               exec 阻塞执行：内嵌输入控件 + 确定/取消按钮行，应用
 *               模态、Escape→reject；无 GUI 对话框环境返回默认值，
 *               *ok 置 false）；
 *             - 实例属性：inputMode/labelText/textValue/intValue/
 *               doubleValue/comboBoxItems/comboBoxEditable/
 *               okButtonText/cancelButtonText、InputDialogOption 选项位；
 *             - 实例级懒建布局（对标 QInputDialogPrivate::ensureLayout，
 *               qinputdialog.cpp:190-240）：实例首次 show()/open() 时按
 *               inputMode 建提示标签 + 输入控件（行编辑/纯文本编辑/
 *               自旋框/下拉框）+ 标准按钮行并竖排，随后聚焦输入控件
 *               并全选（行编辑/纯文本/自旋框；下拉框只聚焦）。**查询
 *               类入口同样触发懒建**：sizeHint()/minimumSizeHint()
 *               （qinputdialog.cpp:1040-1055）与 labelText()
 *               （qinputdialog.cpp:569-573）先 ensureLayout 再取值，
 *               与 Qt「show 前查询即建布局」一致；静态便捷路径自带
 *               布局与控件，不受影响；
 *             - 静态便捷函数带 Qt 6.8 非弃用的 `flags`（窗口标志）与
 *               `inputMethodHints`（输入法提示）形参：新增后缀重载
 *               getText_4/getMultiLineText_3/getInt_3/getDouble_3/
 *               getItem_3 承载（旧签名保持不变、内部委托同一实现）；
 *               flags 经 XInputDialog 构造传入，hints 落对话框本体并
 *               按 Qt 的 inheritsInputMethodHints 等价口径落到输入控件
 *               （见 .c 各便捷路径控件创建点）；
 *             - getDouble_4 再补 Qt 6.8 的 `step` 尾参（qinputdialog.h:
 *               143-146；qinputdialog.cpp:1289 在 range/value/decimals
 *               之后 setDoubleStep(step)），step = 0 为「不设」哨兵
 *               （旧入口即此口径，实例缺省 1.0 不变）；
 *             - 信号：textValueChanged(int)/intValueChanged(int)/
 *               doubleValueChanged(double)（P2-47：Qt 从无
 *               comboBoxTextChanged，已删）；
 *             - 非阻塞打开：open_2（对标 QInputDialog::open 重载，
 *               窗口模态显示 + 族确认信号连接 + 关闭自动断开）。
 *             InputMode 数值对齐 Qt：TextInput=0/IntInput=1/DoubleInput=2；
 *             ComboBoxInput=3 为兼容扩展（Qt 5 同值，Qt 6 已移除该项，
 *             本实现保留以承载下拉输入 API）。
 * @note       模块总开关 XDIALOG_ON（XWIDGET_ON && XDIALOG_ON 有效）。
 * @note       无 GUI 对话框环境：静态函数创建临时实例、应用存储 setter，
 *             但不执行模态对话框循环，一律返回默认值（文本类返回空串、
 *             数值类返回入参 value），*ok 置 false；信号可由应用手动触发
 *             供测试。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XINPUTDIALOG_H
#define XINPUTDIALOG_H

#if XGUI_ON


#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XString.h"
#include "XStringList.h"
#include "XLineEdit.h" /* P1-28：回显模式统一走 XLineEditEchoMode */
#if XDIALOG_ON
#include "XDialog.h"
#endif /* XDIALOG_ON */

#if XWIDGET_ON && XDIALOG_ON

/** @brief 输入对话框选项位（对标 QInputDialog::InputDialogOption，数值一致）。 */
typedef enum XInputDialogOption
{
    XInputDialog_NoButtons                    = 0x00000001, /**< 不显示按钮。 */
    XInputDialog_UseListViewForComboBoxItems  = 0x00000002, /**< 下拉用列表视图。 */
    XInputDialog_UsePlainTextEditForTextInput = 0x00000004  /**< 文本输入用纯文本编辑。 */
} XInputDialogOption;
typedef uint32_t XInputDialogOptions;

/** @brief 输入模式（对标 QInputDialog::InputMode；ComboBoxInput 为兼容扩展）。 */
typedef enum XInputDialogInputMode
{
    XInputDialog_TextInput = 0,    /**< 单行文本输入。 */
    XInputDialog_IntInput = 1,     /**< 整数输入。 */
    XInputDialog_DoubleInput = 2,  /**< 浮点输入。 */
    XInputDialog_ComboBoxInput = 3 /**< 下拉选择输入（兼容扩展）。 */
} XInputDialogInputMode;

/* P1-28：回显模式统一走 XLineEditEchoMode（XLineEdit.h:99-105 同值同义；
 * Qt 的 QInputDialog 没有自己的回显枚举，textEchoMode 就是
 * QLineEdit::EchoMode）。旧类型与 4 个值名的已弃用垫片已随主线程终轮
 * 删除，全库调用点改用 XLineEditEchoMode / XLineEditEchoMode_*。 */

/** @brief open_2 信号选择（对标 QInputDialog::open 经 signalForMember
 *         按 member 槽签名选择候选信号；C 无签名反射，显式指定，
 *         候选集与 Qt 一致：文本/整数/浮点载荷→对应 *ValueSelected，
 *         兜底 finished）。 */
typedef enum XInputDialogOpenSignal
{
    XInputDialog_OpenFinished = 0,           /**< 连接 finished（载荷：结果码 int；Qt 兜底 accepted()）。 */
    XInputDialog_OpenTextValueSelected = 1,  /**< 连接 textValueSelected（载荷：文本 XString*）。 */
    XInputDialog_OpenIntValueSelected = 2,   /**< 连接 intValueSelected（载荷：整数 int）。 */
    XInputDialog_OpenDoubleValueSelected = 3 /**< 连接 doubleValueSelected（载荷：浮点 double）。 */
} XInputDialogOpenSignal;

XCLASS_DEFINE_BEGING(XInputDialog)
XCLASS_DEFINE_EXTEND_END(XInputDialog, XDialog)

/**
 * @brief      XInputDialog 输入对话框对象；m_base 必须是第一个成员。
 * @details    字符串字段为拥有型 XString*，列表字段为拥有型 XStringList*；
 *             销毁随 XClassDeinit 一并释放。
 */
typedef struct XInputDialog
{
    XDialog m_base;               /**< 基类成员；必须是第一个。 */
    uint8_t m_inputMode; /**< 输入模式；默认 TextInput。 */
    uint8_t m_suppressAutoFocus; /**< 内部：抑制 setVisible(true) 的自动
                                      聚焦/全选（静态便捷路径专用，见 .c
                                      注：现场「点击输入框才弹虚拟键盘」
                                      裁定）。 */
    XInputDialogOptions m_options;     /**< 选项位集；默认 0。 */
    XString* m_labelText;         /**< 标签文本（拥有；缺省 "Enter a
                                       value:"，对标 qinputdialog.cpp:
                                       203-207 ensureLayout 的 QLabel 缺省）。 */
    XString* m_textValue;         /**< 文本输入值（拥有）。 */
    XStringList* m_comboBoxItems; /**< 下拉项列表（拥有）。 */
    bool m_comboBoxEditable;      /**< 下拉可编辑；默认 false。 */
    uint8_t m_echoMode; /**< 文本回显模式；默认 Normal。 */
    int m_intValue;               /**< 整数值。 */
    double m_doubleValue;         /**< 浮点值。 */
    XString* m_okButtonText;      /**< OK 按钮文本（拥有）。 */
    XString* m_cancelButtonText;  /**< 取消按钮文本（拥有）。 */
    int m_intMinimum;             /**< 整数下限（默认 0，对标 QSpinBox 缺省；
                                       qinputdialog.cpp:786-792 无自旋框时
                                       返回 0）。 */
    int m_intMaximum;             /**< 整数上限（默认 99，qinputdialog.cpp:
                                       816-823）。 */
    int m_intStep;                /**< 整数步进（默认 1）。 */
    double m_doubleMinimum;       /**< 浮点下限（默认 0.0，qinputdialog.cpp:
                                       903-911）。 */
    double m_doubleMaximum;       /**< 浮点上限（默认 99.99，qinputdialog.cpp:
                                       927-935）。 */
    double m_doubleStep;          /**< 浮点步进（默认 1）。 */
    int m_doubleDecimals;         /**< 浮点小数位（默认 2）。 */
    /* ---- 实例级懒建布局（对标 QInputDialogPrivate 的 label/
     * inputWidget/buttonBox/mainLayout；仅在实例路径首次 show/open 时
     * 创建，静态便捷路径自带布局、不受影响——见 .c 的 xid_ensureLayout
     * 与 qinputdialog.cpp:190-240 注）。控件均以本对话框为父（随其
     * 析构释放）；m_mainLayout 经 XWidget_setLayout_ref 由控件接管。 */
    XWidget* m_label;             /**< 懒建提示标签（对标 d->label）。 */
    XWidget* m_inputWidget;       /**< 当前输入控件（对标 d->inputWidget）。 */
    XWidget* m_buttonBox;         /**< 标准按钮行（对标 d->buttonBox；
                                       XDIALOGBUTTONBOX_ON 时为
                                       XDialogButtonBox，否则为 NULL 并用
                                       两个按钮直挂根布局）。 */
    XLayout* m_mainLayout;        /**< 根垂直布局（对标 d->mainLayout；借用，
                                       所有权已交本控件）。 */
    uint8_t m_syncingInput;       /**< 内部：程序化回灌控件期间抑制
                                       控件→存储的反向同步。 */
    XObject* m_openReceiver;      /**< open_2 记录的接收对象（关闭收口时自动断开）。 */
    XSlotFunc1 m_openMember;      /**< open_2 记录的槽函数。 */
    uint8_t m_openSignal; /**< open_2 连接的信号选择。 */
} XInputDialog;

/**
 * @brief      XInputDialog 类虚函数表初始化（对标 Qt 同名接口）。
 * @return     共享 XVtable 指针。
 */
XVtable* XInputDialog_class_init(void);

/**
 * @brief      初始化 XInputDialog（对标 QInputDialog 构造）。
 * @param      self 目标对象指针；不可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     无返回值。
 */
void XInputDialog_init(XInputDialog* self, XWidget* parent, XWidgetFlags flags);
#define XInputDialog_create(parent, flags) XInputDialog_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      使用指定内存类型创建 XInputDialog。
 * @param      memory 对象内存类型。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针；失败返回 NULL。
 */
XInputDialog* XInputDialog_create_ex(XMemoryType memory, XWidget* parent,
                                     XWidgetFlags flags);

/* ==================== 实例属性（对标 QInputDialog） ==================== */

/**
 * @brief      设置输入模式（对标 QInputDialog::setInputMode）。
 * @param      self 目标对话框。
 * @param      mode 输入模式（XInputDialogInputMode）。
 * @return     无返回值。
 */
void XInputDialog_setInputMode(XInputDialog* self, XInputDialogInputMode mode);
/**
 * @brief      获取输入模式（对标 QInputDialog::inputMode）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前输入模式；无效时返回 XInputDialog_TextInput。
 */
XInputDialogInputMode XInputDialog_inputMode(const XInputDialog* self);
/**
 * @brief      设置标签文本（对标 QInputDialog::setLabelText）。
 * @param      self 目标对话框。
 * @param      text 标签文本；可为 NULL 清空。
 * @return     无返回值。
 */
void XInputDialog_setLabelText(XInputDialog* self, const XString* text);
/**
 * @brief      获取标签文本副本（对标 QInputDialog::labelText）。
 * @details    对标 qinputdialog.cpp:569-573：先 `d->ensureLayout()` 再取
 *             label->text()——实例路径在 show 前调用即完成懒建布局
 *             （标签/输入控件/按钮行），此前只回读存储。值取本类存储
 *             m_labelText（setLabelText 与懒建 QLabel 同源同步）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无效时返回空串。
 */
XString* XInputDialog_labelText(const XInputDialog* self);
/**
 * @brief      设置文本值（对标 QInputDialog::setTextValue）。
 * @details    文本实际变化时发射 textValueChanged(XString*)；与 Qt 一致
 *             先把输入模式切回 TextInput（qinputdialog.cpp:690-707
 *             `setInputMode(TextInput)`）。
 * @param      self 目标对话框。
 * @param      text 新文本；可为 NULL 视为空串。
 * @return     无返回值。
 */
void XInputDialog_setTextValue(XInputDialog* self, const XString* text);
/**
 * @brief      获取文本值副本（对标 QInputDialog::textValue）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无效时返回空串。
 */
XString* XInputDialog_textValue(const XInputDialog* self);
/**
 * @brief      设置整数值（对标 QInputDialog::setIntValue）。
 * @details    按当前 [intMinimum, intMaximum] 钳位（对标 QSpinBox::
 *             setValue 的钳位语义），并把输入模式切到 IntInput
 *             （qinputdialog.cpp:768-773 `setInputMode(IntInput)`）；
 *             钳位后数值实际变化时发射 intValueChanged(int)。
 * @param      self 目标对话框。
 * @param      value 新整数值。
 * @return     无返回值。
 */
void XInputDialog_setIntValue(XInputDialog* self, int value);
/**
 * @brief      获取整数值（对标 QInputDialog::intValue）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前整数值；无效返回 0。
 */
int XInputDialog_intValue(const XInputDialog* self);
/**
 * @brief      设置浮点值（对标 QInputDialog::setDoubleValue）。
 * @details    按当前 [doubleMinimum, doubleMaximum] 钳位（对标
 *             QDoubleSpinBox::setValue 的钳位语义），并把输入模式切到
 *             DoubleInput（qinputdialog.cpp:884-889）；钳位后数值实际
 *             变化时发射 doubleValueChanged(double)。
 * @param      self 目标对话框。
 * @param      value 新浮点值。
 * @return     无返回值。
 */
void XInputDialog_setDoubleValue(XInputDialog* self, double value);
/**
 * @brief      获取浮点值（对标 QInputDialog::doubleValue）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前浮点值；无效返回 0.0。
 */
double XInputDialog_doubleValue(const XInputDialog* self);
/**
 * @brief      设置下拉项列表（对标 QInputDialog::setComboBoxItems）。
 * @param      self 目标对话框。
 * @param      items 下拉项列表（深拷贝）；可为 NULL 清空。
 * @return     无返回值。
 */
void XInputDialog_setComboBoxItems(XInputDialog* self, const XStringList* items);
/**
 * @brief      获取下拉项列表副本（对标 QInputDialog::comboBoxItems）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 深拷贝，调用方拥有，须
 *             XClassDelete；无效时返回空列表。
 */
XStringList* XInputDialog_comboBoxItems(const XInputDialog* self);
/**
 * @brief      设置下拉可编辑（对标 QInputDialog::setComboBoxEditable）。
 * @param      self 目标对话框。
 * @param      editable true=可编辑，false=只读。
 * @return     无返回值。
 */
void XInputDialog_setComboBoxEditable(XInputDialog* self, bool editable);
/**
 * @brief      查询下拉是否可编辑（对标 QInputDialog::isComboBoxEditable）。
 * @param      self 目标对话框；可为 NULL。
 * @return     可编辑返回 true；无效返回 false。
 */
bool XInputDialog_isComboBoxEditable(const XInputDialog* self);
/**
 * @brief      设置 OK 按钮文本（对标 QInputDialog::setOkButtonText）。
 * @param      self 目标对话框。
 * @param      text 按钮文本；可为 NULL 清空。
 * @return     无返回值。
 */
void XInputDialog_setOkButtonText(XInputDialog* self, const XString* text);
/**
 * @brief      获取 OK 按钮文本副本（对标 QInputDialog::okButtonText）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无效时返回空串。
 */
XString* XInputDialog_okButtonText(const XInputDialog* self);
/**
 * @brief      设置取消按钮文本（对标 QInputDialog::setCancelButtonText）。
 * @param      self 目标对话框。
 * @param      text 按钮文本；可为 NULL 清空。
 * @return     无返回值。
 */
void XInputDialog_setCancelButtonText(XInputDialog* self, const XString* text);
/**
 * @brief      获取取消按钮文本副本（对标 QInputDialog::cancelButtonText）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无效时返回空串。
 */
XString* XInputDialog_cancelButtonText(const XInputDialog* self);
/**
 * @brief      设置单个选项位（对标 QInputDialog::setOption）。
 * @param      self 目标对话框。
 * @param      option 选项位（XInputDialogOption）。
 * @param      on true=置位，false=清位。
 * @return     无返回值。
 */
void XInputDialog_setOption(XInputDialog* self, XInputDialogOption option, bool on);
/**
 * @brief      测试选项位（对标 QInputDialog::testOption）。
 * @param      self 目标对话框；可为 NULL。
 * @param      option 选项位（XInputDialogOption）。
 * @return     置位返回 true；无效返回 false。
 */
bool XInputDialog_testOption(const XInputDialog* self, XInputDialogOption option);
/**
 * @brief      设置整个选项位集（对标 QInputDialog::setOptions）。
 * @param      self 目标对话框。
 * @param      options 选项位组合。
 * @return     无返回值。
 */
void XInputDialog_setOptions(XInputDialog* self, XInputDialogOptions options);
/**
 * @brief      获取选项位集（对标 QInputDialog::options）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前选项位组合；无效返回 0。
 */
XInputDialogOptions XInputDialog_options(const XInputDialog* self);

/* ==================== 静态便捷函数（对标 QInputDialog） ==================== */

/**
 * @brief      弹出单行文本输入（对标 QInputDialog::getText）。
 * @note       无 GUI 对话框环境：返回空串，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题；可为 NULL。
 * @param      label 提示标签；可为 NULL。
 * @param      echo 回显模式（XLineEditEchoMode，P1-28 统一）。
 * @param      text 初始文本；可为 NULL。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getText(XWidget* parent, const XString* title,
                              const XString* label, XLineEditEchoMode echo,
                              const XString* text, bool* ok);
/**
 * @brief      弹出单行文本输入（UTF-8 重载）。
 * @note       无 GUI 对话框环境：返回空串，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      echo 回显模式（XLineEditEchoMode，P1-28 统一）。
 * @param      text 初始文本（UTF-8）；可为 NULL。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getText_2(XWidget* parent, const char* title,
                                const char* label, XLineEditEchoMode echo,
                                const char* text, bool* ok);
/**
 * @brief      弹出单行文本输入（UTF-8 重载，带占位提示）。
 * @note       无 GUI 对话框环境：返回空串，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      echo 回显模式（XLineEditEchoMode，P1-28 统一）。
 * @param      text 初始文本（UTF-8）；可为 NULL。
 * @param      placeholder 占位提示文本（UTF-8；仅空文本时灰显，输入即
 *             消失，不进入返回值——本库扩展（Qt 6.8 qinputdialog.h 无
 *             placeholder 族），经 XLineEdit 既有占位绘制落地）；可为 NULL。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getText_3(XWidget* parent, const char* title,
                                const char* label, XLineEditEchoMode echo,
                                const char* text, const char* placeholder,
                                bool* ok);
/**
 * @brief      弹出单行文本输入（UTF-8 重载，带 Qt 6.8 非弃用形参
 *             flags + inputMethodHints）。
 * @details    对标 QInputDialog::getText（qinputdialog.h:125-129：
 *             `bool *ok = nullptr, Qt::WindowFlags flags = {},`
 *             `Qt::InputMethodHints inputMethodHints = ImhNone`）——
 *             flags 经 `new QInputDialog(parent, flags)` 兑现
 *             （qinputdialog.cpp:1142），inputMethodHints 经
 *             `dialog->setInputMethodHints(...)` 落对话框本体
 *             （qinputdialog.cpp:1147）。Qt 另把输入控件置
 *             `inheritsInputMethodHints=1`（qinputdialog.cpp:234/249/263），
 *             查询取对话框值；XGui 无该继承位，在控件创建点显式落地
 *             同一值（见 .c 各便捷路径）。
 * @note       无 GUI 对话框环境：返回空串，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      echo 回显模式（XLineEditEchoMode，P1-28 统一）。
 * @param      text 初始文本（UTF-8）；可为 NULL。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @param      flags 窗口标志（对标 Qt::WindowFlags）；0 = 仅补 Dialog
 *             类型位（与旧口径一致）。
 * @param      inputMethodHints 输入法提示位组合（XInputMethodHints，
 *             对标 Qt::InputMethodHints）；0 = 不设置。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getText_4(XWidget* parent, const char* title,
                                const char* label, XLineEditEchoMode echo,
                                const char* text, bool* ok,
                                XWidgetFlags flags,
                                XInputMethodHints inputMethodHints);
/**
 * @brief      弹出多行文本输入（对标 QInputDialog::getMultiLineText）。
 * @note       无 GUI 对话框环境：返回空串，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题；可为 NULL。
 * @param      label 提示标签；可为 NULL。
 * @param      text 初始文本；可为 NULL。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getMultiLineText(XWidget* parent, const XString* title,
                                       const XString* label, const XString* text,
                                       bool* ok);
/**
 * @brief      弹出多行文本输入（UTF-8 重载）。
 * @note       无 GUI 对话框环境：返回空串，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      text 初始文本（UTF-8）；可为 NULL。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getMultiLineText_2(XWidget* parent, const char* title,
                                         const char* label, const char* text,
                                         bool* ok);
/**
 * @brief      弹出多行文本输入（UTF-8 重载，带 Qt 6.8 非弃用形参
 *             flags + inputMethodHints）。
 * @details    对标 QInputDialog::getMultiLineText（qinputdialog.h:130-133：
 *             `bool *ok = nullptr, Qt::WindowFlags flags = {},`
 *             `Qt::InputMethodHints inputMethodHints = ImhNone`）；
 *             兑现路径同 getText_4（qinputdialog.cpp:1186-1195）。
 * @note       无 GUI 对话框环境：返回空串，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      text 初始文本（UTF-8）；可为 NULL。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @param      flags 窗口标志；0 = 仅补 Dialog 类型位。
 * @param      inputMethodHints 输入法提示位组合；0 = 不设置。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getMultiLineText_3(XWidget* parent, const char* title,
                                         const char* label, const char* text,
                                         bool* ok, XWidgetFlags flags,
                                         XInputMethodHints inputMethodHints);
/**
 * @brief      弹出整数输入（对标 QInputDialog::getInt）。
 * @note       无 GUI 对话框环境：返回 value，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题；可为 NULL。
 * @param      label 提示标签；可为 NULL。
 * @param      value 初始值。
 * @param      minValue 最小值。
 * @param      maxValue 最大值。
 * @param      step 步进。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     输入的整数；无 GUI 环境返回 value。
 */
int XInputDialog_getInt(XWidget* parent, const XString* title,
                        const XString* label, int value, int minValue,
                        int maxValue, int step, bool* ok);
/**
 * @brief      弹出整数输入（UTF-8 重载）。
 * @note       无 GUI 对话框环境：返回 value，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      value 初始值。
 * @param      minValue 最小值。
 * @param      maxValue 最大值。
 * @param      step 步进。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     输入的整数；无 GUI 环境返回 value。
 */
int XInputDialog_getInt_2(XWidget* parent, const char* title, const char* label,
                          int value, int minValue, int maxValue, int step,
                          bool* ok);
/**
 * @brief      弹出整数输入（UTF-8 重载，带 Qt 6.8 非弃用形参 flags）。
 * @details    对标 QInputDialog::getInt（qinputdialog.h:139-141：
 *             `bool *ok = nullptr, Qt::WindowFlags flags = {}`）。
 *             **该重载 Qt 没有 inputMethodHints 形参**（自旋框自带
 *             ImhDigitsOnly，见 XSpinBox 构造内标注），故本函数同样
 *             只收 flags（qinputdialog.cpp:1232-1240 的
 *             `new QInputDialog(parent, flags)`）。
 * @note       无 GUI 对话框环境：返回 value，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      value 初始值。
 * @param      minValue 最小值。
 * @param      maxValue 最大值。
 * @param      step 步进。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @param      flags 窗口标志；0 = 仅补 Dialog 类型位。
 * @return     输入的整数；无 GUI 环境返回 value。
 */
int XInputDialog_getInt_3(XWidget* parent, const char* title,
                          const char* label, int value, int minValue,
                          int maxValue, int step, bool* ok,
                          XWidgetFlags flags);
/**
 * @brief      弹出浮点输入（对标 QInputDialog::getDouble）。
 * @note       无 GUI 对话框环境：返回 value，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题；可为 NULL。
 * @param      label 提示标签；可为 NULL。
 * @param      value 初始值。
 * @param      minValue 最小值。
 * @param      maxValue 最大值。
 * @param      decimals 小数位数。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     输入的浮点数；无 GUI 环境返回 value。
 */
double XInputDialog_getDouble(XWidget* parent, const XString* title,
                              const XString* label, double value,
                              double minValue, double maxValue, int decimals,
                              bool* ok);
/**
 * @brief      弹出浮点输入（UTF-8 重载）。
 * @note       无 GUI 对话框环境：返回 value，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      value 初始值。
 * @param      minValue 最小值。
 * @param      maxValue 最大值。
 * @param      decimals 小数位数。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     输入的浮点数；无 GUI 环境返回 value。
 */
double XInputDialog_getDouble_2(XWidget* parent, const char* title,
                                const char* label, double value,
                                double minValue, double maxValue, int decimals,
                                bool* ok);
/**
 * @brief      弹出浮点输入（UTF-8 重载，带 Qt 6.8 非弃用形参 flags）。
 * @details    对标 QInputDialog::getDouble（qinputdialog.h:143-146：
 *             `bool *ok = nullptr, Qt::WindowFlags flags = {},`
 *             `double step = 1`）。**该重载 Qt 没有 inputMethodHints
 *             形参**，故本函数只收 flags；尾参 step 由 getDouble_4 承载
 *             （旧入口保持原行为：不设步进，实例缺省 1.0）。
 * @note       无 GUI 对话框环境：返回 value，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      value 初始值。
 * @param      minValue 最小值。
 * @param      maxValue 最大值。
 * @param      decimals 小数位数。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @param      flags 窗口标志；0 = 仅补 Dialog 类型位。
 * @return     输入的浮点数；无 GUI 环境返回 value。
 */
double XInputDialog_getDouble_3(XWidget* parent, const char* title,
                                const char* label, double value,
                                double minValue, double maxValue, int decimals,
                                bool* ok, XWidgetFlags flags);
/**
 * @brief      弹出浮点输入（UTF-8 重载，带 Qt 6.8 非弃用形参
 *             flags + step）。
 * @details    对标 QInputDialog::getDouble（qinputdialog.h:143-146：
 *             `bool *ok = nullptr, Qt::WindowFlags flags = {},`
 *             `double step = 1`）。Qt 的次序是
 *             setDoubleDecimals（:1286）→ setDoubleRange（:1287）→
 *             setDoubleValue（:1288）→ setDoubleStep（:1289），step 恒
 *             **最后**落地；本实现沿用既有三参次序（range → value →
 *             decimals，既有差异不在本函数内改动），step 紧随其后经
 *             XInputDialog_setDoubleStep 落地（微调步进由
 *             XInputDialog_doubleStep 回读）——相对其余三参的位置与 Qt
 *             一致。
 *             **step = 0 表示「不设步进」**（C 无缺省实参，取 0 作哨兵，
 *             与 Qt 缺省实参 step = 1 的落地值一致）：实例保持缺省 1.0；
 *             旧入口 getDouble/getDouble_2/getDouble_3 即按此口径委托
 *             同一实现。要把步进显式设成 0 请用实例
 *             XInputDialog_setDoubleStep（该 setter 保留 0，与
 *             QDoubleSpinBox::setSingleStep 一致）。
 * @note       无 GUI 对话框环境：返回 value，*ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      value 初始值。
 * @param      minValue 最小值。
 * @param      maxValue 最大值。
 * @param      decimals 小数位数。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @param      flags 窗口标志；0 = 仅补 Dialog 类型位。
 * @param      step 微调步进（负值按 QDoubleSpinBox::setSingleStep 钳 0）；
 *             0 = 不设（保持实例缺省 1.0）。
 * @return     输入的浮点数；无 GUI 环境返回 value。
 */
double XInputDialog_getDouble_4(XWidget* parent, const char* title,
                                const char* label, double value,
                                double minValue, double maxValue, int decimals,
                                bool* ok, XWidgetFlags flags, double step);
/**
 * @brief      弹出下拉选择（对标 QInputDialog::getItem）。
 * @note       无 GUI 对话框环境：返回 items[current]（越界返回空串），
 *             *ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题；可为 NULL。
 * @param      label 提示标签；可为 NULL。
 * @param      items 下拉项列表。
 * @param      current 当前选中下标（0 起）。
 * @param      editable 是否可编辑。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getItem(XWidget* parent, const XString* title,
                              const XString* label, const XStringList* items,
                              int current, bool editable, bool* ok);
/**
 * @brief      弹出下拉选择（UTF-8 重载；items 以 UTF-8 字符串数组给出）。
 * @note       无 GUI 对话框环境：返回 items[current]（越界返回空串），
 *             *ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      items UTF-8 字符串数组。
 * @param      count 数组元素个数。
 * @param      current 当前选中下标（0 起）。
 * @param      editable 是否可编辑。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getItem_2(XWidget* parent, const char* title,
                                const char* label, const char* const* items,
                                int count, int current, bool editable, bool* ok);
/**
 * @brief      弹出下拉选择（UTF-8 数组重载，带 Qt 6.8 非弃用形参
 *             flags + inputMethodHints）。
 * @details    对标 QInputDialog::getItem（qinputdialog.h:134-137：
 *             `bool *ok = nullptr, Qt::WindowFlags flags = {},`
 *             `Qt::InputMethodHints inputMethodHints = ImhNone`）；
 *             兑现路径同 getText_4（qinputdialog.cpp:1330-1342）。
 *             Qt 文档口径：hints 在**下拉框可编辑**且输入法激活时
 *             生效（不可编辑时由选择器承载，不会被输入法消费）。
 * @note       无 GUI 对话框环境：返回 items[current]（越界返回空串），
 *             *ok 置 false。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      title 对话框标题（UTF-8）；可为 NULL。
 * @param      label 提示标签（UTF-8）；可为 NULL。
 * @param      items UTF-8 字符串数组。
 * @param      count 数组元素个数。
 * @param      current 当前选中下标（0 起）。
 * @param      editable 是否可编辑。
 * @param      ok 输出：是否确认（可为 NULL）。
 * @param      flags 窗口标志；0 = 仅补 Dialog 类型位。
 * @param      inputMethodHints 输入法提示位组合；0 = 不设置。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XInputDialog_getItem_3(XWidget* parent, const char* title,
                                const char* label, const char* const* items,
                                int count, int current, bool editable,
                                bool* ok, XWidgetFlags flags,
                                XInputMethodHints inputMethodHints);

/* ==================== 非阻塞打开（对标 QInputDialog::open） ==================== */

/**
 * @brief      以窗口模态显示对话框，并把族信号连接到 receiver 的槽
 *             （对标 QInputDialog::open(QObject *receiver, const char
 *             *member)；open 的重载形态，按数字后缀约定命名 _2；
 *             无参 open 即基类 XDialog_open）。
 * @details    Qt 按 member 槽签名自动选信号（signalForMember 候选集：
 *             textValueSelected/intValueSelected/doubleValueSelected，
 *             兜底 finished/accepted）；C 无签名反射，以 openSignal
 *             显式指定。对话框关闭（确定/取消按钮点击或 [×] 关闭
 *             收口）后由 done 自动断开该连接（qinputdialog.cpp:1104-
 *             1109）——接 finished 的接收者在收口时回调恰一次；
 *             接 *ValueSelected 的接收者仅在接受时回调（拒绝不发确认
 *             信号），随后连接同样被断开、不再回调。重复 open 先清旧
 *             记录防叠连。
 * @param      self 目标对话框；NULL 或 member 空时不执行任何操作。
 * @param      receiver 槽所属对象；可为 NULL（此时不连接，仅显示）。
 * @param      member 槽函数（签名 void (*)(XObject*, XVarList*)）。
 * @param      openSignal 连接的信号选择（XInputDialogOpenSignal）。
 * @return     无返回值。
 */
void XInputDialog_open_2(XInputDialog* self, XObject* receiver,
                         XSlotFunc1 member, XInputDialogOpenSignal openSignal);

/* ==================== 信号（对标 QInputDialog） ==================== */

/**
 * @brief      文本值变化信号（对标 QInputDialog::textValueChanged；
 *             setTextValue 与手动触发时发射）。
 * @param      self 目标对话框。
 * @param      text 新文本（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XInputDialog_textValueChanged_signal(XInputDialog* self, const XString* text);
/**
 * @brief      整数值变化信号（对标 QInputDialog::intValueChanged；
 *             setIntValue 与手动触发时发射）。
 * @param      self 目标对话框。
 * @param      value 新整数值。
 * @return     信号标识。
 */
void* XInputDialog_intValueChanged_signal(XInputDialog* self, int value);
/**
 * @brief      浮点值变化信号（对标 QInputDialog::doubleValueChanged；
 *             setDoubleValue 与手动触发时发射）。
 * @param      self 目标对话框。
 * @param      value 新浮点值。
 * @return     信号标识。
 */
void* XInputDialog_doubleValueChanged_signal(XInputDialog* self, double value);
/* P2-47：XInputDialog_comboBoxTextChanged_signal 已删——Qt 从来没有
 * 此信号（6.8 与 Qt4 头都只有 6 条 *Changed/*Selected），旧「用例」是
 * 恒真断言（无覆盖）；下拉输入的取值走 textValue/textValueSelected。 */
/** @brief 设置整数范围（对标 setIntRange）。 */
void XInputDialog_setIntRange(XInputDialog* self, int min, int max);
/** @brief 整数下限（对标 intMinimum）。 */
int XInputDialog_intMinimum(const XInputDialog* self);
/** @brief 设置整数下限（对标 setIntMinimum）。 */
void XInputDialog_setIntMinimum(XInputDialog* self, int min);
/** @brief 整数上限（对标 intMaximum）。 */
int XInputDialog_intMaximum(const XInputDialog* self);
/** @brief 设置整数上限（对标 setIntMaximum）。 */
void XInputDialog_setIntMaximum(XInputDialog* self, int max);
/** @brief 整数步进（对标 intStep）。 */
int XInputDialog_intStep(const XInputDialog* self);
/** @brief 设置整数步进（对标 setIntStep）。
 * @details Qt 6.8 setIntStep 转发 QSpinBox::setSingleStep：负值钳 0、
 *          0 原样保存（本机探针 setSingleStep(-5)→0、0→0）。 */
void XInputDialog_setIntStep(XInputDialog* self, int step);
/** @brief 设置浮点范围（对标 setDoubleRange）。 */
void XInputDialog_setDoubleRange(XInputDialog* self, double min, double max);
/** @brief 浮点下限（对标 doubleMinimum）。 */
double XInputDialog_doubleMinimum(const XInputDialog* self);
/** @brief 设置浮点下限（对标 setDoubleMinimum）。 */
void XInputDialog_setDoubleMinimum(XInputDialog* self, double min);
/** @brief 浮点上限（对标 doubleMaximum）。 */
double XInputDialog_doubleMaximum(const XInputDialog* self);
/** @brief 设置浮点上限（对标 setDoubleMaximum）。 */
void XInputDialog_setDoubleMaximum(XInputDialog* self, double max);
/** @brief 浮点步进（对标 doubleStep）。 */
double XInputDialog_doubleStep(const XInputDialog* self);
/** @brief 设置浮点步进（对标 setDoubleStep）。
 * @details Qt 6.8 QDoubleSpinBox::setSingleStep：负值钳 0、0 原样保存
 *          （本机探针 setSingleStep(-2.5)→0、0.0→0）。 */
void XInputDialog_setDoubleStep(XInputDialog* self, double step);
/** @brief 浮点小数位（对标 doubleDecimals）。 */
int XInputDialog_doubleDecimals(const XInputDialog* self);
/** @brief 设置浮点小数位（对标 setDoubleDecimals）。
 * @details Qt 6.8 QDoubleSpinBox::setDecimals 钳 [0,323]
 *          （本机探针 setDecimals(-1)→0、400→323）。 */
void XInputDialog_setDoubleDecimals(XInputDialog* self, int decimals);
/** @brief 文本回显模式（对标 textEchoMode；P1-28 起类型即
 *         XLineEditEchoMode）。 */
XLineEditEchoMode XInputDialog_textEchoMode(const XInputDialog* self);
/** @brief 设置文本回显模式（对标 setTextEchoMode）。 */
void XInputDialog_setTextEchoMode(XInputDialog* self,
                                  XLineEditEchoMode mode);
/** @brief 文本值确认信号（对标 textValueSelected）。 */
void* XInputDialog_textValueSelected_signal(XInputDialog* self,
                                            const XString* text);
/** @brief 整数值确认信号（对标 intValueSelected）。 */
void* XInputDialog_intValueSelected_signal(XInputDialog* self, int value);
/** @brief 浮点值确认信号（对标 doubleValueSelected）。 */
void* XInputDialog_doubleValueSelected_signal(XInputDialog* self,
                                              double value);
/**
 * @brief      关闭对话框并设置结果码（对标 QInputDialog::done 覆写）。
 * @details    对标 qinputdialog.cpp:1086-1110：先调 QDialog::done(result)
 *             （经 XDialog 基类 done 槽默认实现，不得走会再分派的公共
 *             XDialog_done）完成隐藏与 accepted/rejected/finished 收口，
 *             再在 result != 0（接受）时按当前输入模式发射
 *             textValueSelected/intValueSelected/doubleValueSelected，
 *             最后断开 open_2 记录的 receiver 连接并清记录（
 *             qinputdialog.cpp:1104-1109）——accept()/reject()/二次 done
 *             都经本覆写（QDialog::done 为虚函数，qdialog.h:54；本类在
 *             EXDialog_Done 槽登记覆写），收口后 receiver 不再被回调。
 *             程序化 accept()/done(1) 与内部「确定」按钮走同一发射点
 *             ——此前只有内部按钮槽发射确认信号，外部直接 done(Accepted)
 *             收不到确认信号（本机 Qt 6.8 实测 done(1)→
 *             textValueSelected("zz")、done(0)→无确认信号）。
 * @param      self 目标对话框；NULL 时无操作。
 * @param      result 结果码（XDialogCode 或任意 int）。
 * @return     无返回值。
 */
void XInputDialog_done(XInputDialog* self, int result);


#endif /* XWIDGET_ON && XDIALOG_ON */

#endif /* XGUI_ON */

#endif /* XINPUTDIALOG_H */
