/**
 * @file       XAuditWiringAlignTest.c
 * @brief      「仅状态承载」审计五项补接线的对齐回归用例（B25 批，2026-11-21）。
 * @details    背景：2026-11-20 主线程做了一次「矩阵映射行 · 仅状态承载」
 *             只读审计（全仓 rg 统计 + 四个独立审计员逐条取证）。结论：
 *             多数零命中候选是**伪阳性**（虚表派发 / 宏别名 / 类内自消费 /
 *             qt-align 权威锁是唯一消费端），但确有 **5 条是真·需补接线**
 *             ——状态存了却没有任何**生产**消费端读它。本文件为这 5 条
 *             各锁一个用例（用例内注明 Qt 6.8 原文出处）。
 *
 *             ① `XObject_property_copy`（XObject.h:741；对标 Qt 6.8
 *                `QObject::property` 的**按值返回**语义，qobject.h:336）
 *                ——状态机属性恢复路径此前手搓「借一份再拷一份」
 *                （`XObject_property_const` + `XVariant_create_copy`），
 *                与该 API 完全同义 ⇒ 公开入口生产零消费；现改为直接调用。
 *             ② `XTextDocument_defaultResourceProvider`（XTextDocument.h:
 *                1243；对标 Qt 的 static `defaultResourceProvider()`）
 *                ——资源回落段此前直读静态变量 ⇒ 公开入口生产零消费；
 *                现改为经公开只读入口取。
 *             ③ `XTextDocument_isLayoutEnabled`（XTextDocument.h:1064）
 *                ——排版路径此前一律不查 ⇒ 关掉布局后文档照排照画；现按
 *                Qt `QTextDocumentPrivate::canLayout()`（qtextdocument_p.h:
 *                298）加闸：关掉布局 ⇒ 文档变更**不重排**。
 *             ④ `XTextDocument_indentWidth`（XTextDocument.h:1052）
 *                ——列表缩进此前写死常量 24 ⇒ 文档的 indentWidth 生产零
 *                消费；现按 Qt `QTextDocumentLayoutPrivate::blockIndent`
 *                （qtextdocumentlayout.cpp:842-858）取「层级 × indentWidth」。
 *             ⑤ `XItemSelectionModel_rowIntersectsSelection` /
 *                `isRowSelected`（XItemSelectionModel.h:259 / :232）
 *                ——垂直表头（行号列）自绘段此前完全不查选择模型 ⇒ 行向
 *                对称消费端缺失；现按 Qt 垂直表头分支补 State_On/State_Sunken。
 *
 *             探针：本机 Qt 6.8.0 offscreen（g++ + pkg-config Qt6Widgets，
 *             源码 /tmp/qtprobe/probe1..3.cpp，验完已删）——逐条结论写在
 *             各用例注释里。
 * @note       C99；所有对象释放，漏删即运行器判 `[LEAK]`（--leak-tolerance=0）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XObject.h"
#include "XClass.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XVariant.h"
#include "XEvent.h"
#include "XEventType.h"
#include "XCoreApplication.h"
#include "XEventLoop.h"
#include "XAbstractTransition.h"
#include "XState.h"
#include "XFinalState.h"
#include "XStateMachine.h"
#include "XFont.h"
#include "XImage.h"
#include "XPainter.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XWidget.h"
#include "XAbstractItemView.h"
#include "XItemSelectionModel.h"
#include "XTableView.h"
#include "XTableWidget.h"
#include "XHeaderView.h"
#include "XTextDocument.h"
#include "XTextDocumentLayout.h"
#include "XTextEdit.h"

#include <string.h>

/* ==================== ① 状态机属性恢复：旧值按「入口时快照」恢复 ============ */

/* 状态机属 XCore（无编译期开关），恒可用。 */

/** @brief 最小自定义转换：只匹配注册的自定义事件类型。 */
XCLASS_DEFINE_BEGING(XAuditWiring_TypeTransition)
XCLASS_DEFINE_EXTEND_END(XAuditWiring_TypeTransition, XAbstractTransition);

typedef struct XAuditWiring_TypeTransition
{
    XAbstractTransition m_class; /**< 基类；必须是第一个。 */
    XEventType m_eventType;      /**< 匹配的事件类型。 */
} XAuditWiring_TypeTransition;

/** @brief 事件类型相等即参与当前 microstep。 */
static bool VXAuditWiring_TypeTransition_eventTest(
    XAuditWiring_TypeTransition* transition, XEvent* event)
{
    return transition && event &&
           XEvent_type(event) == transition->m_eventType;
}

static XVtable* XAuditWiring_TypeTransition_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAuditWiring_TypeTransition)
    XVTABLE_INHERIT_XCLASS(XAbstractTransition);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractTransition_EventTest,
                             VXAuditWiring_TypeTransition_eventTest);
    return XVTABLE_DEFAULT;
}

