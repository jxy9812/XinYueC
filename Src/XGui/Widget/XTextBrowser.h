/**
 * @file       XTextBrowser.h
 * @brief      XTextBrowser 富文本浏览控件（对标 Qt 6.8 QTextBrowser
 *             核心公共 API）。
 * @details    继承 XTextEdit（对标 QTextBrowser 继承 QTextEdit），
 *             默认只读；增加源导航 API（setSource/source/backward/
 *             forward/home/reload）与导航信号。setSource 记录 URL、
 *             经 loadResource 读取资源（委托文档级 XTextDocument_loadResource
 *             的单一加载链）并按类型呈现（Html ⇒ setHtml、Markdown ⇒
 *             setMarkdown），随后触发 sourceChanged。渲染子集为只读
 *             富文本预览（含 anchor 点击/悬停信号）。
 *             导航历史以容量上限 50 的环形数组承载，压满后新条目
 *             环形覆盖最老条目（对标浏览器历史上限行为）。
 * @note       模块总开关 XTEXTBROWSER_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 */
#ifndef XTEXTBROWSER_H
#define XTEXTBROWSER_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include "XGuiConfig.h"
#if XPLAINTEXTEDIT_ON
#include "XTextEdit.h"
#endif
#include "XStringList.h"

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTBROWSER_ON

XCLASS_DEFINE_BEGING(XTextBrowser)
/** @brief 资源加载虚槽（对标 QTextBrowser::loadResource **virtual
 *         override**，qtextbrowser.h:40；〔2026-11-21 开放〕）。
 *  @details Qt 里它是 `QTextEdit::loadResource` 的**重实现**：把 URL 解析
 *           成本地文件名（findFile 次序，qtextbrowser.cpp:141-172），
 *           读出字节后以 QByteArray 返回，读不到返回无效 QVariant
 *           （qtextbrowser.cpp:1138-1155）。
 *           本框架基类缺省保持既有行为：绝对路径直接用、相对名依次拼
 *           searchPaths，字节读取/解码/缓存委托文档级入口
 *           `XTextDocument_loadResource`；单文件上限 512 MiB
 *           （`XTB_RESOURCE_MAX_BYTES`；旧版 4 MiB 是 X 自加偏差，Qt 的
 *           QFile::readAll 无业务上限，仅 QByteArray::maxSize() 理论约束）。
 *           〔2026-11-21 开放〕此前本入口是普通函数、不在虚表 ⇒ 派生浏览器
 *           无法覆写 ⇒ 矩阵 §2 登记的「能力面缺口」。现提为虚槽，派生类
 *           在 `XVTABLE_OVERLOAD_DEFAULT(EXTextBrowser_LoadResource, …)`
 *           挂自己的实现即可；槽内要回落基类口径用
 *           `XClass_Parent(XTextBrowser, EXTextBrowser_LoadResource,
 *           XVariant*(*)(const XTextBrowser*, int, const char*))`。
 *  @note    槽号追加在父类（XTextEdit）之后、既有槽位序不变；本槽与父类
 *           的 `EXTextEdit_LoadResource` 是**两个独立槽**（浏览器语义与
 *           富文本编辑器不同，Qt 亦为各自 override）。 */
XCLASS_DEFINE_ENUM(XTextBrowser, LoadResource) = XCLASS_VTABLE_GET_SIZE(XTextEdit),
XCLASS_DEFINE_END(XTextBrowser)

