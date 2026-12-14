/**
 * @file       XButtonGroup.c
 * @brief      按钮分组控件实现（对标 Qt 6.8 QButtonGroup 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XButtonGroup.h"
#include "XMemory.h"
#include "XVarList.h"
#include "XGuiConfig.h"
#include "XVector.h" /* XVector_Create/size_base（防 C4013 隐式声明，64 位指针截断）。 */

#include "XAlgorithm.h"
#if XABSTRACTBUTTON_ON && XBUTTONGROUP_ON

/* ==================== 内部工具 ==================== */

/** @brief 发射带按钮参数的信号（无连接时释放参数，防泄漏）。 */
static void xbgroup_emitButton(XButtonGroup* self, size_t signal,
                               XAbstractButton* button)
{
    XVarList* args = XVarList_Create(XVar(XAbstractButton*, button));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 发射带 id 参数的信号。 */
static void xbgroup_emitId(XButtonGroup* self, size_t signal, int id)
{
    XVarList* args = XVarList_Create(XVar(int, id));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 发射带 (按钮, 选中) 参数的信号。 */
static void xbgroup_emitButtonToggled(XButtonGroup* self, size_t signal,
                                      XAbstractButton* button, bool checked)
{
    XVarList* args = XVarList_Create(XVar(XAbstractButton*, button),
                                     XVar(bool, checked));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 发射带 (id, 选中) 参数的信号。 */
static void xbgroup_emitIdToggled(XButtonGroup* self, size_t signal,
                                  int id, bool checked)
{
    XVarList* args = XVarList_Create(XVar(int, id), XVar(bool, checked));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 成员索引；非成员返回 -1。 */
static int xbgroup_indexOf(const XButtonGroup* self,
                           const XAbstractButton* button)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_buttons || !button) return -1;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        if (item && *item == button) return (int)i;
    }
    return -1;
}

/** @brief 互斥：选中某按钮时取消其它成员选中（exclusive 语义）。 */
static void xbgroup_applyExclusive(XButtonGroup* self,
                                   XAbstractButton* checked)
{
    int64_t i;
    int64_t n;
    if (!self->m_exclusive || !self->m_buttons) return;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        if (item && *item && *item != checked &&
            XAbstractButton_isChecked(*item))
            XAbstractButton_setChecked(*item, false);
    }
}

/** @brief 非成员旁表：按按钮查下标；未登记返回 -1。 */
static int64_t xbgroup_orphanIndexOfButton(const XButtonGroup* self,
                                           const XAbstractButton* button)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_orphanButtons || !button) return -1;
    n = XVector_size_base((const XContainer*)self->m_orphanButtons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_orphanButtons, i);
        if (item && *item == button) return i;
    }
    return -1;
}

/** @brief 非成员旁表条目随按钮销毁清理（见 setId 的说明）。
 *  @note  销毁监视连接挂在**组对象**上（接收者=组、发送者=按钮）：destroyed
 *         发射帧内只按发送者指针摘表、不解引用按钮；按钮的信号槽表随其
 *         析构释放，故此处无需断连。 */
static void xbgroup_orphanDestroyedSlot(XObject* receiver, XVarList* args)
{
    XButtonGroup* self = (XButtonGroup*)receiver;
    XObject* sender;
    int64_t index;
    (void)args;
    if (!self || !self->m_orphanButtons || !self->m_orphanIds) return;
    sender = XObject_sender(receiver);
    if (!sender) return;
    index = xbgroup_orphanIndexOfButton(self, (XAbstractButton*)sender);
    if (index < 0) return;
    XVector_remove_base(self->m_orphanButtons, index, 1);
    XVector_remove_base(self->m_orphanIds, index, 1);
}

/** @brief 删除按钮的非成员旁表条目并断开销毁监视；无条目返回 false。
 *  @details 对标 Qt `d->mapping[button] = id` 的**按键覆盖**语义
 *           （qbuttongroup.cpp:220、292）：按钮登记为成员时旧条目被覆写。 */
static bool xbgroup_orphanRemove(XButtonGroup* self, XAbstractButton* button)
{
    int64_t index = xbgroup_orphanIndexOfButton(self, button);
    if (index < 0) return false;
    XObject_disconnect((XObject*)button, XSignal(XObject_destroyed_signal),
                       (XObject*)self, xbgroup_orphanDestroyedSlot);
    XVector_remove_base(self->m_orphanButtons, index, 1);
    XVector_remove_base(self->m_orphanIds, index, 1);
    return true;
}

/** @brief 重新查找 tracked 选中按钮（先声明：toggled 桥槽取消分支要用，
 *         定义见 removeButton 前）。 */
static void xbgroup_detectChecked(XButtonGroup* self,
                                  XAbstractButton* removed);