/** @brief 在源状态上装一个自定义类型转换（状态取得转换所有权）。 */
static XAuditWiring_TypeTransition* xaw_makeTransition(XState* source,
                                                       XEventType type)
{
    XAuditWiring_TypeTransition* t =
        (XAuditWiring_TypeTransition*)XMemory_malloc(
            sizeof(XAuditWiring_TypeTransition), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!t) return NULL;
    XAbstractTransition_init((XAbstractTransition*)t, source);
    XClassSetVtable(t, XAuditWiring_TypeTransition);
    t->m_eventType = type;
    Set_Class_Memory(t, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(t, true);
    return t;
}

/** @brief 驱动两轮事件（状态机的 start/转换都是异步请求）。 */
static void xaw_pumpEvents(void)
{
    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XCoreApplication_processEvents(XEventLoop_AllEvents);
}

/**
 * @brief ① 属性恢复路径读「进入状态时的快照」而非当前值。
 * @details 覆盖点：`XObject_property_copy`（XObject.h:741）是恢复路径
 *          「保存旧值」的唯一读入口——它返回**堆副本**（调用方拥有），
 *          语义对标 Qt `QObject::property` 的按值返回（qobject.h:336）。
 *
 *          Qt 口径：QState 记录属性赋值时保存的是**进入状态那一刻**的属性
 *          值副本（QStatePrivate::enterStates / restoreProperties，
 *          qstate.cpp），离开时写回该副本 ⇒ 状态机在状态内被外部改写的
 *          属性，恢复的是**入口快照**而不是被改后的值。
 *
 *          本机 Qt 6.8.0 探针未覆盖此条（Qt 侧 QState 的恢复由
 *          QStateMachine 的 globalRestorePolicy 驱动，探针成本高），
 *          断言按 Qt 源码语义 + 本框架实现（XStateMachine.c 的
 *          applyPropertyAssignments → registerRestorable_internal →
 *          restoreProperties 三段）给出。
 */
XQ_TEST(XAuditWiring, stateMachineRestoresEntrySnapshot)
{
    XStateMachine* machine;
    XState* waiting;
    XFinalState* done;
    XAuditWiring_TypeTransition* trans;
    XObject* target;
    XString* key;
    XEventType type;
    XVariant* assignValue;
    int posted;

    XQ_REQUIRE((machine = XStateMachine_create()) != NULL);
    XQ_REQUIRE((target = XObject_create()) != NULL);
    key = XString_create_utf8("auditProp");
    XQ_REQUIRE(key != NULL);

    /* 目标对象带一个动态属性（Qt 的 QObject::setProperty 语义）。
       **返回值恒 false**：本框架尚无静态属性层，动态写入的返回值表示
       「是否命中静态属性」（XObject.h 的契约 + XObject.c 的实现注释；
       既有 Test/QtAlign/XObjectAlignTest.c 的 setPropertyQtSemantics
       同款断言）。 */
    XQ_CHECK(!XObject_setProperty(target, key, XVariant_create_int(7)));

    waiting = XState_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                XState_ExclusiveStates, (XState*)machine);
    done = XFinalState_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XState*)machine);
    XQ_REQUIRE(waiting != NULL && done != NULL);

    /* 进入 waiting 时把属性改成 99（Qt QState::assignProperty）。
       assignProperty **拷贝**入参值（XState.c 的 XVariant_create_copy），
       调用方仍持有自己那份 ⇒ 需自行释放。 */
    assignValue = XVariant_create_int(99);
    XQ_REQUIRE(assignValue != NULL);
    XQ_CHECK(XState_assignProperty(waiting, target, key, assignValue));
    XClassDelete((XClass*)assignValue);
    /* 恢复策略：Qt QStateMachine::globalRestorePolicy（缺省
     * DontRestoreProperties；这里显式打开）。 */
    XStateMachine_setGlobalRestorePolicy(machine, XState_RestoreProperties);

    type = (XEventType)XEvent_registerEventType(-1);
    trans = xaw_makeTransition(waiting, type);
    XQ_REQUIRE(trans != NULL);
    XQ_CHECK(XAbstractTransition_setTargetState((XAbstractTransition*)trans,
                                                (XAbstractState*)done));
    XQ_CHECK(XState_addTransition(waiting, (XAbstractTransition*)trans));

    XState_setInitialState((XState*)machine, (XAbstractState*)waiting);
    XStateMachine_start(machine);
    xaw_pumpEvents();

    /* 进入状态 ⇒ 属性被赋成 99（旧值 7 已快照）。 */
    {
        XVariant* v = XObject_property_const(target, key);
        XQ_REQUIRE(v != NULL);
        XQ_EQ_I64(XVariant_toInt(v), 99);
    }

    /* 状态内被外部改写 ⇒ 恢复必须回到**入口快照** 7，而不是 55。 */
    XQ_CHECK(!XObject_setProperty(target, key, XVariant_create_int(55)));

    posted = XStateMachine_postDelayedEvent(machine, XEvent_create(type), 0);
    XQ_CHECK(posted >= 0);
    xaw_pumpEvents();

    {
        XVariant* v = XObject_property_const(target, key);
        XQ_REQUIRE(v != NULL);
        XQ_CHECK_MSG(XVariant_toInt(v) == 7,
                     "退出状态应恢复进入时的快照 7（实得 %d）",
                     XVariant_toInt(v));
    }

    XClassDelete((XClass*)key);
    XClassDelete((XClass*)target);
    XClassDelete((XClass*)machine);
}