typedef struct XTextBrowser
{
    XTextEdit m_base;  /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
#if XTEXTDOCUMENT_ON
    XTextDocument* m_textDoc; /**< 富文本文档。 */
#endif
    XString** m_history;    /**< 历史环形数组（对象拥有；容量上限 50，
                                  满后环形覆盖最老条目）。 */
    int* m_historyTypes;    /**< 与 m_history 平行的每条目资源类型
                                  （XTDResourceType；对象拥有；同环形下标）。 */
    XString* m_source;      /**< 当前源 URL（对象拥有）。 */
    XStringList* m_searchPaths; /**< 资源搜索路径列表（拥有；对标 searchPaths）。 */
    XString* m_hoverAnchor; /**< 悬停锚点去重承载（对象拥有；NULL=无；
                                  对标 Qt 悬停高亮只在进出链接时发射）。 */
    /* [内存治理 2026-10-11] 短整型值：环形历史计数/容量/物理起点
       （XTB_HISTORY_MAX=50）收 int16_t；historyIndex 有 -1 哨兵
       （XTextBrowser.c:101 `m_historyIndex < 0` 判无历史），
       用 int16_t 保留符号。 */
    int16_t m_historyCount;
    int16_t m_historyIndex;
    int16_t m_historyCapacity;
    int16_t m_historyStart;     /**< 环形数组中逻辑第 0 条的物理下标。 */
    /* [内存治理 2026-10-11] 标志位字：4 个 bool 合并 1 字。 */
    uint32_t m_openLinks : 1;       /**< 链接可点击（默认 true）。 */
    uint32_t m_openExternalLinks : 1; /**< 外链自动打开开关（默认 false；对标 openExternalLinks）。 */
    uint32_t m_backwardAvailable : 1; /**< 最近一次后退可用状态记录（Qt 同值
                                         导航也发信号；此字段仅记录不抑制）。 */
    uint32_t m_forwardAvailable : 1;  /**< 最近一次前进可用状态记录（同上）。 */
    uint32_t m_textBrowserFlagsUnused : 28; /**< 保留位。 */
    /* [B7 尾部追加] 历史条目标题（与 m_history 平行的环形数组；对象拥有；
     * 与 m_historyTypes 同一下标映射）。标题在导航时取文档 DocumentTitle
     * （对标 QTextBrowserPrivate::HistoryEntry::title =
     * documentTitle()，qtextbrowser.cpp:832-836），无标题为空串。
     * 尾部追加：既有字段顺序不变（本结构体无位置初始化器，
     * XTextBrowser_init 整体 XMemset）。 */
    XString** m_historyTitles;
} XTextBrowser;

/**
 * @brief      初始化类虚函数表（对标 Qt 的 metaObject 构建过程）。
 */
XVtable* XTextBrowser_class_init(void);
/**
 * @brief      初始化控件（对标构造函数）。
 */
void XTextBrowser_init(XTextBrowser* self, XWidget* parent, XWidgetFlags flags);
#define XTextBrowser_create(parent, flags) XTextBrowser_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      按指定内存类型创建控件实例。
 */
XTextBrowser* XTextBrowser_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/**
 * @brief      设置浏览源 URL（对标 setSource(const QUrl&)）。
 * @details    等价的单参重载：资源类型按 Qt 规则自动判定
 *             （.md/.mkd/.markdown ⇒ MarkdownResource，其余 HtmlResource；
 *             qtextbrowser.cpp:277-287）。逐条导航历史记录该类型。
 */
void XTextBrowser_setSource(XTextBrowser* self, const char* url);
/**
 * @brief      设置浏览源 URL 并显式指定资源类型（对标
 *             setSource(const QUrl&, QTextDocument::ResourceType)，
 *             qtextbrowser.h:72）。
 * @details    与 Qt 一致：type 传 UnknownResource(0) 时按扩展名推断
 *             （见单参版本）；非 Unknown 时原样记录。加载成功的资源经
 *             loadResource 读入并按类型呈现（HtmlResource ⇒ setHtml、
 *             MarkdownResource ⇒ setMarkdown）。
 * @param      self 目标控件；NULL 无操作。
 * @param      url 源 URL / 文件路径（UTF-8）。
 * @param      type XTDResourceType 取值。
 * @return     无返回值。
 */
void XTextBrowser_setSource_2(XTextBrowser* self, const char* url, int type);
/**
 * @brief      获取当前浏览源 URL（对标 source）。
 */
