/**
 * @file       XShortcut.c
 * @brief      快捷键对象实现（对标 Qt 6.8 QShortcut 核心公共 API）。
 * @details    与同名头文件的公共 API 一一对应；实现为对象状态 +
 *             模块静态全局注册表（XVector<XShortcut*>），注册/注销由
 *             create/delete 自动完成，XShortcut_match/_2 供按键路径调用。
 *
 *             **修饰位承载**（台账 §B12 主修项）：序列元素类型从
 *             `int`（XKey 裸键码）换成 `XKeySequence` 值类型（修饰位 +
 *             键码 + 多组）。旧的 int 入口保留为「裸键便捷视图」：
 *             `XShortcut_setKey(self, key)` ⇒
 *             `XShortcut_setKeySequence_2(self, NoModifier, key)`。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XShortcut.h"
#include "XWidget.h"
#include "XGuiApplication.h"
#include "XApplication.h"    /* activeWindow/activePopupWidget（qshortcut_widgets.cpp:47-66
                              的 active_window 事实源）。 */
#include "XWhatsThis.h"   /* handleWhatsThis 消费端（QtWidgetsShortcutPrivate）。 */
#include "XCursor.h"      /* QCursor::pos 等价物。 */
#include "XMessageHandler.h" /* qWarning 等价：无父级 QShortcut 告警（qshortcut.cpp:125-128）。 */
#include "XMemory.h"
#include "XVarList.h"
#include "XVector.h"
#include "XGuiConfig.h"

#if XWIDGET_ON

/* ==================== 全局注册表 ==================== */

/** @brief 模块静态注册表（元素为 XShortcut* 借用指针）。 */
static XVector* s_shortcutRegistry = NULL;

/** @brief 全局 id 分配器：单调递减，与 QShortcutMap 的 `--(d->currentId)`
 *         同号源（qshortcutmap.cpp:133）。0 保留为「未分配」，
 *         故从 -1 起向下分配、跳过 0。 */
static int s_shortcutNextId = 0;

/** @brief 惰性创建注册表。 */
static void xshortcut_ensureRegistry(void)
{
    if (s_shortcutRegistry) return;
    s_shortcutRegistry = XVector_Create(XShortcut*);
}

/** @brief 注册表内索引；未注册返回 -1。 */
static int xshortcut_indexOf(const XShortcut* self)
{
    int64_t i;
    int64_t n;
    if (!s_shortcutRegistry || !self) return -1;
    n = XVector_size_base((const XContainer*)s_shortcutRegistry);
    for (i = 0; i < n; ++i) {
        XShortcut** item =
            (XShortcut**)XVector_at_base(s_shortcutRegistry, i);
        if (item && *item == self) return (int)i;
    }
    return -1;
}

/** @brief 分配一个新全局 id（跳过 0）。 */
static int xshortcut_allocId(void)
{
    --s_shortcutNextId;
    if (s_shortcutNextId == 0)
        --s_shortcutNextId;
    return s_shortcutNextId;
}

/** @brief 发射空参信号（args 传 NULL，对标 XEmitSignal 的空参模式）。 */
static void xshortcut_emitVoidSignal(XShortcut* self, size_t signal)
{
    if (!self) return;
    if (((XObject*)self)->m_signalSlot)
        XObject_emitSignal((XObject*)self, signal, NULL, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
}

/* ==================== 序列存储辅助 ==================== */

/** @brief 序列读取的**单一事实源** = 公开入口 `XShortcut_sequenceAt`
 *         （本文件「序列查询」段的实现）。
 *  @details [2026-11-24 §2 X3] 此前本文件另有一份静态
 *           `xshortcut_sequenceAtInternal`，序列变更/抓键/按键映射各路径
 *           都读它 ⇒ 公开入口 `XShortcut_sequenceAt` 在生产路径零消费
 *           （矩阵 §2「仅状态承载」登记项）。现删除重复实现：**按下标取
 *           序列一律经公开入口**（含 `xshortcut_hasKey` 的按键映射核心）。
 *           口径对齐 Qt 6.8「按下标查序列再逐条比较」——
 *           `QShortcut::keys().value(index)`（qshortcut.cpp:409-413）与
 *           `QShortcutMap` 的逐条序列匹配（qshortcutmap.cpp:373-412）。
 *           勿再在别处另写一份下标遍历。 */

/** @brief 取第 index 条序列的 id；越界返回 0。 */
static int xshortcut_sequenceIdInternal(const XShortcut* self, int index)
{
    int* id;
    if (!self || !self->m_ids || index < 0) return 0;
    if ((int64_t)index >=
        (int64_t)XVector_size_base((const XContainer*)self->m_ids))
        return 0;
    id = (int*)XVector_at_base(self->m_ids, index);
    return id ? *id : 0;
}

/* ==================== 生命周期与虚表 ==================== */

static void VX_shortcut_deinit(XShortcut* self)
{
    if (!self) return;
    XShortcut_setGlobal(self, false); /* 平台抓键先释放（对象还完整）。 */
    XShortcut_unregister(self);
    if (self->m_whatsThis) {
        XClassDelete((XClass*)self->m_whatsThis);
        self->m_whatsThis = NULL;
    }
    if (self->m_keys) {
        XClassDelete((XClass*)self->m_keys);
        self->m_keys = NULL;
    }
    if (self->m_ids) {
        XClassDelete((XClass*)self->m_ids);
        self->m_ids = NULL;
    }
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XShortcut_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XShortcut)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_shortcut_deinit);
    return XVTABLE_DEFAULT;
}

