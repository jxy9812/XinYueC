/**
 * @file       XEtherCATSlaveObject.h
 * @brief      EtherCAT 从站协议栈的 XObject 包装（定时器驱动的 run + 信号）。
 * @details    [2026-12-14 S13] XEtherCATSlave 是普通 C 结构体（可在单片机
 *             单独包含、不依赖框架对象系统），桌面/服务器集成时由本包装
 *             提供框架习惯用法：
 *             - **同一 run 入口**：定时器到期只是调 XEtherCATSlave_run——
 *               协议层的推进语义不变（无循环、无阻塞）；手工推进（外部
 *               事件循环里直接调 XEtherCATSlave_run）与定时器可混用。
 *             - **信号**：AL 状态切换（stateChanged）、EMCY 受理
 *               （emergencyRaised）、SYNC0/1 脉冲（syncPulse）；过程数据
 *               输出走既有 XEtherCATSlave_setOutputHook 转发（每周期一帧
 *               的数据不适合无参信号，保持借用指针语义）。
 *             - 裸机项目继续用 XEtherCATSlave_*（普通结构体）即可，本文件
 *               依赖 XObject，不进裸机裁剪面。
 *
 *             本文件是产品从站栈包装，不是测试模型（回归夹具见
 *             XEtherCATVirtualSlave）：闭环回归（xethercat_test.c 第 21 节）
 *             用普通结构体 + 主站端到端跑全链路。
 */
#ifndef XETHERCAT_SLAVE_OBJECT_H
#define XETHERCAT_SLAVE_OBJECT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATSlave.h"
#include "XObject.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_OBJECT_ON

XCLASS_DEFINE_BEGING(XEtherCATSlaveObject)
XCLASS_DEFINE_EXTEND_END(XEtherCATSlaveObject, XObject)

/**
 * @brief EtherCAT 从站协议栈对象。
 * @details 成员禁止直接访问，一律经 XEtherCATSlaveObject_* API（测试与
 *          包装内部经 m_slave 使用普通结构体接口）。
 */
typedef struct XEtherCATSlaveObject {
    XObject m_class;            /**< 基类。 */
    XEtherCATSlave m_slave;     /**< 内嵌协议栈（普通结构体，同一 run 入口）。 */
    XTimerId m_runTimer;        /**< run 周期定时器（XTIMER_INVALID_ID = 未启动）。 */
    uint32_t m_runMs;           /**< run 周期（毫秒；0 = 未配置）。 */
} XEtherCATSlaveObject;

/* ==================== 构造/析构 ==================== */

/** @brief 初始化类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XEtherCATSlaveObject_class_init(void);

/**
 * @brief 栈上初始化从站对象。
 * @param obj 实例；不能为 NULL。
 * @param od 对象字典；NULL = 内置软件 ESC 的缺省 ZS-DIO 字典（同
 *        XEtherCATSlave_init 口径）。
 * @param ops 外部 ESC 后端回调；NULL = 内置软件 ESC。
 * @param ctx 外部后端上下文（ops 非空时必须非空）。
 * @return 成功 true；协议栈 init 失败 false（实例已清零）。
 * @note  构造后 run 定时器未启动；AL 状态 INIT。信号与钩子在 init 内接好。
 */
bool XEtherCATSlaveObject_init(XEtherCATSlaveObject* obj, const XEtherCATSlaveOd* od,
                               const XEtherCATSlaveEscOps* ops, void* ctx);

/**
 * @brief 堆上创建从站对象。
 * @return 对象；参数非法/栈 init 失败/分配失败 NULL。
 * @note  释放走框架类析构（仓库约定不自写 _deinit/_delete）：堆形态
 *        XClassDelete((XClass*)obj)、栈形态 XClassDeinit((XClass*)obj)——
 *        两者都经 EXClass_Deinit 虚槽停定时器并释放协议栈队列缓冲。
 */
XEtherCATSlaveObject* XEtherCATSlaveObject_create(const XEtherCATSlaveOd* od,
                                                  const XEtherCATSlaveEscOps* ops,
                                                  void* ctx);

/* ==================== 定时器驱动 ==================== */

/**
 * @brief 启动 run 定时器（事件循环里自动推进协议栈）。
 * @param obj 对象。
 * @param runMs 周期（毫秒；1~1000）。
 * @return 受理 true；已在跑/周期非法 false（不静默改周期）。
 * @note  已在跑时先调 stopRun 再 startRun 换周期。
 */
bool XEtherCATSlaveObject_startRun(XEtherCATSlaveObject* obj, uint32_t runMs);

/** @brief 停止 run 定时器（协议栈状态不变）。 */
void XEtherCATSlaveObject_stopRun(XEtherCATSlaveObject* obj);

/** @brief run 定时器是否在跑。 */
bool XEtherCATSlaveObject_running(const XEtherCATSlaveObject* obj);

/* ==================== 协议栈转发（薄包装，语义同 XEtherCATSlave_*） ==================== */

/** @brief 内嵌协议栈（借用；直接用普通结构体接口的出口）。 */
XEtherCATSlave* XEtherCATSlaveObject_slave(XEtherCATSlaveObject* obj);

/** @brief 改身份四元组（转发 XEtherCATSlave_setIdentity）。 */
void XEtherCATSlaveObject_setIdentity(XEtherCATSlaveObject* obj, uint32_t vendorId,
                                      uint32_t productCode, uint32_t revisionNo,
                                      uint32_t serialNo);

/** @brief 注册应用输出回调（转发 XEtherCATSlave_setOutputHook）。 */
void XEtherCATSlaveObject_setOutputHook(XEtherCATSlaveObject* obj,
                                        XEtherCATSlaveOutputHook hook, void* ctx);

/** @brief 注册注入时间源（转发 XEtherCATSlave_setTimeFn）。 */
void XEtherCATSlaveObject_setTimeFn(XEtherCATSlaveObject* obj,
                                    XEtherCATSlaveTimeFn fn, void* ctx);

/** @brief 应用更新输入过程数据（转发 XEtherCATSlave_setInputs）。 */
bool XEtherCATSlaveObject_setInputs(XEtherCATSlaveObject* obj, const uint8_t* data,
                                    uint32_t len);

/** @brief 压入一条 Emergency（转发 XEtherCATSlave_raiseEmergency）。 */
bool XEtherCATSlaveObject_raiseEmergency(XEtherCATSlaveObject* obj, uint16_t code,
                                         uint8_t reg, const uint8_t* data, uint8_t len);

/** @brief 当前 AL 状态（转发 XEtherCATSlave_state）。 */
XEtherCATState XEtherCATSlaveObject_state(const XEtherCATSlaveObject* obj);

/** @brief 当前 AL 状态码（转发 XEtherCATSlave_stateCode）。 */
uint16_t XEtherCATSlaveObject_stateCode(const XEtherCATSlaveObject* obj);

/* ==================== 信号 ==================== */

/** @brief AL 状态切换信号（参数经 XEtherCATSlaveObject_state 读取）。 */
void* XEtherCATSlaveObject_stateChanged_signal(XEtherCATSlaveObject* obj);

/** @brief EMCY 受理信号（内容经 XEtherCATSlaveObject_slave 的队列接口读取）。 */
void* XEtherCATSlaveObject_emergencyRaised_signal(XEtherCATSlaveObject* obj);

/** @brief SYNC0/SYNC1 脉冲信号（syncIndex 0/1；count 当前惰性计数值）。 */
void* XEtherCATSlaveObject_syncPulse_signal(XEtherCATSlaveObject* obj, uint8_t syncIndex,
                                            uint32_t count);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_OBJECT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_OBJECT_H */