const char* XTextBrowser_source(const XTextBrowser* self);

/**
 * @brief      设置富文本内容（渲染子集；对标 QTextBrowser::setHtml）。
 * @details    委托基类 XTextEdit_setHtml：以渲染子集（b/i/u/s、
 *             font color/size、br、p align、a href，嵌套上限一层）
 *             解析并进入只读富文本预览；浏览器编辑器恒只读。链接悬停
 *             高亮/手型光标随预览绘制生效，点击按 Qt activateAnchor 决策
 *             （qtextbrowser.cpp:199-238）：外链交平台外开且不发
 *             anchorClicked，本地 scheme 内链导航并发信号。
 * @param      self 目标控件指针；NULL 无操作。
 * @param      html UTF-8 HTML 文本；NULL 视为空串。
 * @return     无返回值。
 */
void XTextBrowser_setHtml(XTextBrowser* self, const char* html);

/** @brief 浏览源类型（对标 QTextDocument::ResourceType；数值逐项一致）。
 *  @note  数值直接写字面量（与 XTDResourceType 同值），避免本头文件依赖
 *         XTEXTDOCUMENT_ON（XTextDocument.h 在该开关关闭时不提供枚举）。 */
typedef enum XTextBrowserSourceType
{
    XTextBrowserSourceType_Unknown   = 0,   /**< UnknownResource：无源/未知。 */
    XTextBrowserSourceType_Html      = 1,   /**< HtmlResource：HTML 文档。 */
    XTextBrowserSourceType_Image     = 2,   /**< ImageResource：图片资源。 */
    XTextBrowserSourceType_StyleSheet= 3,   /**< StyleSheetResource：样式表。 */
    XTextBrowserSourceType_Markdown  = 4,   /**< MarkdownResource：.md/.mkd/.markdown 自动判定。 */
    XTextBrowserSourceType_User      = 100  /**< UserResource：用户资源。 */
} XTextBrowserSourceType;

/**
 * @brief      返回当前源类型（对标 QTextBrowser::sourceType）。
 * @details    Qt 按导航栈顶条目记录的资源类型返回，栈空返回
 *             UnknownResource（qtextbrowser.cpp:751-758）。旧版本库恒返回
 *             Url/Unknown 两值（Url 是 Qt 没有的类型），已改为逐条记录
 *             setSource 时的 ResourceType（含扩展名推断与显式 setSource_2
 *             类型），后退/前进恢复对应条目的类型。
 * @param      self 目标控件指针；可为 NULL。
 * @return     源类型枚举；从未设置源（导航历史为空）或 self 为 NULL
 *             返回 XTextBrowserSourceType_Unknown。
 */
XTextBrowserSourceType XTextBrowser_sourceType(const XTextBrowser* self);