/* ==================== ② 资源回落段走公开的默认提供者入口 ==================== */

#if XTEXTDOCUMENT_ON

/** @brief 进程级默认资源提供者（借用返回常量串）。 */
static int g_xawProviderCalls;    /**< 被调次数。 */
static void* g_xawProviderUser;   /**< 收到的 userData。 */
static const char* g_xawProviderValue = "default-value";

static const void* xaw_defaultProvider(void* userData, int type,
                                       const char* url)
{
    (void)type;
    (void)url;
    ++g_xawProviderCalls;
    g_xawProviderUser = userData;
    return (const void*)g_xawProviderValue;
}

/**
 * @brief ② 资源回落段与公开的默认提供者入口**同源**。
 * @details 覆盖点：`XTextDocument_defaultResourceProvider`（XTextDocument.h:
 *          1243，对标 Qt 的 static `defaultResourceProvider()`）是进程级
 *          默认提供者的**公开只读入口**；生产回落段
 *          （XTextDocument.c 的 `xtd_resourceAskProvider`）此前直读静态
 *          变量 ⇒ 该公开 API 生产零消费；现改为经公开入口取。
 *
 *          可观测契约（Qt qtextdocument.cpp:2151-2168 的 resource() 回落
 *          段同款）：未设文档级提供者的文档查资源表未命中 ⇒ 问进程级默认
 *          提供者；提供者收到的 userData 与公开 getter 报告的是**同一个**；
 *          公开 setter 清除后回落段立即不再命中。
 */
XQ_TEST(XAuditWiring, defaultProviderRoutesThroughPublicAccessor)
{
    XTextDocument* doc;
    XTextDocument* docWithProvider;
    void* user = NULL;
    const void* hit;

    doc = XTextDocument_create();
    docWithProvider = XTextDocument_create();
    XQ_REQUIRE(doc != NULL && docWithProvider != NULL);

    g_xawProviderCalls = 0;
    g_xawProviderUser = NULL;

    /* 公开入口读到的就是刚注册的提供者与 userData。 */
    XTextDocument_setDefaultResourceProvider(xaw_defaultProvider, &g_xawProviderCalls);
    XQ_CHECK(XTextDocument_defaultResourceProvider(&user) ==
             xaw_defaultProvider);
    XQ_CHECK(user == &g_xawProviderCalls);

    /* 生产回落段命中默认提供者，且它拿到的 userData 与公开 getter 同源。 */
    hit = XTextDocument_resource(doc, XTDResourceType_UserResource,
                                 "probe://audit");
    XQ_CHECK(hit == (const void*)g_xawProviderValue);
    XQ_EQ_I64(g_xawProviderCalls, 1);
    XQ_CHECK_MSG(g_xawProviderUser == &g_xawProviderCalls,
                 "回落段传给提供者的 userData 应与公开 getter 报告的一致");

    /* 文档级提供者存在时**不再问**默认级（Qt 同：resource() 的
     * `if (d->resourceProvider) … else if (default…)`）。 */
    XTextDocument_setResourceProvider(docWithProvider, xaw_defaultProvider,
                                      &g_xawProviderCalls);
    hit = XTextDocument_resource(docWithProvider, XTDResourceType_UserResource,
                                 "probe://audit");
    XQ_CHECK(hit == (const void*)g_xawProviderValue);
    XQ_EQ_I64(g_xawProviderCalls, 2); /* 只有文档级被问了一次 */

    /* 公开 setter 清除 ⇒ 生产回落段立即不再命中（写/读同源）。 */
    XTextDocument_setDefaultResourceProvider(NULL, NULL);
    XQ_CHECK(XTextDocument_defaultResourceProvider(&user) == NULL);
    hit = XTextDocument_resource(doc, XTDResourceType_UserResource,
                                 "probe://audit");
    XQ_CHECK(hit == NULL);
    XQ_EQ_I64(g_xawProviderCalls, 2); /* 清除后不再调用 */

    XClassDelete((XClass*)docWithProvider);
    XClassDelete((XClass*)doc);
}

