/**
 * @file       XMessageHandler.h
 * @brief      框架级消息处理器安装设施（对标 Qt 6.8 qInstallMessageHandler +
 *             QtMsgType + QMessageLogContext 的 C 子集）。
 * @details    Qt 原文依据（qtbase v6.8.0）：
 *             - `qlogging.h` 的 `typedef void (*QtMessageHandler)(QtMsgType,
 *               const QMessageLogContext &, const QString &)` 与
 *               `QtMessageHandler qInstallMessageHandler(QtMessageHandler)`；
 *             - `qlogging.cpp` 的 `qt_message_print`（递归防抖：处理器自身再
 *               写日志时不再进入处理器，直接走默认输出）与
 *               `qInstallMessageHandler`（原子换手，返回旧处理器；从未安装
 *               时返回 `qDefaultMessageHandler`，装 NULL 恢复默认）。
 *             - `qerrormessage.cpp:329-338` 的 `QErrorMessage::qtHandler()`
 *               只用到本设施的「安装处理器 + 返回旧处理器」两件事。
 *
 *             QtMsgType 数值（本机 Qt 6.8.0 头文件 + C++ 探针实测
 *             `Debug=0 Warning=1 Critical=2 Fatal=3 Info=4`）：
 *             `QtDebugMsg`/`QtWarningMsg`/`QtCriticalMsg`/`QtFatalMsg`/
 *             `QtInfoMsg`，本库逐值对齐（info 在 6.x 里排在 fatal 之后）。
 *
 *             与 Qt 的既定差异（简化口径，均在下文逐条登记）：
 *             ① **本库的处理器是旁路观察者，不接管默认输出**：框架日志出口
 *                （XPrintf 家族）先写完原输出，再调用 `XMessageHandler_notify`
 *                镜像一份；Qt 里安装处理器即替换默认 stderr 输出。这是按
 *                本项目「默认行为零变化」的要求裁定的有意差异。
 *             ② **不实现消息模式（qSetMessagePattern/%{...}）与日志类别过滤**
 *                （QLoggingCategory）：`m_category` 字段保留并填 "default"，
 *                过滤策略由处理器自行决定。
 *             ③ **Fatal 不 abort**：Qt 的 `qt_message_output` 在处理器之后
 *                `qAbort()`；本库 XPrintf 家族是通用输出设施，任何路径都不
 *                能安全地终止进程，故 `XMessageHandlerType_Fatal` 只派发不
 *                中止（有意差异，测试断言「不崩」）。
 *             ④ **userData 不进处理器签名**（签名固定为
 *                `(type, context, message)`）：安装时登记的上下文经
 *                `XMessageHandler_userData()` 读取；转发链（QErrorMessage
 *                的 qtHandler）用 `XMessageHandler_invoke` 显式携带原处理器
 *                的 userData，避免「当前已装处理器」与「正在执行的处理器」
 *                上下文混淆。
 *             ⑤ **默认出口沿用框架原路径**：未装处理器时
 *                XMessageHandler_dispatch 回落 `XPrintf("%s", message)`
 *                （stdout、消息原样、不追加换行）；Qt 的默认处理器是
 *                stderr + 末尾换行 + 消息模式（qlogging.cpp:1974-1984）。
 *                本库「既有出口行为逐字不变」优先于这一点。
 *             ⑥ **install 从未安装时返回 NULL**：Qt 的
 *                `qInstallMessageHandler` 在上一次处理器为空时返回
 *                `qDefaultMessageHandler`（qlogging.cpp:2338-2345）；本库没有
 *                可返回的默认处理器函数（默认行为由 XPrintf 原路径承担），
 *                故 NULL 就表示「无处理器」。需要还原时把 NULL 再装回去即可。
 *             ⑦ **既有出口的镜像保留原文**：XPrintf/XPrintf_3/XPrintf_string
 *                派发的是整段格式化结果（**含尾换行**，与写出的字节一致）；
 *                XPrintf_context 派发的是消息正文（无 [FILE:...] 装饰、无尾
 *                换行，文件/行号在 context 里）。Qt 的 qDebug 消息本身不带
 *                尾换行。
 *
 * @note       模块总开关：无（与 XPrintf 同口径，恒编入 XCore）。
 * @note       线程模型：安装/卸载与「已安装时的成对读取」经全局互斥锁保护
 *             （首次使用时懒创建，与 XSignalSlot 全局连接锁同款），可跨线程
 *             调用；未安装处理器时读路径只做一次原子标志读、不加锁（默认
 *             日志路径零开销）。处理器回调本身可能在多个线程并发执行，
 *             **必须可重入**（Qt 同口径）。处理器内再写日志由 TLS 重入深度
 *             闸拦下，不会无限递归。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XMESSAGEHANDLER_H
#define XMESSAGEHANDLER_H
#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XTypes.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief 消息类型（数值逐值对齐 Qt 6.8 QtMsgType）。
 * @note  Qt 6.x 的排列是 Debug=0/Warning=1/Critical=2/Fatal=3/Info=4
 *        （info 在 fatal 之后；Qt 5 里 info 在 warning 之前）——本机
 *        Qt 6.8.0 探针实测值，改序会破坏与 Qt 的数值对齐。
 */