/**
 * @brief      加载资源（对标 QTextBrowser::loadResource，
 *             qtextbrowser.cpp:1138-1155）。
 * @details    Qt 把 URL 解析成本地文件名（绝对路径直接用；相对路径依次
 *             拼 searchPaths，qtextbrowser.cpp:141-172），读到字节后以
 *             QByteArray 返回，读不到返回无效 QVariant。
 *             **本实现与文档级入口收口为单一实现**（2026-11-17 B3 阶段 2）：
 *             路径解析（findFile 次序）留在本层，字节读取/图像解码/**缓存**
 *             一律委托 `XTextDocument_loadResource`——浏览器不再有第二条
 *             文件读取/解码链。返回形态：
 *             - 绝对路径可读 ⇒ 读该文件（HTML 等文本型 ⇒ UTF-8 字符串
 *               变体，与既有行为逐项一致）；
 *             - 否则依次尝试 `searchPath + "/" + 名称`，再试原样名称；
 *             - ImageResource ⇒ 返回**借用** `XImage*` 的变体
 *               （XImage_toVariant；随文档资源表失效，即用即取）；
 *             - 均不可读/解码失败 ⇒ 返回 NULL（等价无效 QVariant）。
 *             同 URL 只加载一次（文档资源表缓存）；大小上限
 *             XTB_RESOURCE_MAX_BYTES=512 MiB（防超大文件撑爆内存/整数溢出；
 *             Qt 的 QFile::readAll 无业务上限，仅 QByteArray::maxSize() 约束）。
 * @note       type 参数对路径判定无影响（Qt 的 override 亦不使用 type），
 *             只决定解码口径（ImageResource 按图像解码）。
 *             〔2026-11-21 开放〕本入口现为**虚槽分派入口**：派生浏览器在
 *             `XVTABLE_OVERLOAD_DEFAULT(EXTextBrowser_LoadResource, …)` 挂
 *             自己的实现即可接管；未挂表时走基类缺省
 *             （VXTextBrowser_loadResource，行为与改造前逐条一致）。派生
 *             槽内要回落基类口径用 `XClass_Parent(XTextBrowser,
 *             EXTextBrowser_LoadResource,
 *             XVariant*(*)(const XTextBrowser*, int, const char*))`。
 * @param      self 目标控件；NULL 返回 NULL。
 * @param      type XTDResourceType。
 * @param      name 资源名（UTF-8 URL/路径）；NULL 返回 NULL。
 * @return     新建 XVariant（调用方 XClassDelete 释放；ImageResource 里的
 *             图像指针是借用、不随变体释放）；不可读返回 NULL。
 */
XVariant* XTextBrowser_loadResource(const XTextBrowser* self, int type,
                                    const char* name);
/**
 * @brief      设置链接可点击（对标 setOpenLinks）。
 */
void XTextBrowser_setOpenLinks(XTextBrowser* self, bool open);
/**
 * @brief      获取链接可点击状态。
 */
bool XTextBrowser_openLinks(const XTextBrowser* self);
/**
 * @brief      导航后退（对标 QTextBrowser::backward）。
 * @details    Qt 6.8（qtextbrowser.cpp:915-925）：先把**当前**文档的
 *             createHistoryEntry()（含实时 documentTitle()）压入 forward
 *             侧，再恢复上一条目。本实现离场前刷新当前条目标题
 *             （xtb_refreshCurrentTitle），目标条目的来源/类型/标题不变。
 */
void XTextBrowser_backward(XTextBrowser* self);
/**
 * @brief      导航前进（对标 QTextBrowser::forward）。
 * @details    Qt 6.8（qtextbrowser.cpp:934-947）：先
 *             `stack.top() = createHistoryEntry()`（刷新正在离开的条目），
 *             再恢复 forward 栈顶。本实现离场前刷新当前条目标题。
 */
void XTextBrowser_forward(XTextBrowser* self);
/**
 * @brief      回到首页（对标 QTextBrowser::home）。
 * @details    Qt 6.8（qtextbrowser.cpp:957-962）：`home()` =
 *             `setSource(d->home)`——**新导航**（压入一条历史、清空 forward
 *             分支），不是历史内跳转。本机 Qt 6.8.0 offscreen 探针
 *             （A→B→C 后 home）：backwardHistoryCount=3、
 *             forwardHistoryCount=0、historyUrl(-1)=C、historyUrl(+1) 空。
 *             首页 URL 取逻辑第 0 条（clearHistory 后即当前条目，与 Qt
 *             把 home 重置为当前 URL 同向）。
 */
void XTextBrowser_home(XTextBrowser* self);
/**
 * @brief      刷新当前源（对标 reload）。
 */
void XTextBrowser_reload(XTextBrowser* self);

/**
 * @brief      清空导航历史（对标 QTextBrowser::clearHistory）。
 * @details    对标 Qt 6.8 语义：删除全部前进/后退条目，但保留当前条目
 *             （清空后历史栈仅剩当前 1 条），随后发射 historyChanged，
 *             后退/前进可用状态变化时发射对应信号。
 * @note       历史环形数组容量上限 50；本函数仅清条目，不释放数组。
 */