/* ==================== 成员按钮桥接（C 语言的 per-button 闭包等价物） ==================== */

XCLASS_DEFINE_BEGING(XBGroupBridge)
XCLASS_DEFINE_EXTEND_END(XBGroupBridge, XObject)

typedef struct XBGroupBridge
{
    XObject m_base;                /**< 基类成员；必须是第一个。 */
    XButtonGroup* m_group;         /**< 所属组（借用）。 */
    XAbstractButton* m_button;     /**< 桥接的成员按钮（借用）。 */
    bool m_buttonDead;             /**< 按钮已销毁（跳过断连）。 */
    bool m_groupDead;              /**< 组已析构/正在析构（destroyed 槽只断连）。 */
} XBGroupBridge;

static XVtable* XBGroupBridge_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XBGroupBridge)
    XVTABLE_INHERIT_XCLASS(XObject);
    return XVTABLE_DEFAULT;
}

static void xbgroup_bridgeClickedSlot(XObject* receiver, XVarList* args);
static void xbgroup_bridgePressedSlot(XObject* receiver, XVarList* args);
static void xbgroup_bridgeReleasedSlot(XObject* receiver, XVarList* args);
static void xbgroup_bridgeToggledSlot(XObject* receiver, XVarList* args);
static void xbgroup_bridgeDestroyedSlot(XObject* receiver, XVarList* args);

static XBGroupBridge* xbgroup_bridgeCreate(XButtonGroup* group,
                                           XAbstractButton* button)
{
    XBGroupBridge* bridge =
        (XBGroupBridge*)XMemory_malloc(sizeof(*bridge),
                                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!bridge) return NULL;
    XMemset(bridge, 0, sizeof(*bridge));
    XObject_init(&bridge->m_base);
    XClassSetVtable(bridge, XBGroupBridge);
    Set_Class_Memory(bridge, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(bridge, true);
    bridge->m_group = group;
    bridge->m_button = button;
    return bridge;
}

/* @param deferred true=事件循环归还后回收（运行期路径：桥挂在
 *        clicked/destroyed 的 Direct 发射链上，槽内同步删会在发射帧
 *        返回途中释放结构体造成 UAF）；false=立即回收（仅限析构路径）。 */
static void xbgroup_bridgeDestroyDeferred(XBGroupBridge* bridge, bool deferred)
{
    if (!bridge) return;
    if (bridge->m_buttonDead && !deferred) {
        /* 按钮已销毁：其连接表随之消亡，直接删除桥。 */
        XClassDelete((XClass*)bridge);
        return;
    }
    /* 桥销毁前必须断开按钮侧连接，避免按钮信号访问已释放的桥。 */
    XObject_disconnect((XObject*)bridge->m_button,
                         XSignal(XAbstractButton_clicked_signal),
                         (XObject*)bridge, xbgroup_bridgeClickedSlot);
    XObject_disconnect((XObject*)bridge->m_button,
                         XSignal(XAbstractButton_pressed_signal),
                         (XObject*)bridge, xbgroup_bridgePressedSlot);
    XObject_disconnect((XObject*)bridge->m_button,
                         XSignal(XAbstractButton_released_signal),
                         (XObject*)bridge, xbgroup_bridgeReleasedSlot);
    XObject_disconnect((XObject*)bridge->m_button,
                         XSignal(XAbstractButton_toggled_signal),
                         (XObject*)bridge, xbgroup_bridgeToggledSlot);
    /* [UAF 根修 2026-10-19] 按钮侧 destroyed 连接也须在此断开：桥析构
       时遍历 bindSignalList，若残留该连接（发送者=按钮已析构 → 连接
       对象已随其连接表释放）即读悬垂指针（实测崩点 XSignalSlot.c:98
       读 conn->signal，AV c0000005）。按钮已亡时该连接已由按钮自身的
       信号槽析构摘除（不可再对其调 disconnect），故按 m_buttonDead 闸控。 */
    if (!bridge->m_buttonDead && bridge->m_button) {
        XObject_disconnect((XObject*)bridge->m_button,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)bridge, xbgroup_bridgeDestroyedSlot);
    }
    if (deferred)
        XObject_deleteLater((XObject*)bridge);
    else
        XClassDelete((XClass*)bridge);
}