typedef enum XMessageHandlerType
{
    XMessageHandlerType_Debug = 0,    /**< 对标 QtDebugMsg。 */
    XMessageHandlerType_Warning = 1,  /**< 对标 QtWarningMsg。 */
    XMessageHandlerType_Critical = 2, /**< 对标 QtCriticalMsg。 */
    XMessageHandlerType_Fatal = 3,    /**< 对标 QtFatalMsg（本库不 abort，见文件头差异③）。 */
    XMessageHandlerType_Info = 4      /**< 对标 QtInfoMsg。 */
} XMessageHandlerType;

/**
 * @brief 消息上下文（对标 QMessageLogContext 的取值子集）。
 * @details 字段顺序与 Qt 6.8 `QMessageLogContext` 一致（version/line/file/
 *          function/category），便于逐字段比对；字符串均为**借用**，只在
 *          回调执行期间有效，处理器不得保存。
 */
typedef struct XMessageHandlerContext
{
    int m_version;         /**< 结构版本；缺省 XMESSAGEHANDLER_CONTEXT_VERSION（Qt 为 2）。 */
    int m_line;            /**< 源代码行号；0 表示未知。 */
    const char* m_file;    /**< 源文件（UTF-8，借用）；NULL 表示未知。 */
    const char* m_function;/**< 函数名（UTF-8，借用）；NULL 表示未知。 */
    const char* m_category;/**< 日志类别（UTF-8，借用）；NULL 表示未分类。 */
} XMessageHandlerContext;

/** @brief QMessageLogContext::CurrentVersion 的等价位。 */
#define XMESSAGEHANDLER_CONTEXT_VERSION 2

/**
 * @brief 初始化消息上下文。
 * @param ctx 目标上下文；NULL 时无操作。
 * @param file 源文件（UTF-8，借用）；可为 NULL。
 * @param line 行号；0 表示未知。
 * @param function 函数名（UTF-8，借用）；可为 NULL。
 * @param category 类别名（UTF-8，借用）；可为 NULL。
 * @note version 固定填 XMESSAGEHANDLER_CONTEXT_VERSION。
 */
void XMessageHandlerContext_init(XMessageHandlerContext* ctx, const char* file,
                                 int line, const char* function,
                                 const char* category);

/**
 * @brief 消息处理器签名（对标 QtMessageHandler；context 可为 NULL）。
 * @param type 消息类型。
 * @param context 消息上下文；NULL 表示无上下文信息。
 * @param message 消息文本（UTF-8，**借用**，回调返回后失效）。
 */
typedef void (*XMessageHandlerFn)(XMessageHandlerType type,
                                  const XMessageHandlerContext* context,
                                  const char* message);

/**
 * @brief 安装消息处理器（对标 qInstallMessageHandler）。
 * @details 原子换手：处理器指针与 userData 成对更新（全局锁保护）。安装
 *          NULL 恢复默认行为（本库默认行为 = 不通知任何处理器，原输出路径
 *          本就存在，见文件头差异①）。
 * @param handler 新处理器；NULL 表示卸载（恢复默认）。
 * @param userData 与处理器绑定的调用方上下文；处理器内用
 *        XMessageHandler_userData() 读取；不由本模块释放。
 * @return 返回**安装前**的处理器；从未安装（或已卸载）返回 NULL。
 * @note  handler 非 NULL 时 userData 才会被记录；handler 为 NULL 时忽略
 *        userData 并清空。
 */
XMessageHandlerFn XMessageHandler_install(XMessageHandlerFn handler,
                                          void* userData);