#endif /* XTEXTDOCUMENT_ON */

/* ==================== ③ layoutEnabled 闸：关掉布局 ⇒ 不重排 ==================== */

#if XTEXTDOCUMENT_ON

/** @brief 16px 轮廓字体（与 Test/QtAlign/XTextPrintAlignTest.c 同款）。 */
static void xaw_makeFont(XFont* font)
{
    XFont_init(font);
    XFont_setFamily(font, "XFontOutlineCommon");
    XFont_setPixelSize(font, 16);
}

/** @brief 建一个带字体、绑定文档的独立布局器（调用方删除）。 */
static XTextDocumentLayout* xaw_makeLayout(XTextDocument* doc)
{
    XTextDocumentLayout* lay =
        XTextDocumentLayout_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XFont font;
    if (!lay) return NULL;
    xaw_makeFont(&font);
    XTextDocumentLayout_setFont(lay, &font);
    XClassDeinit((XClass*)&font);
    XTextDocumentLayout_setDocument(lay, doc);
    return lay;
}

/**
 * @brief ③ 关掉布局 ⇒ 文档变更**不重排**；重新打开 ⇒ 补排。
 * @details 覆盖点：`XTextDocument_isLayoutEnabled`（XTextDocument.h:1064）
 *          此前只有 getter/clone 读，排版路径一律不查 ⇒ 关掉布局后文档
 *          照排照画。现按 Qt 6.8 `QTextDocumentPrivate::canLayout()`
 *          （qtextdocument_p.h:298：`layoutEnabled && !pageSize.isNull()`）
 *          加闸。
 *
 *          本机 Qt 6.8.0 offscreen 探针（/tmp/qtprobe/probe1.cpp）实测：
 *          - 排过版后 `setLayoutEnabled(false)` ⇒ `documentSize()` **保留
 *            上次值**（71.4375×62 不变）、`blockBoundingRect` 变
 *            (0,0,0,0)（Qt 的 canLayout 闸，qtextdocumentlayout.cpp:4115）；
 *          - `setPageSize(QSizeF(0,0))`（pageSize 为 null）⇒ 从未排过版
 *            ⇒ `documentSize()` 为 (0,0)。
 *
 *          另：Qt `QTextDocument::setLayoutEnabled`（qtextdocument.cpp:
 *          677-685）**重新启用**时通知布局器整篇重排
 *          （`d->lout->documentChanged(0, 0, d->length())`）⇒ 重新打开后
 *          尺寸应随新内容变化。
 */
XQ_TEST(XAuditWiring, layoutEnabledGatesRelayout)
{
    XTextDocument* doc;
    XTextDocumentLayout* lay;
    XSizeF before;
    XSizeF after;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    lay = xaw_makeLayout(doc);
    XQ_REQUIRE(lay != NULL);

    /* 缺省 layoutEnabled=true（Qt 缺省 true，qtextdocument.cpp:660/690）。 */
    XQ_CHECK(XTextDocument_isLayoutEnabled(doc));

    XTextDocument_appendText(doc, "hello", NULL);
    before = XTextDocumentLayout_documentSize(lay);
    XQ_CHECK_MSG(before.width > 0.0f,
                 "排过版后 documentSize 宽度应 > 0（实得 %f）",
                 (double)before.width);

    /* 关掉布局 ⇒ 后续文档变更不重排（canLayout 闸）。 */
    XTextDocument_setLayoutEnabled(doc, false);
    XQ_CHECK(!XTextDocument_isLayoutEnabled(doc));
    XTextDocument_appendText(doc, " a much longer tail of words", NULL);
    after = XTextDocumentLayout_documentSize(lay);
    XQ_CHECK_MSG((int)(after.width + 0.5) == (int)(before.width + 0.5),
                 "关闭布局后 documentSize 应保留上次值（before=%f after=%f）",
                 (double)before.width, (double)after.width);

    /* 重新打开 ⇒ Qt 同款通知整篇重排 ⇒ 尺寸随新内容变化。 */
    XTextDocument_setLayoutEnabled(doc, true);
    XQ_CHECK(XTextDocument_isLayoutEnabled(doc));
    after = XTextDocumentLayout_documentSize(lay);
    XQ_CHECK_MSG((int)(after.width + 0.5) != (int)(before.width + 0.5),
                 "重新打开布局后应补排（before=%f after=%f）",
                 (double)before.width, (double)after.width);

    XClassDelete((XClass*)lay);
    XClassDelete((XClass*)doc);

    /* pageSize 为 null（宽高同时 0）⇒ canLayout 为假 ⇒ 从未排过版 ⇒
     * 尺寸 0×0（Qt 探针实测同款）。 */
    {
        XTextDocument* doc2 = XTextDocument_create();
        XTextDocumentLayout* lay2;
        XSizeF zero;
        XSizeF ps;
        XQ_REQUIRE(doc2 != NULL);
        ps.width = 0.0f;
        ps.height = 0.0f;
        XTextDocument_setPageSize(doc2, ps);
        lay = xaw_makeLayout(doc2);
        XQ_REQUIRE(lay != NULL);
        XTextDocument_appendText(doc2, "hello", NULL);
        zero = XTextDocumentLayout_documentSize(lay);
        XQ_CHECK_MSG(zero.width == 0.0f && zero.height == 0.0f,
                     "pageSize 为 null 时不应排版（实测 %f×%f）",
                     (double)zero.width, (double)zero.height);
        XClassDelete((XClass*)lay);
        XClassDelete((XClass*)doc2);
    }
}

