/**
 * @file       XDialog.h
 * @brief      XDialog 对话框控件（对标 Qt 6.8 QDialog 核心公共 API）。
 * @details    继承 XWidget（对标 QDialog : QWidget）；构造时 flags 不含
 *             窗口类型位则自动叠加 Dialog 类型（qdialog.cpp:374-378），
 *             即与 Qt 一致恒为独立顶层窗口；exec() 事件循环模态；
 *             accepted()/rejected() 信号（done() 内统一按 accepted 前、
 *             finished 后的顺序发射）；done(int) 完成；
 *             setModal/setResult/result。
 * @note       模块总开关 XDIALOG_ON。
 * @author     XinYueC 团队
 */
#ifndef XDIALOG_H
#define XDIALOG_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"

#if XWIDGET_ON && XDIALOG_ON

XCLASS_DEFINE_BEGING(XDialog)
XCLASS_DEFINE_ENUM(XDialog, Done) = XCLASS_VTABLE_GET_SIZE(XWidget), /**< done
                                     虚槽（对标 `virtual void done(int)`，
                                     qdialog.h:54；尾部追加、既有槽序不变）。
                                     accept/reject 与外部 done 调用经此分派
                                     到最派生覆写（XInputDialog 等），派生类
                                     经 `XClass_Parent(XDialog, EXDialog_Done,
                                     ...)` 调回默认实现。 */
XCLASS_DEFINE_END(XDialog)

/** @brief 对话框结果码（对标 QDialog::DialogCode，数值一致）。 */
typedef enum XDialogCode
{
    XDialogCode_Rejected = 0,        /**< 拒绝（对标 QDialog::Rejected）。 */
    XDialogCode_Accepted = 1         /**< 接受（对标 QDialog::Accepted）。 */
} XDialogCode;

typedef struct XDialog
{
    XWidget m_base;    /**< 基类成员；必须是第一个。 */
    int m_result;      /**< 对标 result()；DialogCode 或标准按钮位值
                          （setResult 原样存取外部任意值——契约字段，
                          保持 int）。 */
    XWidget* m_whatsThisTarget; /**< 「这是什么」菜单触发时要投递
                          HelpEvent 的目标控件（借用；contextMenuEvent
                          命中 whatsThis 非空的控件后记录，动作槽取用
                          后置 NULL）。 */
    /* ---- 2 字节组 ---- */
    int16_t m_resetModalityTo; /**< open() 临时切换窗口模态前的原模态值
                                （-1=未记录——负值哨兵，故有符号；
                                对标 QDialogPrivate::resetModalityTo，
                                done/exec 时恢复）。 */
    int16_t m_csdAppliedTop;   /**< 当前已套用的 CSD 内容避让顶偏移（像素；
                                0=未套用/系统标题栏模式）。增量记账：
                                再次套用只补「目标-已套用」差值，重复
                                调用幂等不叠加（见
                                XDialog_decorationTopOffset）。 */
    /* ---- 位域组（3 个布尔打包 1 字节） ---- */
    uint8_t m_modal : 1;   /**< 对标 modal 属性（默认 false，对标 QDialog::modal；exec 路径显式模态化）。 */
    uint8_t m_inExec : 1;  /**< exec() 循环标志。 */
    uint8_t m_sizeGripEnabled : 1; /**< 对标 QDialog::sizeGripEnabled 的缓存位
                                （XSIZEGRIP_ON=0 的裁剪构建回落值；
                                默认构建下 isSizeGripEnabled 以真实
                                XSizeGrip 子控件存在性为准）。 */
} XDialog;

/**
 * @brief      初始化 XDialog 类虚函数表（对标 QDialog 类元对象初始化）。
 * @details    进程内单例：首次调用建表并继承 XWidget 虚表，重复调用
 *             返回同一份共享虚表。
 * @return     返回 XDialog 共享虚表指针。
 */
XVtable* XDialog_class_init(void);
/**
 * @brief      初始化对话框控件（对标 QDialog 构造）。
 * @details    flags 不含窗口类型位时自动叠加 Dialog 类型（恒为独立
 *             顶层窗口）；结果码初值 0、默认非模态。栈对象须与
 *             XClassDeinit 成对使用。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     无返回值。
 */