/**
 * @brief 安装处理器并**原子回填**安装前的 userData（install 的成对变体）。
 * @details 与 XMessageHandler_install 完全同语义；区别是旧「处理器 + 上下文」
 *          在**同一临界区**内读出并回填到 *previousUserData，调用方因此可以
 *          完整保存并还原上一代安装（Qt 的 qInstallMessageHandler 只返回函数
 *          指针，userData 是本库扩展，故另给这条成对入口）。
 * @param handler 新处理器；NULL 表示卸载。
 * @param userData 与处理器绑定的上下文；不由本模块释放。
 * @param previousUserData 输出安装前的上下文；可为 NULL（不接收）。安装前
 *        没有处理器时写 NULL。
 * @return 安装前的处理器；从未安装返回 NULL（文件头差异⑥）。
 */
XMessageHandlerFn XMessageHandler_install_2(XMessageHandlerFn handler,
                                            void* userData,
                                            void** previousUserData);

/**
 * @brief 当前已安装的处理器（未安装返回 NULL）。
 * @return 借用函数指针；无需释放。
 */
XMessageHandlerFn XMessageHandler_handler(void);

/**
 * @brief 当前正在执行的处理器所绑定的 userData。
 * @details 处理器回调内始终返回**该处理器安装时**登记的上下文（转发链里
 *          由 XMessageHandler_invoke 切换）；回调之外返回当前已安装处理器
 *          的上下文。未安装返回 NULL。
 * @return 借用指针；不由本模块释放。
 */
void* XMessageHandler_userData(void);

/**
 * @brief 格式化并派发一条消息（对标 qDebug/qWarning/... 的 C 等价位）。
 * @details 未安装处理器时**回落默认输出**（经 XPrintf 原样打印消息文本），
 *          安装后以处理器为出口（此时不再额外打印——与 Qt 的
 *          「处理器接管输出」一致）。注意：框架既有出口（XPrintf 家族）
 *          走的是 notify 镜像，不经过本函数。
 * @param type 消息类型。
 * @param format printf 风格格式串（UTF-8）；NULL 时无操作。
 * @param ... 与 format 匹配的可变参数。
 * @note Fatal 不 abort（文件头差异③）。
 */
void XMessageHandler_dispatch(XMessageHandlerType type, const char* format, ...);

/**
 * @brief 派发一条已格式化消息（带上下文；对标 qt_message_output）。
 * @details 语义同 XMessageHandler_dispatch：有处理器走处理器，无处理器回落
 *          默认输出（XPrintf 打印 message）。
 * @param type 消息类型。
 * @param context 消息上下文；可为 NULL。
 * @param message 已格式化消息（UTF-8）；NULL 时无操作。
 */
void XMessageHandler_dispatchText(XMessageHandlerType type,
                                  const XMessageHandlerContext* context,
                                  const char* message);

/**
 * @brief 旁路通知处理器（框架既有日志出口镜像专用）。
 * @details 只调用已安装处理器，**绝不产生默认输出**；未安装处理器时是
 *          no-op。框架出口（XPrintf 家族）在写完原输出后调用本函数，因此
 *          不会出现「原输出 + 默认输出」双份。
 * @param type 消息类型。
 * @param context 消息上下文；可为 NULL。
 * @param message 已格式化消息（UTF-8）；NULL 时无操作。
 * @note 处理器内部再写日志时本函数静默返回（TLS 重入闸，对标 Qt
 *       qt_message_print 的 grabMessageHandler）。
 */
void XMessageHandler_notify(XMessageHandlerType type,
                            const XMessageHandlerContext* context,
                            const char* message);

/**
 * @brief 以指定处理器与其 userData 调用一次（处理器链转发专用）。
 * @details 对标 qerrormessage.cpp jump 里的 qScopeGuard
 *          （originalMessageHandler(t, context, m)）：转发链（如
 *          XErrorMessage_qtHandler）用它把消息继续交给安装前的处理器。
 *          调用期间 XMessageHandler_userData() 返回 userData（而不是当前
 *          已安装处理器的上下文）。
 * @param handler 目标处理器；NULL 时无操作。
 * @param userData 目标处理器的上下文；可为 NULL。
 * @param type 消息类型。
 * @param context 消息上下文；可为 NULL。
 * @param message 消息文本（UTF-8）；NULL 时无操作。
 */
void XMessageHandler_invoke(XMessageHandlerFn handler, void* userData,
                            XMessageHandlerType type,
                            const XMessageHandlerContext* context,
                            const char* message);

/**
 * @brief 消息类型的模式名（对标 qFormatLogMessage 的 %{type}）。
 * @param type 消息类型。
 * @return 静态字符串："debug"/"warning"/"critical"/"fatal"/"info"；
 *         越界返回 "unknown"。禁止释放。
 */
const char* XMessageHandlerType_name(XMessageHandlerType type);

#ifdef __cplusplus
}
#endif
#endif