#endif /* XTEXTDOCUMENT_ON */

/* ==================== ④ 列表缩进 = 层级 × 文档 indentWidth ==================== */

#if XGUI_ON && XWIDGET_ON && XTEXTEDIT_ON && XTEXTDOCUMENT_ON

/**
 * @brief 抓一幅离屏图，统计「正文起笔列之前」的墨点最左列（物理像素）。
 * @param bandRight 逻辑列右边界（正文起笔列 = 2 + 层级 × indentWidth）。
 * @param outMinX 输出的最左墨点物理列（无墨点时 -1）。
 * @details 列表标记（bullet）画在「内容盒左缘 − 一个空格宽 − 标记宽」
 *          （Qt QTextDocumentLayout::drawList 的 xoff 口径，
 *          qtextdocumentlayout.cpp:2099-2235），故正文起笔列之前只有标记
 *          ——该带的墨点最左列即标记左缘。
 */
static void xaw_scanMarkerMinX(XTextEdit* te, int bandRight, int* outMinX)
{
    XImage* img;
    int iw;
    int ih;
    int w;
    int s;
    int x;
    int y;
    *outMinX = -1;
    if (!te) return;
    img = XWidget_grab((XWidget*)te);
    if (!img) return;
    w = XWidget_width((XWidget*)te);
    iw = XImage_width(img);
    ih = XImage_height(img);
    s = (w > 0 && iw >= w) ? (iw + w - 1) / w : 1; /* dpr 取整倍数。 */
    for (y = s; y < ih; ++y) {
        for (x = s; x < bandRight * s && x < iw; ++x) {
            if (XImage_pixel(img, x, y) == 0xFFFFFFFFu) continue;
            if (*outMinX < 0 || x < *outMinX) *outMinX = x;
            break;
        }
    }
    XClassDelete((XClass*)img);
}

/** @brief 建一个 320×140、24px 字号的预览态 XTextEdit（Markdown 源文）。 */
static XTextEdit* xaw_makeEditor(const char* md)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XFont f;
    if (!te) return NULL;
    f = XWidget_font((XWidget*)te);
    XFont_setPixelSize(&f, 24);
    XWidget_setFont((XWidget*)te, &f);
    XClassDeinit((XClass*)&f);
    XWidget_resize((XWidget*)te, 320, 140);
    XTextEdit_setMarkdown(te, md);
    XTextEdit_setRichPreview(te, true);
    return te;
}

/**
 * @brief ④ 列表缩进随文档的 indentWidth 变化（层级 × indentWidth）。
 * @details 覆盖点：`XTextDocument_indentWidth`（XTextDocument.h:1052）
 *          此前只有 getter/clone 读，列表缩进写死常量 24 ⇒ 该属性生产
 *          零消费、可见缩进与 Qt 不符。现按 Qt 6.8
 *          `QTextDocumentLayoutPrivate::blockIndent`
 *          （qtextdocumentlayout.cpp:842-858：
 *          `return QFixed::fromReal(indent * scale * document->indentWidth());`）
 *          取「层级 × indentWidth」。
 *
 *          Qt 侧「列表层级就是 indent 单位数」的依据：HTML 导入器把层级
 *          写进 listFormat.indent（qtextdocumentfragment.cpp:705-709
 *          `++indent; listFmt.setIndent(indent);`）。
 *
 *          本机 Qt 6.8.0 offscreen 探针（/tmp/qtprobe/probe2.cpp）实测：
 *          `QTextDocument::indentWidth()` 缺省 **40**（setIndentWidth(20)
 *          后返回 20）⇒ 层级 1 的列表项左缩进 = 1 × 40。
 *
 *          断言用**相对位移**（不写死像素）：把 indentWidth 从 40 改成
 *          100，列表标记应整体右移 60px（= 层级 1 × ΔindentWidth）。
 *          写死常量的旧实现位移为 0 ⇒ 本断言能真实区分。
 */