/** @brief toggled 转发：维护 checkedButton/checkedId、互斥、发射信号。 */
static void xbgroup_bridgeToggledSlot(XObject* receiver, XVarList* args)
{
    XBGroupBridge* bridge = (XBGroupBridge*)receiver;
    XButtonGroup* self;
    XAbstractButton* button;
    int id;
    if (!bridge || !bridge->m_group || !bridge->m_button || !args) return;
    self = bridge->m_group;
    button = bridge->m_button;
    XVarList_args_1(args, bool, checked);
    id = XButtonGroup_id(self, button);
    if (checked) {
        /* 先转移组内 tracked 选中按钮，再互斥取消其余成员：setChecked
           的反选守卫只保护 tracked 按钮，次序颠倒会使取消被拒（对标
           Qt notifyChecked 先更新 checkedButton 再反选前一个）。 */
        self->m_checkedButton = button;
        xbgroup_applyExclusive(self, button);
    } else if (self->m_checkedButton == button) {
        /* 对标 QAbstractButton::setChecked(false)（qabstractbutton.cpp:
           593-599：`if (!checked && d->queryCheckedButton() == this)` 且组
           非互斥时 `d->group->d_func()->detectCheckedButton();`）：
           detectCheckedButton（qbuttongroup.cpp:11-23）跳过刚取消者，
           回落**第一个仍选中**的成员；互斥组在 detect 里直接落空。
           旧实现直接置 NULL ⇒ 非互斥组多选后取消 tracked 会把
           checkedButton/checkedId 丢空（回归锁见对齐测试）。 */
        xbgroup_detectChecked(self, button);
    }
    /* Qt 6.8 qabstractbutton.cpp:425-428（QAbstractButtonPrivate::emitToggled）：
       先 `emit group->idToggled(id, checked)`，再 `emit group->buttonToggled(button,
       checked)`——四对 id/button 信号统一 **id 先**（本机 Qt 探针同口径）。 */
    xbgroup_emitIdToggled(self, (size_t)XButtonGroup_idToggled_signal,
                          id, checked);
    xbgroup_emitButtonToggled(self,
        (size_t)XButtonGroup_buttonToggled_signal, button, checked);
}

/** @brief clicked 转发。 */
static void xbgroup_bridgeClickedSlot(XObject* receiver, XVarList* args)
{
    XBGroupBridge* bridge = (XBGroupBridge*)receiver;
    XButtonGroup* self;
    XAbstractButton* button;
    if (!bridge || !bridge->m_group || !bridge->m_button || !args) return;
    self = bridge->m_group;
    button = bridge->m_button;
    /* Qt 6.8 qabstractbutton.cpp:383-386（emitClicked）：idClicked 先、
       buttonClicked 后（先 `emit group->idClicked(id)` 再
       `emit group->buttonClicked(button)`）。 */
    xbgroup_emitId(self, (size_t)XButtonGroup_idClicked_signal,
                   XButtonGroup_id(self, button));
    xbgroup_emitButton(self, (size_t)XButtonGroup_buttonClicked_signal,
                       button);
}

/** @brief pressed 转发。 */
static void xbgroup_bridgePressedSlot(XObject* receiver, XVarList* args)
{
    XBGroupBridge* bridge = (XBGroupBridge*)receiver;
    XButtonGroup* self;
    XAbstractButton* button;
    if (!bridge || !bridge->m_group || !bridge->m_button || !args) return;
    self = bridge->m_group;
    button = bridge->m_button;
    /* Qt 6.8 qabstractbutton.cpp:397-400（emitPressed）：idPressed 先、
       buttonPressed 后。 */
    xbgroup_emitId(self, (size_t)XButtonGroup_idPressed_signal,
                   XButtonGroup_id(self, button));
    xbgroup_emitButton(self, (size_t)XButtonGroup_buttonPressed_signal,
                       button);
}

/** @brief released 转发。 */
static void xbgroup_bridgeReleasedSlot(XObject* receiver, XVarList* args)
{
    XBGroupBridge* bridge = (XBGroupBridge*)receiver;
    XButtonGroup* self;
    XAbstractButton* button;
    if (!bridge || !bridge->m_group || !bridge->m_button || !args) return;
    self = bridge->m_group;
    button = bridge->m_button;
    /* Qt 6.8 qabstractbutton.cpp:411-414（emitReleased）：idReleased 先、
       buttonReleased 后。 */
    xbgroup_emitId(self, (size_t)XButtonGroup_idReleased_signal,
                   XButtonGroup_id(self, button));
    xbgroup_emitButton(self, (size_t)XButtonGroup_buttonReleased_signal,
                       button);
}

/** @brief 按钮 destroyed 转发：按钮先于组销毁时自动移除成员并删桥
 *         （按钮连接表已随对象消亡，跳过断连直接删桥）。
 * @note   本槽也挂在组对象自身的 destroyed 上（组析构时按钮尚未销毁、
 *         其连接表仍活，需显式断连防二次入槽）：组析构先于按钮时，
 *         m_groupDead 已置位，槽内仅断连不触碰组数据。 */