void XTextBrowser_clearHistory(XTextBrowser* self);
/**
 * @brief      当前条目之前（可后退）的历史条数（对标
 *             backwardHistoryCount）。
 * @return     无历史或已在最老条目时返回 0。
 */
int XTextBrowser_backwardHistoryCount(const XTextBrowser* self);
/**
 * @brief      当前条目之后（可前进）的历史条数（对标
 *             forwardHistoryCount）。
 * @return     无前进历史时返回 0。
 */
int XTextBrowser_forwardHistoryCount(const XTextBrowser* self);
/**
 * @brief      按相对偏移取历史项标题（对标 QTextBrowser::historyTitle）。
 * @details    Qt 6.8 真实语义（qtextbrowser.cpp:1240-1245）：返回
 *             `HistoryEntry.title`，条目标题在导航时取
 *             `documentTitle()`（qtextbrowser.cpp:832-836：
 *             `entry.title = documentTitle();`）——**不是** URL 兜底；
 *             无 `<title>` 的文档返回空串。index 语义与 historyUrl 相同
 *             （见下），是**相对当前条目的偏移**，不是历史绝对下标。
 *             本机 Qt 6.8.0 offscreen 探针（三个本地文件：OneTitle /
 *             无 title / ThreeTitle，第三次导航后）：i=-2/-1/0 返回
 *             "OneTitle"/""/"ThreeTitle"；后退一步后 i=-1/0/+1 返回
 *             "OneTitle"/""/"ThreeTitle"。
 * @param      index 相对当前条目的偏移：0 当前、负后退、正前进。
 * @return     对应条目标题；越界或无历史时返回空串；返回内部缓存
 *             指针，条目变化/文档销毁前有效。
 */
const char* XTextBrowser_historyTitle(const XTextBrowser* self, int index);
/**
 * @brief      按相对偏移取历史项源 URL（对标 QTextBrowser::historyUrl）。
 * @details    Qt 6.8 原文（qtextbrowser.cpp:1220-1225 →
 *             QTextBrowserPrivate::history(i)，qtextbrowser.cpp:69-81）：
 *             i <= 0 取 `stack[stack.size()+i-1]`（i=0 当前，-1 上一条，
 *             …）；i > 0 取 `forwardStack[forwardStack.size()-i]`（+1 下一条）。
 *             故 index 是**相对当前条目**的偏移，越界返回空 QUrl。
 *             （任务书所述「0 为最早的绝对索引」与 Qt 6.8 实装/本机
 *             探针不符，按 Qt 实现并登记；见本文件测试用例注释。）
 * @param      index 语义同 historyTitle（0 当前、负后退、正前进）。
 * @return     对应条目 URL；越界或无历史时返回空串；返回内部缓存
 *             指针，条目变化前有效。
 */
const char* XTextBrowser_historyUrl(const XTextBrowser* self, int index);
/**
 * @brief      是否可后退（对标 isBackwardAvailable；实时按历史栈计算）。
 */
bool XTextBrowser_isBackwardAvailable(const XTextBrowser* self);
/**
 * @brief      是否可前进（对标 isForwardAvailable；实时按历史栈计算）。
 */
bool XTextBrowser_isForwardAvailable(const XTextBrowser* self);

/**
 * @brief      设置外部链接是否自动打开（对标 setOpenExternalLinks）。
 * @details    开启后**外部**链接交由桌面打开（XPlatformServices）且不发
 *             anchorClicked；scheme 为 file/qrc（Android 另含 assets）
 *             或相对链接且 currentURL 相对时仍内部导航并发信号
 *             （qtextbrowser.cpp:219-229）。链接点击的两条路径
 *             （基类 linkActivated 转发与 VX_browser_eventFilter）共用同一
 *             决策，命中锚点时消费。
 */