void XDialog_init(XDialog* self, XWidget* parent, XWidgetFlags flags);
/**
 * @brief      以默认内存类型创建 XDialog 堆对象（转发
 *             XDialog_create_ex）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针，调用方拥有，须 XClassDelete；失败返回 NULL。
 */
#define XDialog_create(parent, flags) XDialog_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/** @brief XDialogcreateex（对标 Qt 同名接口）。
 * @param memory XMemoryType 参数。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 返回对象指针；无效时返回 NULL。
 */
XDialog* XDialog_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/**
 * @brief      启动模态对话框事件循环（对标 QDialog::exec）。
 * @details    exec 期间无条件应用模态，并同步置 modal 属性为真
 *             （isModal() 为真、windowModality 为 ApplicationModal，
 *             对标 qdialog.cpp:555-556 的 setAttribute(WA_ShowModal,
 *             true)）；返回前恢复 exec 前的 modal 属性与窗口模态
 *             （qdialog.cpp:573）。递归 exec 打印警告并返回 -1；
 *             返回值为 result()（QMessageBox 下为被点标准按钮位值）。
 *             设有 DeleteOnClose 属性时 exec 返回前删除对话框。
 * @param      self 目标控件指针；NULL 返回 0。
 * @return     对话框结果码；递归调用返回 -1。
 */
int XDialog_exec(XDialog* self);
/**
 * @brief      关闭对话框并设置结果码（对标 QDialog::done）。
 * @details    对标 QDialog 的 `virtual void done(int)`（qdialog.h:54）：经
 *             EXDialog_Done 虚槽分派到最派生覆写（XInputDialog 等；未覆写
 *             或虚表缺失时回落本类默认实现），因此 accept()/reject() 与
 *             外部 done 调用都走派生覆写——与 Qt 的虚分派一致。默认实现
 *             隐藏对话框、解除应用模态登记并恢复 open() 临时切换的窗口
 *             模态；随后按结果码发射 accepted()/rejected()，再发射
 *             finished(result)。派生类覆写（实现派生 done 语义）经
 *             `XClass_Parent(XDialog, EXDialog_Done, ...)` 调回本默认实现。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      result 结果码（XDialogCode 或标准按钮位值），经 result()
 *             回读。
 * @return     无返回值。
 */
void XDialog_done(XDialog* self, int result);
/**
 * @brief      以接受方式关闭对话框（对标 QDialog::accept；result=1）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @return     无返回值。
 */
void XDialog_accept(XDialog* self);
/**
 * @brief      以拒绝方式关闭对话框（对标 QDialog::reject；result=0）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @return     无返回值。
 */
void XDialog_reject(XDialog* self);
/**
 * @brief      获取最近一次结果码（对标 QDialog::result）。
 * @param      self 目标对话框；可为 NULL。
 * @return     最近一次 done/accept/reject 写入或 setResult 设置的
 *             结果码；无效时返回 0。
 */
int XDialog_result(const XDialog* self);
/**
 * @brief      设置结果码（对标 QDialog::setResult）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      result 结果码（XDialogCode 或标准按钮位值）。
 * @return     无返回值。
 */
void XDialog_setResult(XDialog* self, int result);
/**
 * @brief      设置模态标志（对标 QDialog::setModal）。
 * @details    置 true 且窗口模态仍为 NonModal 时同步改为应用模态，
 *             使 isModal()/XWidget_isModal() 查询一致；置 false 时
 *             若窗口模态为应用模态则复位为 NonModal 并解除应用模态
 *             登记（对标 Qt 6.8 setAttribute(WA_ShowModal, false) 的
 *             行为：本机实测 setModal(false) 后 windowModality 回到
 *             NonModal）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      modal true 应用模态；false 非模态。
 * @return     无返回值。
 */
void XDialog_setModal(XDialog* self, bool modal);
/**
 * @brief      获取模态标志（对标 QDialog::isModal）。
 * @param      self 目标对话框；可为 NULL。
 * @return     模态返回 true；无效时返回 false。
 */