static void xbgroup_bridgeDestroyedSlot(XObject* receiver, XVarList* args)
{
    XBGroupBridge* bridge = (XBGroupBridge*)receiver;
    XButtonGroup* self;
    XAbstractButton* button;
    int64_t i;
    int64_t n;
    int index = -1;
    if (!bridge || !bridge->m_group) return;
    /* 识别发射者：args 携带发送者（组或按钮）。经 XObject_currentSender
       判定，组亡窗口期内两分支都不触碰组侧数据。 */
    {
        XObject* sender = XObject_sender(receiver);
        if (sender == (XObject*)bridge->m_group) {
            /* 组亡发射帧：组内存此刻仍存。置亡标记 + 断开按钮侧
               destroyed 连接，此后按钮后亡不再进本槽。 */
            bridge->m_groupDead = true;
            XObject_disconnect((XObject*)bridge->m_button,
                                 XSignal(XObject_destroyed_signal),
                                 (XObject*)bridge,
                                 xbgroup_bridgeDestroyedSlot);
            return;
        }
    }
    if (bridge->m_groupDead) {
        /* 组已析构：组侧数据不可访问；桥随组析构流程回收，
           此处只断开与按钮的连接，防按钮后亡时再次触发本槽。 */
        XObject_disconnect((XObject*)bridge->m_button,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)bridge,
                             xbgroup_bridgeDestroyedSlot);
        return;
    }
    self = bridge->m_group;
    bridge->m_buttonDead = true;
    button = bridge->m_button;
    if (!self->m_bridges) return;
    n = XVector_size_base((const XContainer*)self->m_bridges);
    for (i = 0; i < n; ++i) {
        XBGroupBridge** bp =
            (XBGroupBridge**)XVector_at_base(self->m_bridges, i);
        if (bp && *bp == bridge) {
            index = (int)i;
            break;
        }
    }
    if (index >= 0) {
        int id = -1;
        if (self->m_ids) {
            int* pid = (int*)XVector_at_base(self->m_ids, index);
            if (pid) id = *pid;
        }
        /* 对标 ~QAbstractButton（qabstractbutton.cpp:446-453）→
           QButtonGroup::removeButton（qbuttongroup.cpp:232-243）：成员销毁
           等价于 removeButton —— 若销毁的是 tracked 选中成员，先在成员表
           完整时 detectCheckedButton 回落（互斥组落空，非互斥组取第一个
           仍选中的其它成员），再摘除成员。旧实现直接置 NULL ⇒ 非互斥组
           多选后销毁 tracked 成员会把 checkedButton/checkedId 丢空。 */
        if (self->m_checkedButton == button)
            xbgroup_detectChecked(self, button);
        if (self->m_buttons)
            XVector_remove_base(self->m_buttons, index, 1);
        if (self->m_ids)
            XVector_remove_base(self->m_ids, index, 1);
        XVector_remove_base(self->m_bridges, index, 1);
        /* 本槽运行在按钮 destroyed 发射帧上；延迟回收桥。 */
        XObject_deleteLater((XObject*)bridge);
    }
}

/** @brief 为成员按钮创建桥并连接四类信号。 */
static XBGroupBridge* xbgroup_connectButton(XButtonGroup* self,
                                            XAbstractButton* button)
{
    XBGroupBridge* bridge = xbgroup_bridgeCreate(self, button);
    if (!bridge) return NULL;
    XObject_connect((XObject*)button,
                      XSignal(XAbstractButton_clicked_signal),
                      (XObject*)bridge, xbgroup_bridgeClickedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      XSignal(XAbstractButton_pressed_signal),
                      (XObject*)bridge, xbgroup_bridgePressedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      XSignal(XAbstractButton_released_signal),
                      (XObject*)bridge, xbgroup_bridgeReleasedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      XSignal(XAbstractButton_toggled_signal),
                      (XObject*)bridge, xbgroup_bridgeToggledSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      XSignal(XObject_destroyed_signal),
                      (XObject*)bridge, xbgroup_bridgeDestroyedSlot,
                      XConnectionType_Direct);
    /* [UAF 根修 2026-10-19] 原实现此处还把「组自身 destroyed」接入本槽
       （6 条连接），桥析构只断 4 条 → 残留两条 destroyed 连接：组析构
       时组侧那条的发送者连接表已随组析构释放，桥再遍历 bindSignalList
       即读已释放的 XConnection（实测崩点 XSignalSlot.c:98 读
       conn->signal，AV c0000005）。「组先亡、按钮后亡」窗口期改由组
       析构侧统一处理（VX_buttonGroup_deinit 先断各桥的按钮侧
       destroyed 连接），不再需要组→桥这条连接。 */
    return bridge;
}

/* ==================== 生命周期与虚表 ==================== */

/** @brief 析构：释放成员/ID 数组（按钮本身不归组所有）。
 *  @note  析构前必须把各成员按钮的 group 承载清空（对标
 *         qbuttongroup.cpp:99-103 `~QButtonGroup` 逐成员
 *         `group = nullptr`）：组释放后按钮仍存活时，
 *         XAbstractButton_group() 不得返回悬垂指针，
 *         XAbstractButton 的独占判定也不得解引用已释放的组。 */