void XShortcut_init(XShortcut* self, XObject* parent)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    if (parent)
        XObject_setParent((XObject*)self, parent);
    XClassSetVtable(self, XShortcut);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_enabled = true;
    self->m_autoRepeat = true;
    self->m_context = XShortcutContext_WindowShortcut;
    self->m_global = false;
    self->m_parentWidget = parent;
    self->m_keys = XVector_Create(XKeySequence);
    self->m_ids = XVector_Create(int);
}

XShortcut* XShortcut_create_ex(XMemoryType memory, XObject* parent)
{
    XShortcut* self =
        (XShortcut*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XShortcut_init(self, parent);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    XShortcut_register(self);
    return self;
}

XShortcut* XShortcut_create_2_ex(XMemoryType memory, int key,
                                 XObject* parent)
{
    XShortcut* self = XShortcut_create_ex(memory, parent);
    if (!self) return NULL;
    XShortcut_setKey(self, key);
    return self;
}

XShortcut* XShortcut_create_3_ex(XMemoryType memory,
                                 const XKeySequence* sequence,
                                 XObject* parent)
{
    XShortcut* self = XShortcut_create_ex(memory, parent);
    if (!self) return NULL;
    XShortcut_setKeySequence(self, sequence);
    return self;
}

XShortcut* XShortcut_create_4_ex(XMemoryType memory,
                                 XKeyboardModifiers modifiers, int key,
                                 XObject* parent)
{
    XShortcut* self = XShortcut_create_ex(memory, parent);
    if (!self) return NULL;
    XShortcut_setKeySequence_2(self, modifiers, key);
    return self;
}

/* ==================== 序列设置（核心） ==================== */

void XShortcut_setSequences(XShortcut* self, const XKeySequence* sequences,
                            int count)
{
    int i;
    int kept = 0;
    bool same;
    if (!self) return;
    if (!self->m_keys) {
        self->m_keys = XVector_Create(XKeySequence);
        if (!self->m_keys) return;
    }
    if (!self->m_ids) {
        self->m_ids = XVector_Create(int);
        if (!self->m_ids) return;
    }
    /* 同值早退（对标 qshortcut.cpp:380-390 的 `if (d->sc_sequences == keys)
     * return;`）：逐条序列比较，全等即不重抓键、更不换 id。 */
    same = (count == XShortcut_sequenceCount(self));
    if (same && count > 0 && !sequences) same = false;
    if (same && sequences) {
        for (i = 0; i < count; ++i) {
            if (!XKeySequence_isEqual(XShortcut_sequenceAt(self, i),
                                      &sequences[i])) {
                same = false;
                break;
            }
        }
    }
    if (same) return;

    /* id 与序列一一对应：先把旧 id 逐条搬到临时栈区（最多 4 条），
     * 重排时同位置序列沿用旧 id（对标 QShortcut::setKey 换键不换 id 的
     * 实际表现——Qt 的 redoGrab 按 sc_sequences 下标复用 sc_ids）。 */
    {
        int oldIds[XKEYSEQUENCE_MAX_LENGTH];
        int oldCount = (int)XVector_size_base(
                           (const XContainer*)self->m_ids);
        for (i = 0; i < XKEYSEQUENCE_MAX_LENGTH; ++i) {
            int* v = (i < oldCount)
                         ? (int*)XVector_at_base(self->m_ids, i) : NULL;
            oldIds[i] = v ? *v : 0;
        }
        /* 已全局抓键：先释放旧序列在平台层的抓键（Qt 的 redoGrab 前半段）。
         * 注意先把标志存到局部：setGlobal(false) 会把 m_global 清掉，直接
         * 之后再用 self->m_global 判断会永远为假、热键永不重抓。 */
        {
            bool wasGlobal = self->m_global;
            if (wasGlobal)
                XShortcut_setGlobal(self, false);

            XVector_clear_base((XContainer*)self->m_keys);
            XVector_clear_base((XContainer*)self->m_ids);
            if (sequences && count > 0) {
                for (i = 0; i < count; ++i) {
                    int id;
                    const XKeySequence* item = &sequences[i];
                    if (XKeySequence_isEmpty(item)) continue;
                    XVector_push_back_1_base(self->m_keys, (void*)item);
                    /* 逐条保留旧 id；不足则新分配（新序列拿新号）。 */
                    id = (kept < oldCount && oldIds[kept] != 0)
                             ? oldIds[kept] : xshortcut_allocId();
                    XVector_push_back_1_base(self->m_ids, &id);
                    ++kept;
                }
            }
            if (wasGlobal)
                XShortcut_setGlobal(self, true); /* 重抓（失败即静默降级）。 */
        }
    }
}

void XShortcut_setKey(XShortcut* self, int key)
{
    XShortcut_setKeySequence_2(self, XKeyboardModifier_NoModifier, key);
}

void XShortcut_setKeySequence_2(XShortcut* self,
                                XKeyboardModifiers modifiers, int key)
{
    XKeySequence seq;
    if (!self) return;
    if (key == 0) {
        /* Qt: `setKey(QKeySequence())` ⇒ `setKeys({})`（qshortcut.cpp:356-362）。 */
        XShortcut_setSequences(self, NULL, 0);
        return;
    }
    seq = XKeySequence_fromKey(modifiers, key);
    XShortcut_setSequences(self, &seq, 1);
}

void XShortcut_setKeySequence(XShortcut* self, const XKeySequence* sequence)
{
    if (!self) return;
    if (!sequence || XKeySequence_isEmpty(sequence)) {
        XShortcut_setSequences(self, NULL, 0);
        return;
    }
    XShortcut_setSequences(self, sequence, 1);
}

void XShortcut_setKeySequence_3(XShortcut* self, const char* utf8)
{
    XKeySequence seq = XKeySequence_empty();
    if (!self) return;
    /* 非法文本 ⇒ 空序列 ⇒ 清空（Qt 把非法文本解析成空 QKeySequence）。 */
    if (utf8 && XKeySequence_fromString(utf8, &seq) && !XKeySequence_isEmpty(&seq))
        XShortcut_setSequences(self, &seq, 1);
    else
        XShortcut_setSequences(self, NULL, 0);
}

void XShortcut_setKeys(XShortcut* self, const int* keys, int count)
{
    XKeySequence local[4];
    int i;
    int n = 0;
    if (!self) return;
    if (!keys || count <= 0) {
        XShortcut_setSequences(self, NULL, 0);
        return;
    }
    for (i = 0; i < count && n < XKEYSEQUENCE_MAX_LENGTH; ++i) {
        if (keys[i] == 0) continue;
        local[n++] = XKeySequence_fromKey(XKeyboardModifier_NoModifier,
                                          keys[i]);
    }
    XShortcut_setSequences(self, local, n);
}

/* ==================== 序列查询 ==================== */

const XKeySequence* XShortcut_keySequence(const XShortcut* self)
{
    return XShortcut_sequenceAt(self, 0);
}

const XKeySequence* XShortcut_sequenceAt(const XShortcut* self, int index)
{
    /* 唯一实现（旧静态 xshortcut_sequenceAtInternal 已收敛到此处）：
     * 越界/NULL/负下标返回 NULL（借用指针，见 XShortcut.h 契约）。 */
    if (!self || !self->m_keys || index < 0) return NULL;
    if ((int64_t)index >=
        (int64_t)XVector_size_base((const XContainer*)self->m_keys))
        return NULL;
    return (const XKeySequence*)XVector_at_base(self->m_keys, index);
}

int XShortcut_sequenceCount(const XShortcut* self)
{
    if (!self || !self->m_keys) return 0;
    return (int)XVector_size_base((const XContainer*)self->m_keys);
}

int XShortcut_keyCount(const XShortcut* self)
{
    return XShortcut_sequenceCount(self);
}

int XShortcut_key(const XShortcut* self)
{
    return XKeySequence_firstKey(XShortcut_sequenceAt(self, 0));
}

int XShortcut_keyAt(const XShortcut* self, int index)
{
    return XKeySequence_firstKey(XShortcut_sequenceAt(self, index));
}

XKeyboardModifiers XShortcut_keyModifiers(const XShortcut* self)
{
    const XKeySequence* seq = XShortcut_sequenceAt(self, 0);
    if (!seq || XKeySequence_isEmpty(seq)) return XKeyboardModifier_NoModifier;
    return seq->combos[0].modifiers;
}

int XShortcut_sequenceId(const XShortcut* self, int index)
{
    if (XShortcut_sequenceCount(self) <= index) return 0;
    return xshortcut_sequenceIdInternal(self, index);
}

int XShortcut_id(const XShortcut* self)
{
    return XShortcut_sequenceId(self, 0);
}

XObject* XShortcut_parentWidget(const XShortcut* self)
{
    return self ? self->m_parentWidget : NULL;
}

/* ==================== 属性 ==================== */

void XShortcut_setEnabled(XShortcut* self, bool enabled)
{
    if (!self) return;
    /* 同值早退（对标 qshortcut.cpp:430-434）。 */
    if (self->m_enabled == enabled) return;
    self->m_enabled = enabled;
    /* 已全局抓键：同步改平台层启用位（对标 setShortcutEnabled）。 */
    if (self->m_global) {
        int i;
        int n = XShortcut_sequenceCount(self);
        for (i = 0; i < n; ++i) {
            const XKeySequence* seq = XShortcut_sequenceAt(self, i);
            if (!seq || XKeySequence_isEmpty(seq)) continue;
            XGuiApplication_setShortcutEnabled(
                seq->combos[0].key, seq->combos[0].modifiers, enabled);
        }
    }
}

bool XShortcut_isEnabled(const XShortcut* self)
{
    return self ? self->m_enabled : false;
}

void XShortcut_setContext(XShortcut* self, XShortcutContext context)
{
    if (!self) return;
    /* 同值早退（对标 qshortcut.cpp:459-466）。 */
    if (self->m_context == (uint32_t)context) return;
    self->m_context = context;
    /* 已全局抓键：上下文变化重新抓键（Qt 的 redoGrab 同义）。 */
    if (self->m_global) {
        XShortcut_setGlobal(self, false);
        XShortcut_setGlobal(self, true);
    }
}

XShortcutContext XShortcut_context(const XShortcut* self)
{
    return self ? (XShortcutContext)self->m_context
                : XShortcutContext_WindowShortcut;
}

void XShortcut_setAutoRepeat(XShortcut* self, bool on)
{
    if (!self) return;
    /* [P3-33 2026-11-11] 存储位 + 快捷键匹配后的激活守卫：
       XWidget_dispatchKeyEvent 对本标志为 false 的快捷键跳过"自动重复
       键"的激活（对标 QShortcutMap::tryShortcut，
       qshortcutmap.cpp:588-591：`e->isAutoRepeat() && !next->autorepeat`
       ⇒ 不派发）。同值早退（对标 qshortcut.cpp:484-494）。 */
    if (self->m_autoRepeat == on) return;
    self->m_autoRepeat = on;
}

bool XShortcut_autoRepeat(const XShortcut* self)
{
    return self ? self->m_autoRepeat : false;
}

void XShortcut_setWhatsThis(XShortcut* self, const XString* text)
{
    XString* copy;
    if (!self) return;
    copy = text ? XString_create_copy(text) : NULL;
    if (self->m_whatsThis)
        XClassDelete((XClass*)self->m_whatsThis);
    self->m_whatsThis = copy;
}

void XShortcut_setWhatsThis_2(XShortcut* self, const char* utf8)
{
    XString* text;
    if (!self) return;
    text = utf8 ? XString_create_utf8(utf8) : NULL;
    XShortcut_setWhatsThis(self, text);
    if (text)
        XClassDelete((XClass*)text);
}

XString* XShortcut_whatsThis(const XShortcut* self)
{
    if (!self || !self->m_whatsThis) return NULL;
    return XString_create_copy(self->m_whatsThis);
}

/* ==================== 平台原生抓键 ==================== */

bool XShortcut_setGlobal(XShortcut* self, bool on)
{
    int i;
    int n;
    if (!self) return false;
    if (!on) {
        if (!self->m_global) return true; /* 幂等：本未抓键。 */
        n = XShortcut_sequenceCount(self);
        for (i = 0; i < n; ++i) {
            const XKeySequence* seq = XShortcut_sequenceAt(self, i);
            if (!seq || XKeySequence_isEmpty(seq)) continue;
            XShortcut_releaseNative(seq->combos[0].modifiers, seq->combos[0].key,
                                    NULL);
        }
        self->m_global = false;
        return true;
    }
    n = XShortcut_sequenceCount(self);
    if (n <= 0) return false; /* 无序列无可抓（Qt 断言 Cannot add keyless）。 */
    if (self->m_global) return true; /* 幂等：已抓键（序列变更路径先关再开）。 */
    /* 平台抓键（XGrabKey/RegisterHotKey）是**单键码**机制：多组序列
     * （如 "Ctrl+O, Ctrl+S"）没有对应的单一组合可抓——若只抓首组会把
     * Ctrl+O 单独变成全局热键（登记了 A 触发的是 A 的前缀，语义错误）。
     * 故凡含多组序列一律返回 false，对象留在进程内匹配（Qt 的全局热键
     * 同样不支持多键序列；单组限制见 XShortcut.h @note 披露）。 */
    for (i = 0; i < n; ++i) {
        const XKeySequence* seq = XShortcut_sequenceAt(self, i);
        if (seq && XKeySequence_count(seq) > 1) return false;
    }
    /* 全部序列都得抓到才算成功：任一失败即回滚已抓的，返回 false 让调用方
     * 退回进程内匹配（台账 §B12 验收方式 2：冲突注册返回失败、不崩、
     * 不抢已注册组合）。 */
    for (i = 0; i < n; ++i) {
        const XKeySequence* seq = XShortcut_sequenceAt(self, i);
        if (!seq || XKeySequence_isEmpty(seq)) continue;
        if (!XShortcut_grabNative(seq->combos[0].modifiers, seq->combos[0].key,
                                  NULL)) {
            int k;
            for (k = 0; k < i; ++k) {
                const XKeySequence* prev =
                    XShortcut_sequenceAt(self, k);
                if (!prev || XKeySequence_isEmpty(prev)) continue;
                XShortcut_releaseNative(prev->combos[0].modifiers,
                                        prev->combos[0].key, NULL);
            }
            return false;
        }
    }
    self->m_global = true;
    if (!self->m_enabled) {
        /* 抓键成功但对象已禁用：把平台启用位落成 false。 */
        for (i = 0; i < n; ++i) {
            const XKeySequence* seq = XShortcut_sequenceAt(self, i);
            if (!seq || XKeySequence_isEmpty(seq)) continue;
            XGuiApplication_setShortcutEnabled(
                seq->combos[0].key, seq->combos[0].modifiers, false);
        }
    }
    return true;
}

bool XShortcut_isGlobal(const XShortcut* self)
{
    return self ? self->m_global : false;
}

bool XShortcut_grabNative(XKeyboardModifiers modifiers, int key,
                          void* nativeWindow)
{
    return XGuiApplication_grabShortcut(key, modifiers, nativeWindow);
}

bool XShortcut_releaseNative(XKeyboardModifiers modifiers, int key,
                             void* nativeWindow)
{
    return XGuiApplication_releaseShortcut(key, modifiers, nativeWindow);
}

/* ==================== 全局注册表与按键匹配 ==================== */

void XShortcut_register(XShortcut* self)
{
    if (!self) return;
    /* [2026-11-28 shortcut-context] Qt 6.8 对齐：QShortcutPrivate::redoGrab
     * （qshortcut.cpp:122-128）在 parent 缺失时 `qWarning("QShortcut: No
     * window parent defined"); return;`——告警且**不**登记进 shortcutMap。
     * X 侧此前把 parent=NULL 的快捷键登记进全局表并按「任意焦点」宽松匹配
     * （按钮/标签助记键的旧口径）。本波翻正：无父级一律告警并不注册；
     * XAbstractButton/XLabel 的助记键绑定改为把 owner 控件作为 parent
     * （见各自 .c 的 shortcutAttach / syncBuddyShortcut），保持 Qt 的
     * grabShortcut(owner) 口径，故它们的寄存器语义不因本闸失效。 */
    if (!self->m_parentWidget) {
        XMessageHandler_dispatch(
            XMessageHandlerType_Warning,
            "XShortcut: No window parent defined");
        return;
    }
    xshortcut_ensureRegistry();
    if (!s_shortcutRegistry) return;
    if (xshortcut_indexOf(self) >= 0) return;
    XVector_push_back_1_base(s_shortcutRegistry, &self);
}

void XShortcut_unregister(XShortcut* self)
{
    int index;
    if (!s_shortcutRegistry || !self) return;
    index = xshortcut_indexOf(self);
    if (index < 0) return;
    XVector_remove_base(s_shortcutRegistry, index, 1);
}

/** @brief 序列是否与「键码 + 修饰位」完全匹配（多序列任一命中即算）。
 *  @details 比较前两侧都剥掉 KeypadModifier（对齐 QShortcutMap::nextState
 *           的 `find(e, Qt::KeypadModifier)` 回退）。
 *           **[2026-11-24 §2 X3] 按键映射路径经公开 `XShortcut_sequenceCount`
 *           + `XShortcut_sequenceAt` 逐条取序列**（不再直读 `m_keys`）——
 *           公开入口是序列视图的单一事实源；Qt 侧同构于
 *           `QShortcutMap` 对候选序列的逐条比较
 *           （qshortcutmap.cpp:373-412；序列来源 `QShortcut::keys()`
 *           qshortcut.cpp:409-413）。 */
static bool xshortcut_hasKey(const XShortcut* sc, int key,
                             XKeyboardModifiers modifiers)
{
    int i;
    int n;
    XKeySequence probe;
    XKeyboardModifiers mask = ~(XKeyboardModifiers)XKeyboardModifier_KeypadModifier;
    if (!sc || key == 0) return false;
    probe = XKeySequence_fromKey(modifiers & mask, key);
    n = XShortcut_sequenceCount(sc);
    for (i = 0; i < n; ++i) {
        const XKeySequence* item = XShortcut_sequenceAt(sc, i);
        XKeySequence normalized;
        if (!item || XKeySequence_isEmpty(item)) continue;
        normalized = *item;
        normalized.combos[0].modifiers &= mask;
        if (XKeySequence_isEqual(&normalized, &probe)) return true;
    }
    return false;
}

/** @brief 解析此刻的「活动窗口」控件（对标 qshortcut_widgets.cpp:47-66）。
 *  @details Qt 的 active_window 三级来源、顺序逐条对齐：
 *           ① `QApplication::activeWindow()`（XApplication_activeWindow）；
 *           ② `QApplication::activePopupWidget()` 顶替（弹层不成为活动窗口，
 *              但快捷键系统要按它判上下文，qshortcut_widgets.cpp:49-53）；
 *           ③ 前两者缺位时走 `QGuiApplication::focusWindow()`——窗口 active
 *              时沿 QWidgetWindow 父链找宿主控件（:55-66）。X 无 QWidgetWindow
 *              包装层，以「焦点控件所在且带激活位的顶层」为等价物，再退到
 *              XGuiApplication_focusWindow() 的原生窗口宿主，最后扫顶层激活位。
 *          焦点控件带激活位的顶层**优先于**扫描：X 的 XWidget_activateWindow
 *          只置激活位、不清别的窗（XWindow_requestActivate 无互斥），多个窗
 *          同时带位时「键盘焦点所在窗」才是 Qt 语义的活动窗口。
 *  @param focusWidget 本次按键的焦点控件（可为 NULL）。
 *  @return 活动窗口顶层控件；无返回 NULL（⇒ correctWidgetContext 直接 false）。 */
static XWidget* xshortcut_appActiveWindow(const XWidget* focusWidget)
{
    XWidget* active = XApplication_activeWindow();
    XWidget* popup = XApplication_activePopupWidget();
    XVector* tops;
    XWindow* focusWin;
    int64_t i;
    int64_t n;
    XWidget* found = NULL;

    if (popup) return popup;   /* Qt：弹层顶替 activeWindow。 */
    if (active) return active;
    if (focusWidget) {
        XWidget* ft = XWidget_topLevelWidget(focusWidget);
        if (ft && XWidget_isActiveWindow(ft)) return ft;
    }
    tops = XApplication_topLevelWidgets();
    if (!tops) return NULL;
    n = XVector_size_base((const XContainer*)tops);
    /* 逆序：后登记的窗视为更上层，与 XApplication_widgetAt 同口径。 */
    for (i = n - 1; i >= 0 && !found; --i) {
        XWidget* t = XVector_At_Base(tops, i, XWidget*);
        if (t && XWidget_isActiveWindow(t)) found = t;
    }
    if (!found) {
        focusWin = XGuiApplication_focusWindow();
        if (focusWin) {
            for (i = n - 1; i >= 0 && !found; --i) {
                XWidget* t = XVector_At_Base(tops, i, XWidget*);
                if (t && XWidget_nativeWindow(t) == focusWin) found = t;
            }
        }
    }
    XClassDelete((XClass*)tops);
    return found;
}

/** @brief Qt `QApplicationPrivate::tryModalHelper` 的 X 等价（内部）。
 *  @details qapplication.cpp:2210-2221：弹层活动恒放行（`activePopupWidget()`
 *           总拿到输入），否则 `!isBlockedByModal(widget->window())`。
 *           X 的模态阻断单源是 XWidget_modalityBlockingTopFor（应用模态 +
 *           WindowModal 在册表），返回 NULL 即可达。
 *           「弹层活动」取两源：XApplication_activePopupWidget（有 app 实例时）
 *           或本次解析出的 active_window 是 Popup（无 app 的纯逻辑宿主）。
 *  @param top 锚控件所在顶层（已由调用方解析）。
 *  @param activeWindow 本次按键的活动窗口（可为 NULL）。
 *  @return 未被模态遮挡返回 true。 */
static bool xshortcut_tryModalHelper(const XWidget* top,
                                     const XWidget* activeWindow)
{
    if (XApplication_activePopupWidget()) return true;
    if (activeWindow &&
        XWidget_windowType(activeWindow) == XWindowType_Popup)
        return true;
    return XWidget_modalityBlockingTopFor((XWidget*)top) == NULL;
}

/** @brief 锚控件所在顶层窗口此刻是否是活动窗口（含 Tool/Popup 父窗回退）。
 *  @details 对应 qshortcut_widgets.cpp:149-168：当 active_window != tlw 时，
 *           若活动窗是带父窗的 Tool ⇒ 回退到父窗顶层；若是带焦点代理的
 *           Popup ⇒ 回退到焦点代理所在顶层。XWidget_activateWindow 只置
 *           激活位（不清别的窗），故 X 侧仍保留 per-anchor 激活位判定，
 *           与 xshortcut_appActiveWindow 取或，避免多窗同时激活时误杀。
 */
static bool xshortcut_windowIsActive(const XWidget* top,
                                     XWidget* activeWindow,
                                     const XWidget* focusWidget)
{
    XWindow* native;
    if (!top) return false;
    if (XWidget_isActiveWindow(top)) return true;
    native = XWidget_nativeWindow(top);
    if (native && XGuiApplication_focusWindow() == native) return true;
    if (activeWindow && activeWindow != top) {
        XWindowType type = XWidget_windowType(activeWindow);
        XWidget* parent = XWidget_parentWidget(activeWindow);
        XWidget* proxy = XWidget_focusProxy(activeWindow);
        if (type == XWindowType_Tool && parent)
            activeWindow = XWidget_topLevelWidget(parent);
        else if (type == XWindowType_Popup && proxy)
            activeWindow = XWidget_topLevelWidget(proxy);
        else
            return false;
        if (activeWindow == top) return true;
    }
    /* 焦点控件必在活动窗内：无全局活动窗时以其顶层兜底（Qt focusWindow 回退）。 */
    (void)focusWidget;
    return false;
}

/** @brief Qt 6.8 correctWidgetContext 的逐条移植（控件级上下文闸，内部）。
 *  @details qshortcut_widgets.cpp:101-186 全量：
 *           - `if (!active_window) return false;`（:103-104）；
 *           - `if (!visible || !w->isEnabled()) return false;`（:106-123）；
 *           - ApplicationShortcut ⇒ `tryModalHelper`（:125-126）；
 *           - WidgetShortcut ⇒ `w == QApplication::focusWidget()`（:128-129）；
 *           - WidgetWithChildrenShortcut ⇒ 焦点沿父链上溯到 w，只跨普通控件/
 *             弹层/子窗口（:131-136）；
 *           - WindowShortcut ⇒ Tool/Popup 活动窗回退 + tlw 比较（:138-168）
 *             + MDI 子窗活跃判定（:170-180）+ `tryModalHelper`（:185）。
 *  @param sc 目标快捷键（父级是控件）。
 *  @param focusWidget 当前焦点控件；NULL 等价 Qt 的 focusWindow 为空。
 *  @return 该上下文下可达返回 true。 */
static bool xshortcut_widgetContextAccepts(const XShortcut* sc,
                                           const XWidget* focusWidget)
{
    const XWidget* w;
    const XWidget* tw;
    const XWidget* sw;
    XWidget* top;
    XWidget* active;
    if (!sc || !sc->m_parentWidget) return false;
    w = (const XWidget*)sc->m_parentWidget;
    top = XWidget_topLevelWidget(w);
    if (!top) return false;
    active = xshortcut_appActiveWindow(focusWidget);
    /* 裸 qt-align 宿主无 XApplication/XGuiApplication 实例 ⇒ 顶层表为空、
       focusWindow 恒 NULL，但 XWidget_activateWindow 仍经 XWindow_requestActivate
       把激活位落到 XWindow 上（XWindow.c:2662-2677）。锚顶层自身带位即视为
       活动窗（与 xshortcut_windowIsActive 第①条同源），否则 Qt 的
       `if (!active_window) return false` 会把全部用例判死。 */
    if (!active && top && XWidget_isActiveWindow(top)) active = top;
    if (!active) return false;                 /* qshortcut_widgets.cpp:103-104 */
    if (!XWidget_isVisible(w)) return false;   /* :106-123 */
    if (!XWidget_isEnabled(w)) return false;
    switch ((XShortcutContext)sc->m_context) {
    case XShortcutContext_ApplicationShortcut:
        return xshortcut_tryModalHelper(top, active);   /* :125-126 */
    case XShortcutContext_WidgetShortcut:
        return focusWidget && focusWidget == w; /* :128-129 */
    case XShortcutContext_WidgetWithChildrenShortcut:
        tw = focusWidget;
        while (tw && tw != w) {
            XWindowType type = XWidget_windowType(tw);
            if (type != XWindowType_Widget &&
                type != XWindowType_Popup &&
                type != XWindowType_SubWindow)
                break;
            tw = XWidget_parentWidget(tw);
        }
        return tw == w;                          /* :131-136 */
    case XShortcutContext_WindowShortcut:
        if (!xshortcut_windowIsActive(top, active, focusWidget))
            return false;                        /* :138-168 */
        /* MDI 子窗：非活跃文档窗不响应（:170-180）。 */
        sw = w;
        while (sw && XWidget_windowType(sw) != XWindowType_SubWindow &&
               !XWidget_isWindow(sw))
            sw = XWidget_parentWidget(sw);
        if (sw && XWidget_windowType(sw) == XWindowType_SubWindow) {
            tw = focusWidget;
            while (tw && tw != sw)
                tw = XWidget_parentWidget(tw);
            return tw == sw;
        }
        return xshortcut_tryModalHelper(top, active);    /* :185 */
    default:
        break;
    }
    return false;
}

/** @brief 非控件父级 context 判定，对标 simpleContextMatcher
 *         （qshortcut.cpp:99-115）。
 *  @details 无父级 QShortcut 在 redoGrab 已告警不注册（本文件 register 闸）。
 *           Qt 的该路径先 `qobject_cast<const QWindow*>(parent())`
 *           （:109-111），**cast 失败（父级既非控件也非窗口）即 return
 *           false**。X 的非控件父级（裸 XObject）不携带窗口身份，与 cast
 *           失败同形 ⇒ Window/WidgetWithChildren/Widget 三类一律不可达
 *           （[2026-11-29 shortcut-context 收紧] 此前「任意焦点控件即放行
 *           Window/WidgetWithChildren」是 legacy 宽松口径，Qt 6.8 无此
 *           豁免——焦点窗必须**就是**父窗或其祖先，非窗口父级连比较都
 *           进行不了）。
 *           Application 上下文 Qt 要求 applicationState==Active
 *           （:102-105）；X 的 qt-align 等宿主常无 XGuiApplication 实例
 *           ⇒ 无实例时按「进程内」语义放行（头文件披露的平台适配），
 *           有实例则与 Qt 同判。
 */
static bool xshortcut_simpleContextAccepts(const XShortcut* sc)
{
    if (sc->m_context == XShortcutContext_ApplicationShortcut) {
        if (!XGuiApplication_instance()) return true;
        return XGuiApplication_applicationState() ==
               XGuiApplicationState_Active;
    }
    return false; /* Qt：父级不是 QWindow ⇒ false（qshortcut.cpp:109-111）。 */
}

/** @brief context 过滤谓词（对标 QShortcutMap 的可达性判定）。
 *  @details 父级是控件 ⇒ 一律走 Qt 6.8 correctWidgetContext（不再有
 *           「顶层窗口尚未实现」的 legacy 豁免：构造期照样登记进表，但
 *           未 show 的窗 visible=false / 无活动窗 ⇒ 匹配恒 false，与 Qt
 *           同口径）。父级非控件 ⇒ simpleContextMatcher。无父级 ⇒ 注册闸
 *           已拒绝登记，因此不会到达本函数。
 *           供 match 与歧义计数共用——歧义数只数「本次按键下确实可达」的
 *           条目，与 QShortcutMap::find 同口径。 */
static bool xshortcut_accepts(const XShortcut* sc, int key,
                              XKeyboardModifiers modifiers,
                              const XWidget* focusWidget)
{
    const XObject* parent;
    if (!sc || !sc->m_enabled || !xshortcut_hasKey(sc, key, modifiers))
        return false;
    parent = sc->m_parentWidget;
    if (!parent) return false; /* 注册闸已拒绝；双保险，不回退 legacy。 */
    if (parent->m_is_widget)
        return xshortcut_widgetContextAccepts(sc, focusWidget);
    (void)focusWidget; /* 非控件父级不依赖焦点（Qt :109-111 cast 失败即 false）。 */
    return xshortcut_simpleContextAccepts(sc);
}

XShortcut* XShortcut_match_2(int key, XKeyboardModifiers modifiers,
                             XShortcutContext context, XWidget* focusWidget)
{
    int64_t i;
    int64_t n;
    (void)context; /* 保留 Qt 语义扩展点：当前简化实现不使用该参数。 */
    if (!s_shortcutRegistry) return NULL;
    n = XVector_size_base((const XContainer*)s_shortcutRegistry);
    for (i = 0; i < n; ++i) {
        XShortcut** item =
            (XShortcut**)XVector_at_base(s_shortcutRegistry, i);
        if (!item) continue;
        if (xshortcut_accepts(*item, key, modifiers, focusWidget))
            return *item;
    }
    return NULL;
}

XShortcut* XShortcut_match(int key, XShortcutContext context,
                           XWidget* focusWidget)
{
    return XShortcut_match_2(key, XKeyboardModifier_NoModifier, context,
                             focusWidget);
}

/** @brief 统计同「键码 + 修饰位」在焦点代理视角下的命中数（歧义判定用）。 */
static int xshortcut_countMatches(int key, XKeyboardModifiers modifiers,
                                  const XWidget* focusWidget)
{
    int64_t i;
    int64_t n;
    int count = 0;
    if (!s_shortcutRegistry) return 0;
    n = XVector_size_base((const XContainer*)s_shortcutRegistry);
    for (i = 0; i < n; ++i) {
        XShortcut** item =
            (XShortcut**)XVector_at_base(s_shortcutRegistry, i);
        if (item && xshortcut_accepts(*item, key, modifiers, focusWidget))
            ++count;
    }
    return count;
}

/** @brief 歧义重放的焦点代理：取本快捷键父控件（Widget/Window/
 *         WidgetWithChildren 三类上下文的可达性都以父级为锚，以父级
 *         代焦点重放与真实焦点判定一致；父级非控件/无父级返回 NULL，
 *         Application 类上下文不受焦点影响）。 */
static XWidget* xshortcut_focusProxy(const XShortcut* self)
{
    XObject* parent;
    if (!self) return NULL;
    parent = self->m_parentWidget;
    if (parent && parent->m_is_widget) return (XWidget*)parent;
    return NULL;
}

/** @brief What's This 模式消费（对标 QtWidgetsShortcutPrivate::handleWhatsThis，
 *         qshortcut_widgets.cpp:312-321）：
 *           `if (QWhatsThis::inWhatsThisMode()) {
 *                QWhatsThis::showText(QCursor::pos(), sc_whatsthis);
 *                return true; }`
 *         返回 true 表示已消费本次激活——调用方**不得**再发
 *         activated/activatedAmbiguously（QShortcut::event 的分支，
 *         qshortcut.cpp:566-574：handleWhatsThis 为真时只走
 *         QObject::event，不 emit 两个激活信号）。
 *         X 的落点：光标位置取 XCursor_pos()；父控件确实为控件时作为
 *         帮助浮层的落位锚点（Qt 的 showText 无控件参数，浮层按光标
 *         落位；X 的 XWhatsThis_showText 支持锚点，取更稳定的落位）。
 *         空文本也在模式内**消费**激活并退出模式（Qt 的 showText 首句
 *         无条件 leaveWhatsThisMode，qwhatsthis.cpp:598-601）。
 * @param self 目标快捷键；NULL 返回 false。
 * @return 已在 What's This 模式内消费返回 true。
 */
static bool xshortcut_handleWhatsThis(XShortcut* self)
{
    XPoint pos;
    XWidget* anchor = NULL;
    if (!self) return false;
    if (!XWhatsThis_inWhatsThisMode()) return false;
    pos = XCursor_pos();
    if (self->m_parentWidget && self->m_parentWidget->m_is_widget)
        anchor = (XWidget*)self->m_parentWidget;
    if (self->m_whatsThis &&
        XString_size((const XContainer*)self->m_whatsThis) > 0) {
        XWhatsThis_showText(pos.x, pos.y, self->m_whatsThis, anchor);
    } else {
        /* Qt 的 showText 对空文本同样先 leaveWhatsThisMode
         * （qwhatsthis.cpp:598-601 首句，与文本是否为空无关）；
         * XWhatsThis_showText 对空文本自身早退，故此处显式退出。 */
        XWhatsThis_leaveWhatsThisMode();
    }
    return true;
}

void XShortcut_activate_2(XShortcut* self, int key,
                          XKeyboardModifiers modifiers)
{
    XWidget* focusProxy;
    int matches;
    if (!self) return;
    /* 对标 QShortcutMap：禁用的快捷键不参与匹配，永远不会被派发
     * （qshortcutmap.cpp:373 `&& (*it).correctContext() && (*it).enabled`；
     * QShortcut::setEnabled 注释「An enabled shortcut emits the
     * activated()...」）。 */
    if (!self->m_enabled)
        return;
    /* 对标 QShortcut::event（qshortcut.cpp:566-574）：What's This 模式内
     * 先走 handleWhatsThis，真则只显示帮助文本、**不发 activated**
     * （含歧义态）。 */
    if (xshortcut_handleWhatsThis(self))
        return;
    focusProxy = xshortcut_focusProxy(self);
    matches = xshortcut_countMatches(key, modifiers, focusProxy);
    if (matches > 1) {
        int64_t i;
        int64_t n;
        n = XVector_size_base((const XContainer*)s_shortcutRegistry);
        for (i = 0; i < n; ++i) {
            XShortcut** item =
                (XShortcut**)XVector_at_base(s_shortcutRegistry, i);
            if (item && xshortcut_accepts(*item, key, modifiers, focusProxy))
                xshortcut_emitVoidSignal(
                    *item, (size_t)XShortcut_activatedAmbiguously_signal);
        }
        return;
    }
    xshortcut_emitVoidSignal(self, (size_t)XShortcut_activated_signal);
}

void XShortcut_activate(XShortcut* self)
{
    const XKeySequence* seq;
    if (!self) return;
    /* 旧入口（无按键形参）：以首条序列的首组组合作为匹配键——单序列
     * 单组（绝大多数用法）与 Qt 一致；带修饰位的判定见 activate_2。 */
    seq = XShortcut_sequenceAt(self, 0);
    if (!seq || XKeySequence_isEmpty(seq)) {
        /* 空序列：无「键」可统计歧义；行为退化为直接派发（legacy）。
         * What's This 模式仍先消费（Qt 在 Shortcut 事件里先
         * handleWhatsThis，与序列是否为空无关）。 */
        if (!self->m_enabled) return;
        if (xshortcut_handleWhatsThis(self)) return;
        xshortcut_emitVoidSignal(self, (size_t)XShortcut_activated_signal);
        return;
    }
    XShortcut_activate_2(self, seq->combos[0].key, seq->combos[0].modifiers);
}

/* ==================== 信号 ==================== */

void* XShortcut_activated_signal(XShortcut* self)
{
    (void)self;
    return (void*)(size_t)XShortcut_activated_signal;
}

void* XShortcut_activatedAmbiguously_signal(XShortcut* self)
{
    (void)self;
    return (void*)(size_t)XShortcut_activatedAmbiguously_signal;
}

#endif /* XWIDGET_ON */

#endif /* XGUI_ON */