bool XDialog_isModal(const XDialog* self);
/**
 * @brief      以窗口模态方式显示对话框并立即返回（对标 QDialog::open）。
 * @details    与 Qt 语义一致（qdialog.cpp:509-526）：open 前若
 *             windowModality 不是 WindowModal 则临时改为 WindowModal
 *             （原值记录在 m_resetModalityTo，done/exec 关闭时恢复），
 *             setResult(0) 后 show()，不进入本地事件循环；结果只经
 *             finished/accepted/rejected 回传。**不登记应用模态全局门**：
 *             阻断面由 WindowModal 在册表按 Qt isWindowBlocked 口径给出
 *             ——只阻断父窗链（模态窗的父窗、其祖先及其子窗），模态窗
 *             自身/后代与异根顶层窗不被阻断（旧「应用模态门等价物」
 *             会连异根顶层窗一起堵，已按 Qt 6.8 删除）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @return     无返回值。
 */
void XDialog_open(XDialog* self);
/**
 * @brief      设置尺寸手柄开关（对标 QDialog::setSizeGripEnabled）。
 * @details    开启时真嵌入一个 XSizeGrip 子控件（按 sizeHint 定尺、
 *             贴对话框右下角、raise 并 show，对标 qdialog.cpp:
 *             1019-1049 的 `new QSizeGrip(this)`）；关闭即删除该子
 *             控件。重复开启幂等。裁剪构建（XSIZEGRIP_ON=0）只存位。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      enable true 显示尺寸手柄。
 * @return     无返回值。
 */
void XDialog_setSizeGripEnabled(XDialog* self, bool enable);
/**
 * @brief      查询尺寸手柄开关（对标 QDialog::isSizeGripEnabled）。
 * @details    对标 qdialog.cpp:1008-1015 的 `!!d->resizer`：以手柄
 *             子控件是否存在为准（而非另存布尔位）。
 * @param      self 目标控件指针；传入 NULL 时返回 false。
 * @return     手柄存在返回 true。
 */
bool XDialog_isSizeGripEnabled(const XDialog* self);
/**
 * @brief      返回对话框内容的 CSD 避让顶偏移（像素）。
 * @details    框架自绘窗口装饰（XWindowDecoration，CSD）把标题条画在
 *             客户区顶部，对话框子控件仍从 y≈0 布局时首行内容被条带
 *             遮挡（用户实测：独立顶层消息盒图标半截）。本查询返回装
 *             饰条当前高度作为布局起始避让量（XWindowDecoration_
 *             marginsFor 取值，与 XWindow_frameMargins 同源落盘、条未
 *             承载时按 XTitleBar_defaultHeight 预测；主窗口布局让位
 *             同源先例）。仅对话框自身为独立顶层窗口且被框架装饰时非
 *             零：系统标题栏模式（WM 在客户区外画条）、CSD 抑制
 *             （XWindow_setCsdFrameSuppressed 置位等价——未装饰时保
 *             留边距恒零）及子控件形态对话框一律返回 0，布局零变化。
 *             对标无公开 Qt API：Qt 原生标题栏在窗口框架内由 WM 预
 *             留，QDialog 无需避让；XGui CSD 条带画在客户区内故需此
 *             等价物。派生类（XMessageBox 等）自排布内容时以本值为
 *             计算起点偏移；exec/open/show 时基类对布局挂载的对话框
 *             自动增量改写根布局顶边距、对其余对话框整体下移直接子
 *             控件（消息盒等自管派生类除外）。
 * @param      self 目标对话框；可为 NULL。
 * @return     CSD 激活返回装饰条高；否则返回 0。
 */
int XDialog_decorationTopOffset(const XDialog* self);

/* ==================== 信号 ==================== */

/**
 * @brief      接受信号（真发射；done(result=Accepted)/accept 内发射）。
 * @param      self 目标控件指针。
 * @return     信号标识地址（发射经 XObject_emitSignal）。
 */
void* XDialog_accepted_signal(XDialog* self);
/**
 * @brief      拒绝信号（真发射；done(result=Rejected)/reject 内发射）。
 * @param      self 目标控件指针。
 * @return     信号标识地址（发射经 XObject_emitSignal）。
 */
void* XDialog_rejected_signal(XDialog* self);
/**
 * @brief      完成信号（真发射；done 收口时在 accepted/rejected 之后
 *             发射）。
 * @param      self 目标控件指针。
 * @param      result 本次关闭写入的结果码。
 * @return     信号标识地址（发射经 XObject_emitSignal）。
 */
void* XDialog_finished_signal(XDialog* self, int result);

#endif /* XWIDGET_ON && XDIALOG_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XDIALOG_H */