static void VX_buttonGroup_deinit(XButtonGroup* self)
{
    if (!self) return;
    /* 先置组亡标记：后续回收桥/基类析构发射 destroyed 时，桥槽据此
       停止访问组侧数据（按钮销毁顺序不受组控制）。 */
    if (self->m_bridges) {
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_bridges);
        for (i = 0; i < n; ++i) {
            XBGroupBridge** bp =
                (XBGroupBridge**)XVector_at_base(self->m_bridges, i);
            if (bp && *bp) (*bp)->m_groupDead = true;
        }
    }
    if (self->m_buttons) {
        /* 对标 Qt ~QButtonGroup：成员按钮的 group 承载复位（此后
           group() 返回 NULL，不再指向已释放的组）。 */
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_buttons);
        for (i = 0; i < n; ++i) {
            XAbstractButton** bp =
                (XAbstractButton**)XVector_at_base(self->m_buttons, i);
            if (bp && *bp && (*bp)->m_group == (void*)self)
                (*bp)->m_group = NULL;
        }
        XClassDelete(self->m_buttons);
        self->m_buttons = NULL;
    }
    if (self->m_ids) {
        XClassDelete(self->m_ids);
        self->m_ids = NULL;
    }
    /* 非成员 setId 旁表：先断开各按钮的销毁监视再释放（组亡后按钮仍存活时
       不得再回调本组）。 */
    if (self->m_orphanButtons) {
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_orphanButtons);
        for (i = 0; i < n; ++i) {
            XAbstractButton** bp =
                (XAbstractButton**)XVector_at_base(self->m_orphanButtons, i);
            if (bp && *bp)
                XObject_disconnect((XObject*)*bp,
                                     XSignal(XObject_destroyed_signal),
                                     (XObject*)self,
                                     xbgroup_orphanDestroyedSlot);
        }
        XClassDelete(self->m_orphanButtons);
        self->m_orphanButtons = NULL;
    }
    if (self->m_orphanIds) {
        XClassDelete(self->m_orphanIds);
        self->m_orphanIds = NULL;
    }
    if (self->m_bridges) {
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_bridges);
        for (i = 0; i < n; ++i) {
            XBGroupBridge** bp =
                (XBGroupBridge**)XVector_at_base(self->m_bridges, i);
            if (bp && *bp)
                xbgroup_bridgeDestroyDeferred(*bp, false);
        }
        XClassDelete(self->m_bridges);
        self->m_bridges = NULL;
    }
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XButtonGroup_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XButtonGroup)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_buttonGroup_deinit);
    return XVTABLE_DEFAULT;
}

void XButtonGroup_init(XButtonGroup* self, XObject* parent)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    if (parent)
        XObject_setParent((XObject*)self, parent);
    XClassSetVtable(self, XButtonGroup);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_exclusive = true;
    self->m_checkedButton = NULL;
    self->m_buttons = XVector_Create(XAbstractButton*);
    self->m_ids = XVector_Create(int);
    self->m_bridges = XVector_Create(XBGroupBridge*);
    /* 非成员 setId 旁路映射（Qt d->mapping 的非成员部分，见结构体注释）。 */
    self->m_orphanButtons = XVector_Create(XAbstractButton*);
    self->m_orphanIds = XVector_Create(int);
}