void XTextBrowser_setOpenExternalLinks(XTextBrowser* self, bool open);
/**
 * @brief      获取外部链接自动打开状态（对标 openExternalLinks；
 *             默认 false）。
 */
bool XTextBrowser_openExternalLinks(const XTextBrowser* self);
/**
 * @brief      设置资源搜索路径列表（对标 setSearchPaths）。
 * @param      paths 源列表；内部做深拷贝保存；NULL 表示清空。
 * @note       拷贝失败时保留原列表不变。
 */
void XTextBrowser_setSearchPaths(XTextBrowser* self, const XStringList* paths);
/**
 * @brief      获取资源搜索路径列表（对标 searchPaths）。
 * @return     返回新建的深拷贝 XStringList*，由调用方以
 *             XClassDelete 释放；内部为空时返回新建空列表。
 */
XStringList* XTextBrowser_searchPaths(const XTextBrowser* self);

/**
/**

/**
 * @brief      源变化信号（真发射）。
 */
void* XTextBrowser_sourceChanged_signal(XTextBrowser* self, const char* url);
/**
 * @brief      后退可用信号（真发射）。
 * @details    对标 QTextBrowser：每次导航状态刷新都发，即使 available
 *             与上次相同（qtextbrowser.cpp:840/925/948/1204 无 if 闸）。
 */
void* XTextBrowser_backwardAvailable_signal(XTextBrowser* self, bool available);
/**
 * @brief      前进可用信号（真发射）。
 * @details    同 backwardAvailable：同值也发（qtextbrowser.cpp:
 *             844/847/926/949/1203）。
 */
void* XTextBrowser_forwardAvailable_signal(XTextBrowser* self, bool available);

/**
 * @brief      historyChanged(const QString&) 信号地址（对标
 *             QTextBrowser::historyChanged）。
 * @details    导航历史变化（setSource 追加历史、clearHistory 清空）时
 *             真发射；self 非 NULL 且有已连接槽时经 XObject_emitSignal
 *             同步通知，self 为 NULL 或无连接时只返回信号标识。
 * @param      self 目标控件指针；可为 NULL。
 * @return     不透明的 historyChanged 信号标识；返回值不指向可释放
 *             对象，也不得解引用。
 */
void* XTextBrowser_historyChanged_signal(XTextBrowser* self);

/** @brief anchorClicked(const char*) 信号（对标 QTextBrowser::anchorClicked；
 *         载荷：链接 URL UTF-8）。真实发射点：两条链接点击路径（基类
 *         linkActivated → xtb_linkActivatedForward 转发、编辑器
 *         VX_browser_eventFilter）共用的 xtb_activateAnchor。
 *         !openLinks ⇒ 只发信号不导航；外链（openExternalLinks 开且
 *         scheme 非 file/qrc）⇒ 交平台外开且**不发**本信号；其余 ⇒ 发
 *         信号后按该 URL 触发 setSource 导航（qtextbrowser.cpp:199-238）。 */
void* XTextBrowser_anchorClicked_signal(XTextBrowser* self, const char* url);

/**
 * @brief      highlighted(const char*) 信号（对标
 *             QTextBrowser::highlighted）。
 * @details    载荷：高亮链接 URL（UTF-8）。真实发射点：预览态鼠标进入/
 *             切换/离开链接（URL 变化）时经基类 linkHovered →
 *             xtb_linkHoveredForward 转发发射（离开时载荷为空串）。
 * @param      self 目标控件指针；可为 NULL。
 * @param      url 高亮链接 URL（UTF-8）；可为 NULL，视为空串。
 * @return     不透明的 highlighted 信号标识；返回值不指向可释放对象，
 *             也不得解引用。
 */
void* XTextBrowser_highlighted_signal(XTextBrowser* self, const char* url);

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTBROWSER_ON */
/* ==================== 信号 ==================== */

#endif /* XGUI_ON */

#endif /* XTEXTBROWSER_H */