XQ_TEST(XAuditWiring, listIndentFollowsIndentWidth)
{
    XTextEdit* te;
    XTextDocument* doc;
    int minX40;
    int minX100;

    te = xaw_makeEditor("- a");
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* Qt 缺省 indentWidth=40（探针实测）。 */
    XQ_CHECK((int)(XTextDocument_indentWidth(doc) + 0.5) == 40);

    /* 层级 1 的正文起笔列 = 2（XTE_RICH_LEFT）+ 1 × 40 = 42。 */
    xaw_scanMarkerMinX(te, 42, &minX40);
    XQ_CHECK_MSG(minX40 > 0, "等级 1 列表标记应绘制（minX=%d）", minX40);

    /* indentWidth 40 → 100：标记应右移 60px（层级 1 × Δ）。 */
    XTextDocument_setIndentWidth(doc, 100.0);
    xaw_scanMarkerMinX(te, 102, &minX100);
    XQ_CHECK_MSG(minX100 > 0, "改宽后列表标记应仍绘制（minX=%d）", minX100);

    /* 位移量按物理像素比较（dpr 整数倍 ⇒ 物理位移 = 逻辑位移 × dpr）。 */
    {
        int dpr = 1;
        int imgW = 0;
        int w = XWidget_width((XWidget*)te);
        XImage* probe = XWidget_grab((XWidget*)te);
        if (probe) {
            imgW = XImage_width(probe);
            XClassDelete((XClass*)probe);
        }
        if (w > 0 && imgW > 0)
            dpr = (imgW + w - 1) / w;
        XQ_CHECK_MSG(minX100 - minX40 == 60 * dpr,
                     "列表缩进应随 indentWidth 位移 60px（实测 %d，dpr=%d）",
                     minX100 - minX40, dpr);
    }

    XClassDelete((XClass*)te);
}

#endif /* XGUI_ON && XWIDGET_ON && XTEXTEDIT_ON && XTEXTDOCUMENT_ON */

/* ==================== ⑤ 垂直表头（行号列）补选择模型消费 ==================== */

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

/** @brief 捕获表头段选项的样式（只记 state/section，不绘制内容）。 */
XCLASS_DEFINE_BEGING(XAuditWiring_CaptureStyle)
XCLASS_DEFINE_EXTEND_END(XAuditWiring_CaptureStyle, XStyle);

typedef struct XAuditWiring_CaptureStyle
{
    XStyle m_base; /**< 基类；必须第一个。 */
} XAuditWiring_CaptureStyle;

static int g_xawVState[8];   /**< 垂直段最近一次捕获的 option state。 */
static bool g_xawVSeen[8];   /**< 垂直段是否被捕获。 */

static void xawStyle_captureDrawControl(XStyle* self, int ce,
                                         const XStyleOption* option,
                                         XPainter* painter,
                                         const XWidget* widget)
{
    (void)self;
    (void)painter;
    (void)widget;
    /* [2026-12-10 返修] 捕获面从单趟 CE_Header 扩成
     * 「CE_Header ∨ CE_HeaderSection」：XTableWidget 的行号列段带自
     * [ROWQSS 2026-12-10] 起直发两趟 CE_HeaderSection + CE_HeaderLabel
     * （XTableWidget.c:6360/:6368 实读；选项 :6271 init 成
     * CE_HeaderSection；widget 实参仍是宿主 XTableWidget）——探针原条件
     * 只认 CE_Header，从此收不到行号列 ⇒ 本用例 4 条状态位断言失配
     * （基线复现：--test qt-align --filter=XAuditWiring 报
     * :688/:689/:701/:703 四条 FAIL）。
     * Qt 依据（本机 6.8.3 源码实读）：QCommonStyle 的 CE_Header 分支
     * 内部就是这两趟分派——qcommonstyle.cpp:2193 `case CE_Header:`、
     * :2197 `proxy()->drawControl(CE_HeaderSection, header, p, widget);`、
     * :2207 `proxy()->drawControl(CE_HeaderLabel, &subopt, p, widget);`
     * ⇒ 单趟与两趟是同一绘制流的两种投递面，捕获面必须两者都认。
     * CE_HeaderLabel 不记：与 Section 趟同一 option（同 state），重复
     * 记录无增益；CE_Header 保留：裸视图 XHeaderView 仍单趟
     * （XHeaderView.c:1325 init、:1482 draw，本机实读）。手法同
     * XTableWidgetAlignTest.c ⑯ XQTwRowOldPathStyle 的捕获条件
     * （该文件 :2063 `if (ce == XStyleCE_HeaderSection)`）。 */
    if ((ce == XStyleCE_Header || ce == XStyleCE_HeaderSection) &&
        option && option->m_optionType == XStyleOptionType_Header) {
        const XStyleOptionHeader* hdr = (const XStyleOptionHeader*)option;
        /* 只认**垂直**表头段：方向位 1 = Qt::Vertical（行号列）。
           方向位是 Qt `QStyleOptionHeader::orientation` 的同源字段
           （qstyleoption.h）；Qt 的 QHeaderView::paintSection
           （qheaderview.cpp:2958 `void QHeaderView::paintSection(...)`）
           末尾 `style()->drawControl(QStyle::CE_Header, &opt, painter,
           this)`（:2984，本机实读）经 QCommonStyle 内部折成上面两趟。
           角按钮走 CE_Header（XTableView.c:753 init、:767 draw，本机
           实读），但其 m_section 取 init 缺省 -1、m_orientation 取
           缺省 0（XStyleOption.c:226/:235 实读）⇒ 本过滤把两者分开。 */
        if (hdr->m_orientation == 1 && hdr->m_section >= 0 &&
            hdr->m_section < 8) {
            g_xawVState[hdr->m_section] = (int)hdr->m_base.m_state;
            g_xawVSeen[hdr->m_section] = true;
        }
    }
}