XButtonGroup* XButtonGroup_create_ex(XMemoryType memory, XObject* parent)
{
    XButtonGroup* self = (XButtonGroup*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XButtonGroup_init(self, parent);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 成员与属性 ==================== */

bool XButtonGroup_exclusive(const XButtonGroup* self)
{
    return self ? self->m_exclusive : false;
}

void XButtonGroup_setExclusive(XButtonGroup* self, bool exclusive)
{
    if (!self) return;
    self->m_exclusive = exclusive;
}

/* P2-46：XButtonGroup_isExclusive 本体已删——Qt 只有 exclusive()（没有
 * isExclusive）；旧名在头文件降为过渡别名（主线程终轮删除），既有
 * 5 处调用零破坏。 */

void XButtonGroup_addButton(XButtonGroup* self, XAbstractButton* button,
                            int id)
{
    int nextId;
    if (!self || !button || !self->m_buttons || !self->m_ids) return;
    /* 对标 QButtonGroup::addButton（qbuttongroup.cpp:206-227）：
     *   `if (QButtonGroup *previous = button->d_func()->group)
     *        previous->removeButton(button);`
     * 重复登记**先摘除再按新映射追加**：旧 id 映射释放，自动 id 重新分配
     * （本机 Qt 6.8 探针：组内仅 p(id=5) 时 addButton(p) → 重登记先摘除
     * ⇒ 映射清空 ⇒ id(p)==-2、button(5)==nullptr、成员数仍 1）。旧实现
     * 直接忽略重复登记（gaps 207）。 */
    if (xbgroup_indexOf(self, button) >= 0)
        XButtonGroup_removeButton(self, button);
    /* 对标 Qt：按钮已属于其它组时先从原组整体摘除（原组桥断连、成员/id
       表移除、tracked 选中复位，按钮 group() 承载随 removeButton 清空），
       再登记进本组。 */
    {
        XButtonGroup* previous =
            (XButtonGroup*)XAbstractButton_group(button);
        if (previous && previous != self)
            XButtonGroup_removeButton(previous, button);
    }
    /* 仅 id == -1 自动分配；其余负值（含 -2）按显式 id 原样写入，与 Qt
     * 6.8.3 同式（qbuttongroup.cpp:213-221）：
     *   `if (id == -1) {
     *        const auto it = std::min_element(d->mapping.cbegin(), d->mapping.cend());
     *        if (it == d->mapping.cend()) d->mapping[button] = -2;
     *        else d->mapping[button] = (*it >= 0) ? -2 : (*it - 1);
     *    } else {
     *        d->mapping[button] = id;
     *    }`
     * ⇒ addButton(b, -2) 登记 -2（旧实现 `id < 0` 一律自动：已有映射
     *   {o:-5} 时会错给 -6）。自动分配口径：无映射 → -2；映射最小值 >= 0
     *   → -2；映射最小值 < 0 → min-1。这是**按映射最小值**推进，不是
     *   「找第一个空负号」——两法在无洞映射上一致（-2、-3…），有洞时仍取
     *   min-1（本机 Qt 6.8 探针：组内 {5} → 自动 4；{5,4} → 自动 3）。
     *   **映射全为非负时同样给 -2**（组内 {10} → -2），不是 -1/9 之类——
     *   Qt 文档「自动 id 为负、从 -2 起」即由此而来。旧注释写成「与 Qt 的
     *   唯一差异：映射全非负时 Qt 给非负 id（{10}→9）」，与原文相反
     *   （行为本就一致，只是注释错）。回归锁
     *   Test/QtAlign/XButtonGroupAlignTest.c 的 addButtonNegativeIdExplicit 段。 */
    if (id == -1) {
        int64_t n = XVector_size_base((const XContainer*)self->m_ids);
        int64_t on = self->m_orphanIds
                         ? XVector_size_base((const XContainer*)self->m_orphanIds)
                         : 0;
        int64_t i;
        int minId = 0;
        bool any = false;
        /* 映射 = 成员 id ∪ 非成员旁表 id（Qt 的 d->mapping 是一张整表，
         * qbuttongroup.cpp:214 `std::min_element(d->mapping.cbegin(), ...)`
         * ⇒ setId 给非成员登记的值同样参与自动 id 推进）。注意本按钮若
         * 已有旁表条目，Qt 在**覆写前**取 min（先算后写），故此处先扫全表
         * 再在下面摘条目。 */
        for (i = 0; i < n; ++i) {
            int* pid = (int*)XVector_at_base(self->m_ids, i);
            if (!pid) continue;
            if (!any || *pid < minId) {
                minId = *pid;
                any = true;
            }
        }
        for (i = 0; i < on; ++i) {
            int* pid = (int*)XVector_at_base(self->m_orphanIds, i);
            if (!pid) continue;
            if (!any || *pid < minId) {
                minId = *pid;
                any = true;
            }
        }
        nextId = (!any || minId >= 0) ? -2 : (minId - 1);
        id = nextId;
    }
    /* Qt 的映射按按钮为键：登记为成员即覆写该按钮既有条目
       （qbuttongroup.cpp:220 `d->mapping[button] = id;`）⇒ 先摘旁表条目
       （含销毁监视），此后 id()/button() 走成员体。 */
    xbgroup_orphanRemove(self, button);
    XVector_push_back_1_base(self->m_buttons, &button);
    XVector_push_back_1_base(self->m_ids, &id);
    {
        XBGroupBridge* bridge = xbgroup_connectButton(self, button);
        XVector_push_back_1_base(self->m_bridges, &bridge);
    }
    /* 回写按钮的组指针：使 XAbstractButton_group() 生效，并供基类在
     * setChecked/nextCheckState 里识别 exclusive 组语义（对标
     * QButtonGroup::addButton 后 button->group() 返回本组）。 */
    button->m_group = self;
    /* 对标 qbuttongroup.cpp:223-224：`if (d->exclusive && button->isChecked())
     *     button->d_func()->notifyChecked();` —— 只有**互斥组**才在登记时
     * 处理「已选中成员」：notifyChecked → checkedButton = q → 前一个
     * nextCheckState（即本处的互斥反选 + tracked 写入）。非互斥组不动
     * tracked：checkedButton() 保持 NULL、checkedId() == -1，按钮已选中
     * 状态原样保留；登记后成员 setChecked 才经 toggled 桥更新 tracked
     * （对标 QAbstractButton::setChecked 的 `if (guard && checked)
     * d->notifyChecked()`，该调用不带 exclusive 门）。 */
    if (self->m_exclusive && XAbstractButton_isChecked(button)) {
        xbgroup_applyExclusive(self, button);
        self->m_checkedButton = button;
    }
}

/** @brief 重新查找 tracked 选中按钮（对标 QButtonGroupPrivate::detectCheckedButton，
 *         qbuttongroup.cpp:9-23）：先清空，互斥组到此为止（不回溯），
 *         非互斥组返回成员中第一个"不是 removed（刚移除/刚取消选中的那个）"
 *         的选中按钮。removeButton 与 toggled 取消分支共用。 */
static void xbgroup_detectChecked(XButtonGroup* self,
                                  XAbstractButton* removed)
{
    int64_t i;
    int64_t n;
    if (!self) return;
    self->m_checkedButton = NULL;
    if (self->m_exclusive) return;
    if (!self->m_buttons) return;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        if (item && *item && *item != removed &&
            XAbstractButton_isChecked(*item)) {
            self->m_checkedButton = *item;
            return;
        }
    }
}

void XButtonGroup_removeButton(XButtonGroup* self, XAbstractButton* button)
{
    int index;
    if (!self || !self->m_buttons || !self->m_ids) return;
    index = xbgroup_indexOf(self, button);
    if (index < 0) return;
    /* 对标 qbuttongroup.cpp:232-243 removeButton：先处理 tracked 选中
       （`if (d->checkedButton == button) d->detectCheckedButton();`），
       再摘除成员；顺序颠倒会让 detectChecked 仍能扫到被移除者。 */
    if (self->m_checkedButton == button)
        xbgroup_detectChecked(self, button);
    {
        XBGroupBridge** bp =
            (XBGroupBridge**)XVector_at_base(self->m_bridges, index);
        if (bp && *bp)
            xbgroup_bridgeDestroyDeferred(*bp, true);
    }
    XVector_remove_base(self->m_bridges, index, 1);
    XVector_remove_base(self->m_buttons, index, 1);
    XVector_remove_base(self->m_ids, index, 1);
    button->m_group = NULL; /* 摘除组指针（对标 removeButton 后 group() 为空） */
}

const XVector* XButtonGroup_buttons(const XButtonGroup* self)
{
    return self ? self->m_buttons : NULL;
}

XAbstractButton* XButtonGroup_button(const XButtonGroup* self, int id)
{
    int64_t i;
    int64_t n;
    if (!self) return NULL;
    if (self->m_buttons && self->m_ids) {
        n = XVector_size_base((const XContainer*)self->m_ids);
        for (i = 0; i < n; ++i) {
            int* pid = (int*)XVector_at_base(self->m_ids, i);
            XAbstractButton** item =
                (XAbstractButton**)XVector_at_base(self->m_buttons, i);
            if (pid && *pid == id && item) return *item;
        }
    }
    /* 成员未命中再查非成员旁表：Qt 的 `d->mapping.key(id)`
       （qbuttongroup.cpp:274-278）同时覆盖成员与非成员条目；同一 id 多命中
       时 Qt 的 QHash 顺序未定义，本库定为**成员优先**的确定性口径。 */
    if (self->m_orphanButtons && self->m_orphanIds) {
        n = XVector_size_base((const XContainer*)self->m_orphanIds);
        for (i = 0; i < n; ++i) {
            int* pid = (int*)XVector_at_base(self->m_orphanIds, i);
            XAbstractButton** item =
                (XAbstractButton**)XVector_at_base(self->m_orphanButtons, i);
            if (pid && *pid == id && item) return *item;
        }
    }
    return NULL;
}

XAbstractButton* XButtonGroup_checkedButton(const XButtonGroup* self)
{
    return self ? self->m_checkedButton : NULL;
}

int XButtonGroup_checkedId(const XButtonGroup* self)
{
    if (!self || !self->m_checkedButton) return -1;
    return XButtonGroup_id(self, self->m_checkedButton);
}

void XButtonGroup_setId(XButtonGroup* self, XAbstractButton* button, int id)
{
    int index;
    int64_t orphanIndex;
    if (!self || !button) return;
    /* 对标 Qt qbuttongroup.cpp:288-293 setId：
       `if (button && id != -1) d->mapping[button] = id;`
       —— id == -1 是"无此按钮"的保留哨兵（id()/checkedId() 以 -1 表示
       未登记），禁止写入；**不校验成员**：Qt 的映射是按按钮为键的整表，
       非成员按钮同样被登记（id() 返回所设值、button(id) 返回它）。
       成员 id 仍写与 m_buttons 同序的 m_ids；非成员走尾部旁表。 */
    if (id == -1) return;
    index = xbgroup_indexOf(self, button);
    if (index >= 0) {
        if (self->m_ids)
            *(int*)XVector_at_base(self->m_ids, index) = id;
        return;
    }
    if (!self->m_orphanButtons || !self->m_orphanIds) return;
    orphanIndex = xbgroup_orphanIndexOfButton(self, button);
    if (orphanIndex >= 0) {
        /* QHash 按键覆盖：同一非成员重复 setId 只改值。 */
        *(int*)XVector_at_base(self->m_orphanIds, orphanIndex) = id;
        return;
    }
    if (!XVector_push_back_1_base(self->m_orphanButtons, &button)) return;
    if (!XVector_push_back_1_base(self->m_orphanIds, &id)) {
        XVector_remove_base(self->m_orphanButtons,
                            (int64_t)XVector_size_base(
                                (const XContainer*)self->m_orphanButtons) - 1,
                            1);
        return;
    }
    /* 销毁监视：非成员条目不得在按钮销毁后留下悬垂指针（Qt 的 QHash 把
       原始指针当键、从不清理也从不按 id 解引用成员之外的条目；本库按
       UAF 纪律在按钮销毁时摘表）。 */
    if (!XObject_connect((XObject*)button, XSignal(XObject_destroyed_signal),
                         (XObject*)self, xbgroup_orphanDestroyedSlot,
                         XConnectionType_Direct)) {
        XVector_remove_base(self->m_orphanIds,
                            (int64_t)XVector_size_base(
                                (const XContainer*)self->m_orphanIds) - 1, 1);
        XVector_remove_base(self->m_orphanButtons,
                            (int64_t)XVector_size_base(
                                (const XContainer*)self->m_orphanButtons) - 1,
                            1);
    }
}

int XButtonGroup_id(const XButtonGroup* self, XAbstractButton* button)
{
    int index;
    int64_t orphanIndex;
    if (!self || !button) return -1;
    /* 成员体优先；非成员查 setId 旁表（Qt `d->mapping.value(button, -1)`
       对两类条目一视同仁，qbuttongroup.cpp:304-308）。 */
    index = xbgroup_indexOf(self, button);
    if (index >= 0 && self->m_ids)
        return *(int*)XVector_at_base(self->m_ids, index);
    orphanIndex = xbgroup_orphanIndexOfButton(self, button);
    if (orphanIndex >= 0)
        return *(int*)XVector_at_base(self->m_orphanIds, orphanIndex);
    return -1;
}

/* ==================== 信号 ==================== */

void* XButtonGroup_buttonClicked_signal(XButtonGroup* self,
                                        XAbstractButton* button)
{
    (void)self;
    (void)button;
    return (void*)(size_t)XButtonGroup_buttonClicked_signal;
}

void* XButtonGroup_buttonPressed_signal(XButtonGroup* self,
                                        XAbstractButton* button)
{
    (void)self;
    (void)button;
    return (void*)(size_t)XButtonGroup_buttonPressed_signal;
}

void* XButtonGroup_buttonReleased_signal(XButtonGroup* self,
                                         XAbstractButton* button)
{
    (void)self;
    (void)button;
    return (void*)(size_t)XButtonGroup_buttonReleased_signal;
}

void* XButtonGroup_buttonToggled_signal(XButtonGroup* self,
                                        XAbstractButton* button, bool checked)
{
    (void)self;
    (void)button;
    (void)checked;
    return (void*)(size_t)XButtonGroup_buttonToggled_signal;
}

void* XButtonGroup_idClicked_signal(XButtonGroup* self, int id)
{
    (void)self;
    (void)id;
    return (void*)(size_t)XButtonGroup_idClicked_signal;
}

void* XButtonGroup_idPressed_signal(XButtonGroup* self, int id)
{
    (void)self;
    (void)id;
    return (void*)(size_t)XButtonGroup_idPressed_signal;
}

void* XButtonGroup_idReleased_signal(XButtonGroup* self, int id)
{
    (void)self;
    (void)id;
    return (void*)(size_t)XButtonGroup_idReleased_signal;
}

void* XButtonGroup_idToggled_signal(XButtonGroup* self, int id, bool checked)
{
    (void)self;
    (void)id;
    (void)checked;
    return (void*)(size_t)XButtonGroup_idToggled_signal;
}

#endif /* XABSTRACTBUTTON_ON && XBUTTONGROUP_ON */

#endif /* XGUI_ON */