static XVtable* XAuditWiring_CaptureStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAuditWiring_CaptureStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl,
                             xawStyle_captureDrawControl);
    return XVTABLE_DEFAULT;
}

/** @brief 堆上建捕获样式（调用方 XClassDelete）。 */
static XAuditWiring_CaptureStyle* xawStyle_create(void)
{
    XAuditWiring_CaptureStyle* style = (XAuditWiring_CaptureStyle*)
        XMemory_malloc(sizeof(XAuditWiring_CaptureStyle),
                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XStyle_init(&style->m_base);
    XClassSetVtable(style, XAuditWiring_CaptureStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}

/** @brief 清空捕获缓冲。 */
static void xawStyle_reset(void)
{
    XMemset(g_xawVState, 0, sizeof(g_xawVState));
    XMemset(g_xawVSeen, 0, sizeof(g_xawVSeen));
}

/** @brief 离屏抓整表一遍（XWidget_grab 同步重绘 ⇒ 派发 paint）。 */
static bool xawStyle_renderOnce(XTableWidget* tw)
{
    XImage* grabbed;
    if (!tw) return false;
    grabbed = XWidget_grab((XWidget*)tw);
    if (grabbed) XClassDelete((XClass*)grabbed);
    return grabbed != NULL;
}

/**
 * @brief ⑤ 行号列（垂直表头）按选择模型补 State_On / State_Sunken。
 * @details 覆盖点：`XItemSelectionModel_rowIntersectsSelection`
 *          （XItemSelectionModel.h:259）与 `isRowSelected`（:232）此前
 *          **生产零消费**——水平表头高亮路径用了对称的
 *          `columnIntersectsSelection`/`isColumnSelected`，而垂直表头
 *          （行号列）自绘段完全不查选择模型 ⇒ 行向对称消费端缺失。
 *
 *          Qt 6.8 原文（垂直表头分支）：
 *          - `QHeaderView::initStyleOptionForIndex`（qheaderview.cpp:
 *            2868-2878）：状态分支由 `clickableSections` 门控（:2868），
 *            `highlightSelected`（= highlightSections）开启时按选择模型
 *            补位——段内**相交** ⇒ State_On（:2874-2875）、**整段选中**
 *            再补 State_Sunken（:2876-2877）；
 *          - `QHeaderViewPrivate::sectionIntersectsSelection`
 *            （qheaderview_p.h:115-117）：**垂直方向取
 *            `rowIntersectsSelection`**；
 *          - `QHeaderViewPrivate::isSectionSelected`（qheaderview.cpp:
 *            3439-3442）：**垂直方向取 `isRowSelected`**。
 *          - 段带绘制走 CE_Header（Qt `QHeaderView::paintSection`
 *            末尾 `style()->drawControl(QStyle::CE_Header, &opt, painter,
 *            this)`，qheaderview.cpp:2958/:2984 本机实读；QCommonStyle
 *            在该趟内部再折成 CE_HeaderSection + CE_HeaderLabel 两趟，
 *            qcommonstyle.cpp:2193/:2197/:2207 实读）。本框架：裸视图
 *            XHeaderView 仍单趟 CE_Header（XHeaderView.c:1325/:1482
 *            实读）；XTableWidget 的行号列自 [ROWQSS 2026-12-10] 直发
 *            两趟（XTableWidget.c:6360/:6368 实读）⇒ 本探针同时捕获
 *            两面（见 xawStyle_captureDrawControl 的返修注记）。
 *
 *          本机 Qt 6.8.0 offscreen 探针（/tmp/qtprobe/probe3.cpp）实测：
 *          Qt 自己的 Fusion 样式**不消费** State_On（CE_HeaderSection 只把
 *          State_Sunken 转给 qDrawShadePanel，qcommonstyle.cpp:2218-2222），
 *          故行号列在 Qt 里选中前后**像素相同**——可见高亮是本框架的既定
 *          选择（XCommonStyle.c 的 xcs_drawHeaderSection：State_On ⇒
 *          Highlight 底），本用例断言的是**状态位**（与水平表头的 K-69
 *          用例同款捕获手法），不是像素。
 */
XQ_TEST(XAuditWiring, verticalHeaderCarriesSelectionState)
{
    XTableWidget* tw;
    XAuditWiring_CaptureStyle* style;
    XItemSelectionModel* sm;
    XHeaderView* vh;

    tw = XTableWidget_create_size(XCLASS_DEFAULT_MEMORY_TYPE, 3, 2, NULL, 0);
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 3);
    XTableWidget_setColumnCount(tw, 2);
    XWidget_resize((XWidget*)tw, 320, 200);

    vh = XTableView_verticalHeader(&tw->m_base);
    XQ_REQUIRE(vh != NULL);
    /* QTableView 自建表头 clickable/highlight 缺省 true（Qt 口径：
     * qtableview.cpp:582 setSectionsClickable(true)）。 */
    XQ_CHECK(XHeaderView_sectionsClickable(vh));
    XQ_CHECK(XHeaderView_highlightSections(vh));

    style = xawStyle_create();
    XQ_REQUIRE(style != NULL);
    XWidget_setStyle((XWidget*)tw, (XStyle*)style);

    sm = XAbstractItemView_selectionModel(&tw->m_base.m_base);
    XQ_REQUIRE(sm != NULL);

    /* ① 选一格 (1,0) ⇒ 行 1 **相交** ⇒ State_On（未整行 ⇒ 无 Sunken）。 */
    XQ_CHECK(XItemSelectionModel_select(sm, 1, 0,
                                        XItemSelectionModelSelectionFlag_Clear |
                                            XItemSelectionModelSelectionFlag_Select));
    xawStyle_reset();
    XQ_CHECK(xawStyle_renderOnce(tw));
    XQ_CHECK_MSG(g_xawVSeen[1], "行号列第 1 段应被绘制捕获");
    XQ_CHECK_MSG((g_xawVState[1] & XStyleState_On) != 0,
                 "行内相交应补 State_On（state=%d）", g_xawVState[1]);
    XQ_CHECK_MSG((g_xawVState[1] & XStyleState_Sunken) == 0,
                 "非整行选中不应补 State_Sunken（state=%d）", g_xawVState[1]);
    XQ_CHECK_MSG(!g_xawVSeen[0] || (g_xawVState[0] & XStyleState_On) == 0,
                 "未选中的行不应补 State_On");

    /* ② 补选 (1,1) ⇒ 行 1 **整行选中** ⇒ 再补 State_Sunken。 */
    XQ_CHECK(XItemSelectionModel_select(sm, 1, 1,
                                        XItemSelectionModelSelectionFlag_Select));
    xawStyle_reset();
    XQ_CHECK(xawStyle_renderOnce(tw));
    XQ_CHECK_MSG((g_xawVState[1] & XStyleState_On) != 0,
                 "整行选中仍应带 State_On（state=%d）", g_xawVState[1]);
    XQ_CHECK_MSG((g_xawVState[1] & XStyleState_Sunken) != 0,
                 "整行选中应补 State_Sunken（state=%d）", g_xawVState[1]);

    /* ③ 关掉 highlightSections ⇒ 不再补位（Qt :2873 的 else if 门）。 */    XHeaderView_setHighlightSections(vh, false);
    xawStyle_reset();
    XQ_CHECK(xawStyle_renderOnce(tw));
    XQ_CHECK_MSG((g_xawVState[1] & XStyleState_On) == 0,
                 "关 highlight 后不应补 State_On（state=%d）", g_xawVState[1]);
    XQ_CHECK_MSG((g_xawVState[1] & XStyleState_Sunken) == 0,
                 "关 highlight 后不应补 State_Sunken（state=%d）",
                 g_xawVState[1]);

    /* 样式由调用方拥有：先摘再删（与 Test/QtAlign/XTableWidgetAlignTest.c
     * 的 K-69 用例同款，否则捕获样式泄漏 ⇒ 触发运行器 [LEAK] 门）。 */
    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)tw);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
