#if XGUI_ON

#include "XTextDocument.h"
#include "XAbstractUndoItem.h"   /* [GAP 未实现 2026-11-23] 命令式撤销条目 */
#include "XStringUtils.h"
#include "XChar.h"               /* 折行空白判定 XChar_isSpace_2（QChar 口径）。 */
#include "XMemory.h"
#include "XObject.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XGuiConfig.h"

#include "XAlgorithm.h"
#include <stdarg.h>
#include <string.h>
#include <math.h>

/* 文档级布局器（B4：文档持有布局器 + 分页/打印/几何转发）。
 * 依赖方向：XTextDocumentLayout.h 包含本头（XTextDocument.h）⇒ 本文件
 * 必须在 XTextDocument.h 之后包含布局器头（否则布局器头里的文档类型
 * 声明会先于其定义展开）。 */
#include "XTextDocumentLayout.h"
/* Markdown 解析器（文档级 setMarkdown 走真解析）。 */
#include "XMarkdownParser.h"
/* 绘制设备/画笔（文档级 drawContents/print 落墨）。 */
#include "XPaintDevice.h"
#include "XPainter.h"

/* 文档级资源加载（loadResource）的文件分支走框架 XDeviceFile。 */
#if XDEVICE_ON && XDEVICE_FILE_ON
#include "XDeviceFile.h"
#endif
/* data: URL 的 Base64 载荷解码走框架 XBase64（B5；头内含 CXinYueConfig.h，
 * 按 XBase64_ON 门控）。XByteArray_fromPercentEncoding 不用于 data: 解析：
 * 其实现把字面 '+' 转空格（XByteArray.c:788-790），而 Qt 的
 * q_fromPercentEncoding（qbytearray.cpp:4682-4713）无 '+' 分支、逐字节
 * 原样拷贝——data: 的 base64 载荷里 '+' 是字母表字符（值 62），经
 * form 语义解码会被毁掉，故 percent 解码在本文件内实现（见
 * xtd_decodeDataUrl 一节的取证注释）。 */
#include "XBase64.h"
/* 正则版 find（findRegex/findCursorRegex）复用框架正则引擎
 * （与 XTableWidget.c:42 的 findItems 同款；头文件自带
 * XRegularExpression_ON 守卫）。 */
#include "XRegularExpression.h"

#if XTEXTDOCUMENT_ON

static void xtd_formatAssign(XTDCharFormat* dst, const XTDCharFormat* src);
static void xtd_formatClear(XTDCharFormat* fmt);
static bool xtd_formatEqual(const XTDCharFormat* a, const XTDCharFormat* b);
static void xtd_fragClear(XTDFragment* frag);
static const char* xtd_fragText(const XTDFragment* frag);
static void xtd_notifyUndoRedo(XTextDocument* self);
static int xtd_enforceMaximumBlockCount(XTextDocument* self);
static void xtd_clearBlocksOnly(XTextDocument* self);
static void xtd_setPlainTextNoHistory(XTextDocument* self, const char* utf8);
static void xtd_saveSnapshot(XTextDocument* self);
static void xtd_changedCore(XTextDocument* self, bool markModified);
static void xtd_clearUndoRedoArrays(XTextDocument* self);
static void xtd_clearResources(XTextDocument* self);
/* 资源条目的载荷释放（单一事实源：析构清表与 addResource 覆盖共用）；
 * 定义在文件后段「按名资源表」节，析构路径需前置声明。 */
static void xtd_resourceEntryClear(XTDResource* res);
/* 堆拷贝 UTF-8 串（addResource 的登记键 = name 原值即用它；
 * 定义在文件后段「加载缓存/URL 辅助」节）。 */
static char* xtd_cloneUtf8(const char* text);
/* 内容清空（私有 d->clear 口径；公开 clear 与内部装载路径共用；C10）。 */
static void xtd_clearContent(XTextDocument* self);
/* 加载缓存移除（addResource 传 NULL 移除资源时按 type 收口；B5。
 * 定义在文件后段「加载缓存」节）。 */
static void xtd_loadCacheRemove(XTextDocument* self, int type,
                                const char* name);
/* 加载缓存按解析后 URL 查询（**忽略 type**；resource() 的缓存步，
 * 对标 Qt `QMap<QUrl, QVariant> cachedResources`，qtextdocument_p.h:337）。 */
static const XTDLoadCacheEntry* xtd_loadCacheFindUrl(const XTextDocument* self,
                                                    const char* name);
/* 加载缓存条目追加（「已尝试」备忘录写入用；定义在文件后段
 * 「文档级资源加载」节，前段备忘录函数需前置声明）。 */
static XTDLoadCacheEntry* xtd_loadCacheAppend(XTextDocument* self, int type,
                                              const char* name);
/* 撤回加载缓存末位条目（append 后载荷构造失败的「不半途」收口）。 */
static void xtd_loadCacheDropLast(XTextDocument* self);
/* 资源缓存键解析（相对名按 baseUrl 归一；定义在文件后段
 * 「文档级资源加载」节，XTextDocument_resource 需前置声明）。 */
static char* xtd_urlResolveKey(const XTextDocument* self, const char* name);
/* 加载缓存清空/释放（clear() 与析构路径需前置声明；B5）。 */
static void xtd_loadCacheClear(XTextDocument* self);
static void xtd_loadCacheFree(XTextDocument* self);
/* [T1 2026-12-03] 对象索引缓存失效统一入口：所有文本/格式变更路径调用；
 * 定义在「帧与对象」节（文件后段），析构/clear 也要用故前置声明。 */
static void xtd_invalidateObjectCache(XTextDocument* self);
static void xtd_editBeforeChange(XTextDocument* self);
static void xtd_editAfterChange(XTextDocument* self, int from, int removed,
                                int added, int opIns, int opRem);
/* [2026-12-02 AC30] 撤销栈字节预算与快照合并（定义在文件后段
 * 「撤销/重做栈」节；editAfterChange / 六路搬移点需前置声明）。 */
static int64_t xtd_slotBytes(const char* snap, const char* tableSnap);
static void xtd_budgetAdd(XTextDocument* self, const char* snap,
                          const char* tableSnap);
static void xtd_budgetSub(XTextDocument* self, const char* snap,
                          const char* tableSnap);
static void xtd_undoEnforceBudget(XTextDocument* self);
static void xtd_undoTryMerge(XTextDocument* self);
/* 表格结构操作的「独立归步」标记（Qt block_end 等价；定义在后段）。 */
static void xtd_markTopSlotOwnStep(XTextDocument* self);
static int xtd_blockCharCount(const XTDBlock* blk);
static void xtd_setPreciseChange(XTextDocument* self, int from, int removed,
                                 int added);
/* [SP-04b 2026-12-05] 图片片段按位置插入（定义在「图片片段」节，
 * XTextDocument_insertImageAt 用；insertImageName 之后才有实现）。 */
static bool xtd_fragAssignText(XString** slot, const char* text);
static void xtd_posLocate(const XTextDocument* self, int pos, int* bi,
                          int* offset);
static void xtd_blockEnsureFragBoundary(XTextDocument* self, int bi,
                                        int offset);
static int xtd_fragAtOffset(const XTDBlock* blk, int offset);
/* 列表格式纯写层（HTML 导入在 xtd_parseHtml 内直接调用，定义在文件后段）。 */
static void xtd_blockApplyListFormat(XTDBlock* blk, int style, int start,
                                     int suffix, bool fresh);

/* ---- [B3] 表格容器（对标 QTextTable 的文档侧承载；实现见文件后段
 *      「可编辑表格容器」节）。块数组任何插入/删除都必须经
 *      xtd_tablesRemapInsert/Remove 同步单元格→块下标。 ---- */
/* 行/列上限 = 镜像位宽（XTDBlock::tableRow/tableCol 各 8 位 ⇒ ≤255；
 * 真实容量约束是 XTD_MAX_BLOCKS=256 的块预算：rows*cols + 2 ≤ 256）。
 * **创建侧与快照恢复侧必须同口径**（复习 ⑤：旧 64 的创建侧缺失/恢复侧
 * 过严 ⇒ 长 Markdown 表拆成多张、undo 丢表）。 */
#define XTD_MAX_TABLE_ROWS 255
static void xtd_tablesClear(XTextDocument* self);
static void xtd_tablesFreeContainer(XTextDocument* self);
static bool xtd_tableEnsureCapacity(XTextDocument* self, int minCap);
static void xtd_tablesRemapInsert(XTextDocument* self, int at, int count);
static void xtd_tablesRemapRemove(XTextDocument* self, int at, int count);
static void xtd_tablesPruneEmpty(XTextDocument* self);
static char* xtd_tablesSerialize(const XTextDocument* self);
static void xtd_tablesRestore(XTextDocument* self, const char* payload);
static void xtd_tableSyncBits(XTextDocument* self, const XTDTable* t);
static void xtd_tableClearBlockBits(XTextDocument* self, int blockIndex);
static int xtd_tableFindCellBlock(const XTextDocument* self, int blockIndex,
                                  int* tableIndex, int* row, int* column);
static void xtd_cellFmtAssign(XTDCharFormat* dst, const XTDCharFormat* src);
/* [SP-04 2026-12-05] HTML 表格基础属性/跨度（解析段在文件前段，容器创建
 * 与网格重设在文件后段 ⇒ 前置声明）。 */
static int xtd_tableAdd(XTextDocument* self, int rows, int columns,
                        int firstBlock);
static bool xtd_tableResizeGrid(XTDTable* t, int rows, int columns);
static bool xtd_blocksInsertEmpty(XTextDocument* self, int at, int count);
static int xtd_blocksRemoveRange(XTextDocument* self, int at, int count);
static int xtd_tableCollectLiveBlocks(const XTDTable* t, int row0, int row1,
                                      int col0, int col1, int* out, int cap);
static void xtd_dropTopSnapshot(XTextDocument* self);
static void xtd_dropSnapshotSlot(XTextDocument* self, int slot);
static int xtd_pushSnapshotSlot(XTextDocument* self, char* snap,
                                char* tableSnap);
static void xtd_clearRedoStacks(XTextDocument* self);
static void xtd_clearStackSide(XTextDocument* self, bool redo);
static void xtd_undoApplySlot(XTextDocument* self, int slot);
static void xtd_redoApplySlot(XTextDocument* self, int slot);
/* [text-document 2026-11-29] HTML 内联字族设置（定义在 HTML 解析段，
 * CSS 祖先继承路径也调用它）。 */
static void xtd_setFontFamilyName(XTDCharFormat* cur,
                                  const XTDCharFormat* stack, int depth,
                                  const char* name);
/** @brief HTML 解析期的元素上下文栈深上限（CSS 后代/子组合器与继承用）。 */
#define XTD_CSS_CTX_MAX 16

/* ---- §B16 文本格式池（片段内联格式的影子去重层；渲染路径仍读内联
 *      fmt 字段逐字等价，池只承载「文档用到哪些格式」的集合语义） ---- */
static XVector* xtd_poolEnsure(XTextDocument* self);
static void xtd_poolClear(XTextDocument* self);
static int xtd_poolUpsert(XTextDocument* self, const XTDCharFormat* fmt);
static void xtd_fragPoolSync(XTextDocument* self, int blockIndex,
                             int fragIndex);
static void xtd_poolRebuild(XTextDocument* self);

/* ---- [B4] 文档级布局器同步（页尺寸/文本选项转发；实现见文件后段
 *      「文档级入口」节） ---- */
static void xtd_syncLayoutPageSize(XTextDocument* self);
/* 布局器释放/解绑（析构路径需前置声明；实现见文件后段）。 */
static void xtd_layoutRelease(XTextDocument* self);

/* ---- [B6] 文档锚点表（HTML `<a name>` / 标签 `id` 登记；实现见文件
 *      前段「文档锚点表」节） ---- */
typedef struct XTDAnchorEntry
{
    XString* name; /**< 锚点名（对象拥有；UTF-8）。 */
    int position;  /**< 文档字符位置（UTF-8 字节 + 块分隔符口径）。 */
} XTDAnchorEntry;
static bool xtd_anchorRegister(XTextDocument* self, const char* name,
                               int position);
static void xtd_anchorsClear(XTextDocument* self);
static void xtd_anchorsFree(XTextDocument* self);
/* 解析器当前插入点 → 文档字符位置（块分隔符 +1 口径，同 xtd_posLocate）。 */
static int xtd_parsePosition(const XTextDocument* self, int blockIdx);

/* ==================== 生命周期 ==================== */

static void VX_td_deinit(XTextDocument* self);

XVtable* XTextDocument_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTextDocument)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_td_deinit);
    return XVTABLE_DEFAULT;
}

static void VX_td_deinit(XTextDocument* self)
{
    int i, j;
    if (!self) return;
    if (self->m_blocks) {
        for (i = 0; i < self->m_blockCount; ++i) {
            for (j = 0; j < self->m_blocks[i].fragmentCount; ++j)
                xtd_fragClear(&self->m_blocks[i].fragments[j]);
            if (self->m_blocks[i].blockFormat) {
                XClassDelete(self->m_blocks[i].blockFormat);
                self->m_blocks[i].blockFormat = NULL;
            }
        }
        XFree_System(self->m_blocks);
        self->m_blocks = NULL;
    }
    if (self->m_title) {
        XClassDelete(self->m_title);
        self->m_title = NULL;
    }
    if (self->m_url) {
        XClassDelete(self->m_url);
        self->m_url = NULL;
    }
    if (self->m_cssMedia) {
        XClassDelete(self->m_cssMedia);
        self->m_cssMedia = NULL;
    }
    if (self->m_frontMatter) {
        XClassDelete(self->m_frontMatter);
        self->m_frontMatter = NULL;
    }
    if (self->m_baseUrl) {
        XClassDelete(self->m_baseUrl);
        self->m_baseUrl = NULL;
    }
    if (self->m_defaultStyleSheet) {
        XClassDelete(self->m_defaultStyleSheet);
        self->m_defaultStyleSheet = NULL;
    }
    xtd_formatClear(&self->m_defaultFormat);
    /* [textdoc 2026-11-26] 根帧格式属性表（init 成对建立）。 */
    XTextFormat_deinit(&self->m_rootFrameFormat);
    /* [T1 2026-12-03] 对象索引缓存容器整体释放（不触发代数递增——析构
     * 不是「文档变更」；纯资源回收）。 */
    if (self->m_objCache) {
        XClassDelete((XClass*)self->m_objCache);
        self->m_objCache = NULL;
    }
    xtd_clearResources(self);
    /* 按名资源表容器本体（元素已在 clear 里逐条 DataDeinit）。 */
    if (self->m_resources) {
        XClassDelete((XClass*)self->m_resources);
        self->m_resources = NULL;
    }
    /* [B5] 加载缓存动态表（条目逐条释放 + 容器释放；与 m_resources 分立）。 */
    xtd_loadCacheFree(self);
    /* [B6] 文档锚点表（条目名称 XString 逐条释放 + 容器释放）。 */
    xtd_anchorsFree(self);
    /* §B16 文本格式池：逐条 XTextFormat_deinit 后释放容器。 */
    xtd_poolClear(self);
    /* [B3] 表格容器（条目 cells 逐条释放 + 表格表本体）。 */
    xtd_tablesFreeContainer(self);
    /* 撤销/重做快照串由本对象 malloc 入栈，析构必须清栈，
       否则挂起的整篇文本拷贝随对象销毁失联。命令条目同槽位逐条释放
       （[text-document 2026-11-29] 单栈收口：条目与快照同栈同槽，
       不再有独立的 XVector 队列容器）。 */
    xtd_clearUndoRedoArrays(self);
    /* [B4] 文档级布局器：拥有档随文档释放；借用档（外部持有）**解绑**
     * （布局器的文档指针清空）后不释放——否则布局器仍持有已释放文档的
     * m_document，之后任何 XTextDocumentLayout_ensureLayout（读
     * XTextDocument_revision(self->m_document)）即 UAF 读。
     * 解绑后该布局器仍可安全使用（无文档 ⇒ 行表为空、页数 1）。 */
    xtd_layoutRelease(self);
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

void XTextDocument_init(XTextDocument* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    XClassSetVtable(self, XTextDocument);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
#ifndef XTEXTDOCUMENT_INIT_CAPACITY
#define XTEXTDOCUMENT_INIT_CAPACITY 16
#endif
    /* 撤销/重做块表初始容量：桌面默认 16；嵌入式可经编译选项缩小
     * （XTextDocument 每文档 XTDBlock*sizeof 的常驻开销随之下降）。 */
    self->m_capacity = XTEXTDOCUMENT_INIT_CAPACITY;
    self->m_blocks = (XTDBlock*)XMalloc_System(
        sizeof(XTDBlock) * (size_t)self->m_capacity);
    if (self->m_blocks) XMemset(self->m_blocks, 0,
        sizeof(XTDBlock) * (size_t)self->m_capacity);
    self->m_blockCount = 1; /* 至少一个空块。 */
    self->m_undoRedoEnabled = true;
    /* [text-document 2026-11-29] 编辑块快照槽哨兵（-1=本块未压快照；
     * XMemset 的 0 不是合法哨兵——0 是真实槽位）。 */
    self->m_editBlockSnapshotSlot = -1;
    self->m_title = XString_create();
    self->m_url = XString_create();
    self->m_cssMedia = XString_create();
    self->m_frontMatter = XString_create();
    self->m_baseUrl = XString_create();
    self->m_defaultStyleSheet = XString_create();
    /* m_modified/m_modifiedFlag/撤销重做栈/资源表/m_defaultFormat 已随
     * XMemset 清零；发射去重基准取初始块数（blockCountChanged 不误发）。 */
    self->m_emittedBlockCount = 1;
    self->m_emittedCharCount = 0;
    self->m_maximumBlockCount = 0;
    self->m_changeFrom = 0;
    self->m_changeRemoved = 0;
    self->m_changeAdded = 0;
    self->m_changeValid = 0u;
    /* 文档级标量属性默认值（本机 Qt 6.8 探针：documentMargin 4.0、
     * indentWidth 40.0、textWidth -1.0、useDesignMetrics false、
     * isLayoutEnabled true、defaultStyleSheet 空串、
     * defaultCursorMoveStyle LogicalMoveStyle=0）。 */
    self->m_documentMargin = 4.0;
    /* [textdoc 2026-11-26] 根帧格式（对标 Qt 根帧的 frameFormat：
       type=FrameFormat、FrameMargin=documentMargin；qtextdocument_p.cpp:
       1416-1421 惰性创建时 `defaultRootFrameFormat.setMargin(documentMargin)`，
       Qt 探针 frameType=5/hasProperty(FrameMargin)=1/margin()=4）。
       init 已整块 XMemset ⇒ 先建属性表再写 FrameMargin；deinit/clone/clear
       各自成对处理（结构体初值铁律）。 */
    XTextFormat_init(&self->m_rootFrameFormat, XTextFormatType_FrameFormat);
    XTextFormat_setProperty_double(
        &self->m_rootFrameFormat,
        (int)XTextDocumentFormatProperty_FrameMargin, self->m_documentMargin);
    self->m_indentWidth = 40.0;
    self->m_textWidth = -1.0; /* 即 pageSize().width()（Qt 单源：textWidth()
                                   就是 pageSize.width 的读数）。 */
    self->m_layoutEnabled = 1;
    self->m_defaultCursorMoveStyle = 0;
    /* §B16 有界子集：defaultTextOption 缺省 = QTextOption() 后按
     * QTextDocumentPrivate 构造改设（qtextdocument_p.cpp 构造函数：
     * defaultTextOption.setTabStopDistance(80)、setWrapMode(
     * WrapAtWordBoundaryOrAnywhere)；本机 Qt 6.8.0 探针文档缺省选项
     * align=1/wrap=4/tab=80/design=0/flags=0/dir=2）。 */
    self->m_textOption = XTextOption_create();
    self->m_textOption.m_wrapMode = (int)XTextOptionWrap_WordBoundaryOrAnywhere;
    self->m_textOption.m_tabStopDistance = 80.0;
    /* 基线三属性缺省 = QTextCharFormat 属性缺省（qtextformat.h
     * superScriptBaseline/subScriptBaseline/baselineOffset 的「属性未设」
     * 分支：50.0 / 100.0/6.0 / 0.0；本机 Qt 6.8.0 探针 50/16.6667/0 同值）。 */
    self->m_superScriptBaseline = 50.0;
    self->m_subScriptBaseline = 100.0 / 6.0;
    self->m_baselineOffset = 0.0;
    self->m_pageHeight = -1.0; /* Qt pageSize 缺省 QSizeF(-1,-1)（QSizeF
                                  默认构造 wd=ht=-1）。 */
    /* §B16 文本格式池与内容脏标记：池惰性创建（首片段入池时建）；
     * 脏区无 → docChangeFrom 对齐 Qt 缺省 -1（qtextdocument_p.cpp 构造）。 */
    self->m_formatPool = NULL;
    self->m_dirtyFrom = -1;
    self->m_dirtyOldLength = 0;
    self->m_dirtyLength = 0;
    /* [B4] 文档级布局器：Qt 的 documentLayout() 惰性自建
     * （qtextdocument.cpp:1138-1145：首次访问时 new QTextDocumentLayout），
     * 本类在 init 期即自建（布局器创建失败时 m_layout 保持 NULL，
     * 文档级几何/分页入口按缺省值返回——不崩、不半成品）。 */
    self->m_layout = XTextDocumentLayout_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    self->m_layoutOwned = 1u;
    if (self->m_layout) {
        XTextDocumentLayout_setDocument(self->m_layout, self);
        XTextDocumentLayout_setTextOption(self->m_layout, &self->m_textOption);
    }
}

XTextDocument* XTextDocument_create_ex(XMemoryType memory)
{
    XTextDocument* self = (XTextDocument*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XTextDocument_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 内部工具 ==================== */

static void xtd_ensureCapacity(XTextDocument* self, int minCap)
{
    int newCap;
    XTDBlock* p;
    if (!self || minCap <= self->m_capacity) return;
    newCap = self->m_capacity * 2;
    if (newCap < minCap) newCap = minCap;
    p = (XTDBlock*)XRealloc_System(self->m_blocks,
        sizeof(XTDBlock) * (size_t)newCap);
    if (!p) return;
    self->m_blocks = p;
    self->m_capacity = newCap;
}

static void xtd_emitVoid(XTextDocument* self, size_t signal)
{
    XVarList* args = XVarList_create(0);
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xtd_emitBool(XTextDocument* self, size_t signal, bool value)
{
    XVarList* args = XVarList_Create(XVar(bool, value));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xtd_emitInt(XTextDocument* self, size_t signal, int value)
{
    XVarList* args = XVarList_Create(XVar(int, value));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief contentsChange(from, removed, added) 三参信号发射。 */
static void xtd_emitContentsChange(XTextDocument* self, int from,
                                   int removed, int added)
{
    XVarList* args = XVarList_Create(XVar(int, from), XVar(int, removed),
                                     XVar(int, added));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XTextDocument_contentsChange_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 登记本次变更的精确 contentsChange 区间（对标 Qt documentChange）。
 * @details 调用契约：**模型已改完、xtd_changed/xtd_changedCore 之前**登记；
 *          xtd_changedCore 发射后自动清零。未登记的变更按全量汇总口径发射
 *          （见 XTextDocument_contentsChange_signal 的 @note）。
 */
static void xtd_setPreciseChange(XTextDocument* self, int from, int removed,
                                 int added)
{
    if (!self) return;
    self->m_changeFrom = from;
    self->m_changeRemoved = removed;
    self->m_changeAdded = added;
    self->m_changeValid = 1u;
}

/** @brief 撤销/重做侧里命令条目槽的条目数（**单栈**口径）。
 *  @details Qt 的 undoState 计的是命令条数（Custom 也各占一条，见
 *           qtextdocument_p.cpp:1063-1067），故 X 观测口数的是撤销侧
 *           [0, m_undoTop) 里 kind==Custom 的槽；文本快照槽不计
 *           （它们由 availableUndoSteps 的槽数反映）。 */
static int xtd_undoItemsCount(const XTextDocument* self)
{
    int i;
    int n = 0;
    if (!self) return 0;
    for (i = 0; i < self->m_undoTop; ++i) {
        if (self->m_undoKind[i] == (uint8_t)XTDUndoKind_Custom) ++n;
    }
    return n;
}

/** @brief 撤销/重做可用性边沿检测发射（对标 QTextDocumentPrivate 的
 *         emitUndoAvailable/emitRedoAvailable：仅在可用性翻转时发射）。 */
static void xtd_notifyUndoRedo(XTextDocument* self)
{
    bool undoAvail;
    bool redoAvail;
    if (!self) return;
    /* 单栈：撤销/重做可用性就是两侧槽数（Custom 槽同样占一步）。 */
    undoAvail = self->m_undoRedoEnabled && self->m_undoTop > 0;
    redoAvail = self->m_undoRedoEnabled && self->m_redoTop > 0;
    if (undoAvail != self->m_wasUndoAvailable) {
        self->m_wasUndoAvailable = undoAvail;
        xtd_emitBool(self, (size_t)XTextDocument_undoAvailable_signal,
                     undoAvail);
    }
    if (redoAvail != self->m_wasRedoAvailable) {
        self->m_wasRedoAvailable = redoAvail;
        xtd_emitBool(self, (size_t)XTextDocument_redoAvailable_signal,
                     redoAvail);
    }
}

/** @brief 清空撤销/重做快照并释放内存（供 clear/禁用撤销/显式清栈共用）。
 *  @details [text-document 2026-11-29] 单栈：命令条目槽与文本快照槽同数组，
 *           逐槽按 kind 分派释放（Custom ⇒ XClassDelete 条目；Snapshot ⇒
 *           XFree_System 快照串），随后整段清零 kind/item/group，避免
 *           「槽位残留旧 kind」被后续压栈误判。
 *           〔2026-12-01 AC27〕槽表是堆上动态列（槽数 = 对应侧 Capacity）：
 *           载荷按**容量全量扫**（防 top 之外残留），随后 20 列本体一并
 *           释放、容量归 0——下次压栈从初始容量重建（clear 非热路径，
 *           换取「禁用/清空后零常驻」的内存口径）。 */
static void xtd_clearUndoRedoArrays(XTextDocument* self)
{
    int i;
    if (!self) return;
    for (i = 0; i < self->m_undoCapacity; ++i) {
        if (self->m_undoItem && self->m_undoItem[i]) {
            XClassDelete((XClass*)self->m_undoItem[i]);
            self->m_undoItem[i] = NULL;
        }
        if (self->m_undoKind) self->m_undoKind[i] = (uint8_t)XTDUndoKind_Snapshot;
        if (self->m_undoGroup) self->m_undoGroup[i] = 0;
    }
    for (i = 0; i < self->m_redoCapacity; ++i) {
        if (self->m_redoItem && self->m_redoItem[i]) {
            XClassDelete((XClass*)self->m_redoItem[i]);
            self->m_redoItem[i] = NULL;
        }
        if (self->m_redoKind) self->m_redoKind[i] = (uint8_t)XTDUndoKind_Snapshot;
        if (self->m_redoGroup) self->m_redoGroup[i] = 0;
    }
    for (i = 0; i < self->m_undoTop; ++i) XFree_System(self->m_undoStack[i]);
    self->m_undoTop = 0;
    for (i = 0; i < self->m_redoTop; ++i) XFree_System(self->m_redoStack[i]);
    self->m_redoTop = 0;
    /* [B3] 表格载荷与文本快照同槽位：一并清（槽位全量扫，防重建后残留）。 */
    for (i = 0; i < self->m_undoCapacity; ++i) {
        if (self->m_undoTables && self->m_undoTables[i]) {
            XFree_System(self->m_undoTables[i]);
            self->m_undoTables[i] = NULL;
        }
    }
    for (i = 0; i < self->m_redoCapacity; ++i) {
        if (self->m_redoTables && self->m_redoTables[i]) {
            XFree_System(self->m_redoTables[i]);
            self->m_redoTables[i] = NULL;
        }
    }
    /* 〔2026-12-01 AC27〕动态列本体逐列释放、容量归 0（下次压栈重建）。 */
    XFree_System(self->m_undoStack);   self->m_undoStack = NULL;
    XFree_System(self->m_redoStack);   self->m_redoStack = NULL;
    XFree_System(self->m_undoTables);  self->m_undoTables = NULL;
    XFree_System(self->m_redoTables);  self->m_redoTables = NULL;
    XFree_System(self->m_undoKind);    self->m_undoKind = NULL;
    XFree_System(self->m_redoKind);    self->m_redoKind = NULL;
    XFree_System(self->m_undoItem);    self->m_undoItem = NULL;
    XFree_System(self->m_redoItem);    self->m_redoItem = NULL;
    XFree_System(self->m_undoGroup);   self->m_undoGroup = NULL;
    XFree_System(self->m_redoGroup);   self->m_redoGroup = NULL;
    XFree_System(self->m_undoMetaFrom);     self->m_undoMetaFrom = NULL;
    XFree_System(self->m_undoMetaRemoved);  self->m_undoMetaRemoved = NULL;
    XFree_System(self->m_undoMetaAdded);    self->m_undoMetaAdded = NULL;
    XFree_System(self->m_undoMetaOpIns);    self->m_undoMetaOpIns = NULL;
    XFree_System(self->m_undoMetaOpRem);    self->m_undoMetaOpRem = NULL;
    XFree_System(self->m_redoMetaFrom);     self->m_redoMetaFrom = NULL;
    XFree_System(self->m_redoMetaRemoved);  self->m_redoMetaRemoved = NULL;
    XFree_System(self->m_redoMetaAdded);    self->m_redoMetaAdded = NULL;
    XFree_System(self->m_redoMetaOpIns);    self->m_redoMetaOpIns = NULL;
    XFree_System(self->m_redoMetaOpRem);    self->m_redoMetaOpRem = NULL;
    self->m_undoCapacity = 0;
    self->m_redoCapacity = 0;
    /* 〔AC29〕两侧载荷全清 ⇒ 字节计量随栈归零（阈值 m_undoBudgetBytes
     * 是装配层设置项，不属于栈载荷，保留）。 */
    self->m_undoBytes = 0;
}

/** @brief 块数上限立即生效：超出部分从文档开头移除（对标
 *         QTextDocumentPrivate::ensureMaximumBlockCount 的"从头移除"语义；
 *         不发射信号——发射由调用方 xtd_changed/setMaximumBlockCount 统一）。
 * @return 被移除的**文档字符数** = Σ(块文本字节 + 1 个块分隔符)；
 *         未裁剪返回 0。Qt 在 ensureMaximumBlockCount 里用
 *         `cursor.selectionEnd() - cursor.selectionStart()` 得到同一口径
 *         （qtextdocument_p.cpp:1696-1700），并在自己的编辑块里发射
 *         contentsChange(0, 该字符数, 0)。 */
static int xtd_enforceMaximumBlockCount(XTextDocument* self)
{
    int remove;
    int i;
    int j;
    int removedChars = 0;
    if (!self || !self->m_blocks || self->m_maximumBlockCount <= 0) return 0;
    if (self->m_blockCount <= self->m_maximumBlockCount) return 0;
    remove = self->m_blockCount - self->m_maximumBlockCount;
    for (i = 0; i < remove; ++i) {
        XTDBlock* blk = &self->m_blocks[i];
        /* 块文本字节 + 块分隔符（QTextBlock::length() 口径）。 */
        removedChars += xtd_blockCharCount(blk) + 1;
        for (j = 0; j < blk->fragmentCount; ++j)
            xtd_fragClear(&blk->fragments[j]);
        if (blk->blockFormat) {
            XClassDelete(blk->blockFormat);
            blk->blockFormat = NULL;
        }
    }
    /* 剩余块整体前移（块为值语义结构，memmove 安全）。 */
    XMemmove(self->m_blocks, self->m_blocks + remove,
             sizeof(XTDBlock) * (size_t)self->m_maximumBlockCount);
    /* memmove 之后尾部 [max, 旧块数) 是幸存块的**重复副本**：不清零会留下
     * 同一片 XString 的第二个指针，下次 clear 只释放 [0, m_blockCount) 的
     * 活块、随后的 setPlainText 填充又复用尾部槽位 ⇒ 二次释放（ASan 实测
     * heap-use-after-free：clear → xtd_fillPlainTextBlocks 的
     * `XClassDelete(frag->text)`）。裁剪槽位由本函数负责清零。 */
    XMemset(self->m_blocks + self->m_maximumBlockCount, 0,
            sizeof(XTDBlock) * (size_t)remove);
    self->m_blockCount = self->m_maximumBlockCount;
    /* [B6] 从头裁块 ⇒ 全文档字符位置整体前移，锚点表按旧位置失效：整表
     * 清空（宁可 scrollToAnchor 未命中，不按过期位置跳转）。 */
    xtd_anchorsClear(self);
    /* [B3] 从头裁掉的块可能在表格内：单元格→块下标同步（被裁格置空槽），
     * 整表格全空者随裁剪消失（Qt 块数上限裁剪同样会让表整体消失）。 */
    xtd_tablesRemapRemove(self, 0, remove);
    xtd_tablesPruneEmpty(self);
    return removedChars;
}

/**
 * @brief 复位根帧格式为「仅 FrameMargin = documentMargin」的缺省值。
 * @details 对标 Qt `QTextDocumentPrivate::clear()` 删除根帧
 *          （qtextdocument_p.cpp:240-241 `delete rtFrame; rtFrame = nullptr`）
 *          ⇒ 下次 `rootFrame()` 按当时的 documentMargin 重建
 *          （:1416-1421）。本框架无帧树：内容清空时把文档级单份根帧格式
 *          复位成同一缺省（type=FrameFormat + FrameMargin），丢掉此前可能
 *          写入的其它属性（Qt 重建同样丢）。documentMargin 标量不动
 *          （Qt clear 也不改 d->documentMargin）。
 * @param self 目标文档（已 init）。
 */
static void xtd_rootFrameFormatReset(XTextDocument* self)
{
    if (!self) return;
    XTextFormat_deinit(&self->m_rootFrameFormat);
    XTextFormat_init(&self->m_rootFrameFormat, XTextFormatType_FrameFormat);
    XTextFormat_setProperty_double(
        &self->m_rootFrameFormat,
        (int)XTextDocumentFormatProperty_FrameMargin, self->m_documentMargin);
}

/** @brief 仅清块内容（不动撤销/重做栈、元信息、modified 与信号——
 *         Qt clear 的块级子集；setPlainText/undo 快照恢复共用）。 */
static void xtd_clearBlocksOnly(XTextDocument* self)
{
    int b;
    int j;
    if (!self || !self->m_blocks) return;
    /* 释放全部已用块（含 setHtml 填充的多块），不止 block0：
       此前只清 block0 导致多块 fragment text 泄漏（Phase 3.2）。 */
    for (b = 0; b < self->m_blockCount && b < self->m_capacity; ++b) {
        XTDBlock* blk = &self->m_blocks[b];
        for (j = 0; j < blk->fragmentCount; ++j)
            xtd_fragClear(&blk->fragments[j]);
        if (blk->blockFormat) {
            XClassDelete(blk->blockFormat);
            blk->blockFormat = NULL;
        }
        XMemset(blk, 0, sizeof(XTDBlock));
    }
    self->m_blockCount = 1;
    /* [B3] 块全清 ⇒ 表格容器的单元格→块下标全部失效：表格表随块一起清
     * （undo 恢复时由快照载荷 xtd_tablesRestore 重建）。 */
    xtd_tablesClear(self);
    /* 块全清 ⇒ 片段引用全失 ⇒ 池随之清空（新内容入池时重建）。
     * Qt clear 亦重置 formats 集合（qtextdocument_p.cpp init）。 */
    xtd_poolClear(self);
    /* [B6] 块全清 ⇒ 锚点的字符位置全部失效（clear/setPlainText/undo 快照
     * 恢复共用本函数）：锚点表随内容一并清空，`scrollToAnchor` 此后按
     * 「未命中」处理，绝不按过期位置跳转。 */
    xtd_anchorsClear(self);
    /* [textdoc 2026-11-26] 根帧随内容清空复位（Qt clear 删根帧、按当前
     * documentMargin 重建）。 */
    xtd_rootFrameFormatReset(self);
}

/** @brief 清空按名资源表并释放载荷（析构 + 公开 clear + XTextControl 清空共用）。
 *  @note  公开 `QTextDocument::clear()`（qtextdocument.cpp:371-376）的
 *         `d->resources.clear()` 由此落实（2026-11-23 C10 对齐）；内部装载
 *         路径（setPlainText/setHtml/Markdown 解析）走私有 d->clear 口径、
 *         **不**调本函数（登记表保留，见 xtd_clearContent 注释）。
 *         容器是惰性创建的 XVector（元素 XTDResource 值）——clear 走
 *         `XVector_clear_base`，逐条 DataDeinit 释放载荷、容量保留。 */
static void xtd_clearResources(XTextDocument* self)
{
    if (!self || !self->m_resources) return;
    XVector_clear_base((XContainer*)self->m_resources);
}

/* ==================== 文档锚点表（B6） ==================== */

/** @brief 锚点条目的载荷释放（容器 clear/析构的 DataDeinit 回调）。 */
static void xtd_anchorEntryDeinit(void* p)
{
    XTDAnchorEntry* e = (XTDAnchorEntry*)p;
    if (!e) return;
    if (e->name) {
        XClassDelete(e->name);
        e->name = NULL;
    }
    e->position = 0;
}

/** @brief 惰性创建锚点容器（元素 = XTDAnchorEntry 值；useCow=false——
 *         元素含堆对象，禁止共享块）。
 *  @note 只注册 DataDeinit：本层只 push_back 值（无 CreatMethod ⇒ memcpy
 *        转移）/clear/析构，从不 create_copy 或 push_move（同
 *        xtd_loadCacheEnsure 的 B5 口径）。 */
static XVector* xtd_anchorsEnsure(XTextDocument* self)
{
    if (!self) return NULL;
    if (self->m_anchors) return self->m_anchors;
    self->m_anchors = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                        sizeof(XTDAnchorEntry), false);
    if (!self->m_anchors) return NULL;
    XContainerSetDataDeinitMethod(self->m_anchors, xtd_anchorEntryDeinit);
    return self->m_anchors;
}

/** @brief 清空锚点条目（容器与容量保留——整篇重装后重新登记）。
 *         `XTextDocument_clear` / xtd_clearBlocksOnly 路径消费。 */
static void xtd_anchorsClear(XTextDocument* self)
{
    if (!self || !self->m_anchors) return;
    XVector_clear_base((XContainer*)self->m_anchors);
}

/** @brief 释放锚点全部载荷与容器（析构专用）。 */
static void xtd_anchorsFree(XTextDocument* self)
{
    if (!self || !self->m_anchors) return;
    XClassDelete((XClass*)self->m_anchors);
    self->m_anchors = NULL;
}

/** @brief 登记锚点（名称 → 文档位置）。
 *  @details 口径对齐 Qt 6.8 QTextHtmlImporter：
 *           - `<a name="x">`（qtexthtmlparser.cpp:1759-1761）与任意起始标签
 *             的 `id="x"`（:1907-1910 `setAnchor(true)` + `setAnchorNames`）
 *             都成为命名锚点；
 *           - **同名取首个**：QWidgetTextControl::anchorPosition 按块/片段
 *             文档顺序扫描、先命中先返回（qwidgettextcontrol.cpp:3116-
 *             3141），故后登记的同名项直接忽略。
 *  @param self 目标文档。
 *  @param name 锚点名（UTF-8；NULL/空串忽略）。
 *  @param position 文档字符位置（<0 钳 0）。
 *  @return true=已登记或同名已存在；false=无效输入/容器分配失败（静默，
 *          与 Qt 对无效属性值的处理一致，不影响其余解析）。 */
static bool xtd_anchorRegister(XTextDocument* self, const char* name,
                               int position)
{
    XTDAnchorEntry entry;
    if (!self || !name || !name[0]) return false;
    if (XTextDocument_anchorPosition(self, name) >= 0) return true;
    if (!xtd_anchorsEnsure(self)) return false;
    XMemset(&entry, 0, sizeof(entry));
    entry.name = XString_create_utf8(name);
    if (!entry.name) return false;
    entry.position = position < 0 ? 0 : position;
    if (!XVector_push_back_1_base(self->m_anchors, &entry)) {
        XClassDelete(entry.name);
        return false;
    }
    return true;
}

int XTextDocument_anchorCount(const XTextDocument* self)
{
    if (!self || !self->m_anchors) return 0;
    return (int)XVector_size_base((const XContainer*)self->m_anchors);
}

int XTextDocument_anchorPosition(const XTextDocument* self, const char* name)
{
    size_t i;
    size_t n;
    if (!self || !name || !name[0] || !self->m_anchors) return -1;
    n = XVector_size_base((const XContainer*)self->m_anchors);
    for (i = 0; i < n; ++i) {
        const XTDAnchorEntry* e = (const XTDAnchorEntry*)XVector_at_base(
            self->m_anchors, (int64_t)i);
        const char* stored;
        if (!e || !e->name) continue;
        stored = XString_toUtf8(e->name);
        if (stored && XStrcmp(stored, name) == 0) return e->position;
    }
    return -1;
}

/** @brief 锚点表随 clone 复制（Qt clone 复制 charFormat ⇒ AnchorName 属性
 *         随片段一起到副本；本层侧表需显式复制，否则副本丢锚点）。
 *  @param dst 目标文档（须已完成块拷贝）。
 *  @param src 源文档。 */
static void xtd_anchorsCopy(XTextDocument* dst, const XTextDocument* src)
{
    size_t i;
    size_t n;
    if (!dst || !src || !src->m_anchors) return;
    n = XVector_size_base((const XContainer*)src->m_anchors);
    for (i = 0; i < n; ++i) {
        const XTDAnchorEntry* e = (const XTDAnchorEntry*)XVector_at_base(
            src->m_anchors, (int64_t)i);
        const char* name;
        if (!e || !e->name) continue;
        name = XString_toUtf8(e->name);
        if (name && name[0]) xtd_anchorRegister(dst, name, e->position);
    }
}

/** @brief 深拷贝字符格式（含字符串字段）。 */
static void xtd_formatAssign(XTDCharFormat* dst, const XTDCharFormat* src)
{
    if (!dst || !src || dst == src) return;
    if (dst->fontFamily && src->fontFamily)
        XString_assign(dst->fontFamily, src->fontFamily);
    else if (!dst->fontFamily && src->fontFamily)
        dst->fontFamily = XString_create_copy(src->fontFamily);
    if (dst->anchorHref && src->anchorHref)
        XString_assign(dst->anchorHref, src->anchorHref);
    else if (!dst->anchorHref && src->anchorHref)
        dst->anchorHref = XString_create_copy(src->anchorHref);
    dst->bold = src->bold;
    dst->italic = src->italic;
    dst->underline = src->underline;
    dst->strikeOut = src->strikeOut;
    dst->fgColor = src->fgColor;
    dst->bgColor = src->bgColor;
    dst->fontPointSize = src->fontPointSize;
    dst->superScript = src->superScript;
    dst->subScript = src->subScript;
    /* [基线六行簇 2026-11-30] 已设位+值一并复制（Qt 值语义拷贝含全部
     * 属性；未设位保持未设 = 回落文档缺省）。 */
    dst->superScriptBaselineSet = src->superScriptBaselineSet;
    dst->subScriptBaselineSet = src->subScriptBaselineSet;
    dst->baselineOffsetSet = src->baselineOffsetSet;
    dst->superScriptBaseline = src->superScriptBaseline;
    dst->subScriptBaseline = src->subScriptBaseline;
    dst->baselineOffset = src->baselineOffset;
    /* [SP-05 2026-12-05] 上划线 + 字距/词距（值+已设位/类型位整值复制）。 */
    dst->overline = src->overline;
    dst->letterSpacingSet = src->letterSpacingSet;
    dst->letterSpacingAbsolute = src->letterSpacingAbsolute;
    dst->letterSpacingValue = src->letterSpacingValue;
    dst->wordSpacingSet = src->wordSpacingSet;
    dst->wordSpacingValue = src->wordSpacingValue;
    /* [SP-05b 2026-12-06] capitalization/stretch（值+已设位整值复制，
       Qt QTextFormat 值语义拷贝含全部属性）。 */
    dst->capitalizationSet = src->capitalizationSet;
    dst->stretchSet = src->stretchSet;
    dst->capitalization = src->capitalization;
    dst->stretchValue = src->stretchValue;
}

/** @brief 释放字符格式字符串字段。 */
static void xtd_formatClear(XTDCharFormat* fmt)
{
    if (!fmt) return;
    if (fmt->fontFamily) {
        XClassDelete(fmt->fontFamily);
        fmt->fontFamily = NULL;
    }
    if (fmt->anchorHref) {
        XClassDelete(fmt->anchorHref);
        fmt->anchorHref = NULL;
    }
}

/** @brief 格式相等比较（对标 memcmp 语义，字符串按内容比较）。 */
static bool xtd_formatEqual(const XTDCharFormat* a, const XTDCharFormat* b)
{
    if (!a || !b) return a == b;
    if (a->bold != b->bold || a->italic != b->italic ||
        a->underline != b->underline || a->strikeOut != b->strikeOut ||
        a->fgColor != b->fgColor || a->bgColor != b->bgColor ||
        a->fontPointSize != b->fontPointSize ||
        a->superScript != b->superScript || a->subScript != b->subScript)
        return false;
    /* [基线六行簇 2026-11-30] 已设位+值参与相等（Qt 属性表逐键比较；
     * 未设位两侧均未设即相等，值不必比）。 */
    if (a->superScriptBaselineSet != b->superScriptBaselineSet ||
        a->subScriptBaselineSet != b->subScriptBaselineSet ||
        a->baselineOffsetSet != b->baselineOffsetSet)
        return false;
    if (a->superScriptBaselineSet &&
        a->superScriptBaseline != b->superScriptBaseline)
        return false;
    if (a->subScriptBaselineSet &&
        a->subScriptBaseline != b->subScriptBaseline)
        return false;
    if (a->baselineOffsetSet && a->baselineOffset != b->baselineOffset)
        return false;
    /* [SP-05 2026-12-05] 上划线 + 字距/词距（Qt 属性表逐键比较：
     * 已设位/类型位相等 + 已设时值相等）。 */
    if (a->overline != b->overline) return false;
    if (a->letterSpacingSet != b->letterSpacingSet ||
        a->letterSpacingAbsolute != b->letterSpacingAbsolute ||
        a->wordSpacingSet != b->wordSpacingSet)
        return false;
    if (a->letterSpacingSet && a->letterSpacingValue != b->letterSpacingValue)
        return false;
    if (a->wordSpacingSet && a->wordSpacingValue != b->wordSpacingValue)
        return false;
    /* [SP-05b 2026-12-06] capitalization/stretch（已设位不同即不等；
     * 已设时值也参与比较，未设时值不比——同字距/词距口径）。 */
    if (a->capitalizationSet != b->capitalizationSet ||
        a->stretchSet != b->stretchSet)
        return false;
    if (a->capitalizationSet && a->capitalization != b->capitalization)
        return false;
    if (a->stretchSet && a->stretchValue != b->stretchValue)
        return false;
    if ((a->fontFamily == NULL) != (b->fontFamily == NULL)) return false;
    if (a->fontFamily && !XString_equals(a->fontFamily, b->fontFamily,
                                         XChar_CaseSensitive)) return false;
    if ((a->anchorHref == NULL) != (b->anchorHref == NULL)) return false;
    if (a->anchorHref && !XString_equals(a->anchorHref, b->anchorHref,
                                         XChar_CaseSensitive)) return false;
    return true;
}

/** @brief 释放片段全部字符串与图片并清零。 */
static void xtd_fragClear(XTDFragment* frag)
{
    if (!frag) return;
    if (frag->text) {
        XClassDelete(frag->text);
        frag->text = NULL;
    }
    if (frag->image) {
        XClassDelete((XClass*)frag->image);
        frag->image = NULL;
    }
    if (frag->imageName) {
        XClassDelete((XClass*)frag->imageName);
        frag->imageName = NULL;
    }
    /* [textdoc 2026-11-26] 图片 alt/title（对象拥有，成对释放）。 */
    if (frag->imageAltText) {
        XClassDelete((XClass*)frag->imageAltText);
        frag->imageAltText = NULL;
    }
    if (frag->imageTitle) {
        XClassDelete((XClass*)frag->imageTitle);
        frag->imageTitle = NULL;
    }
    xtd_formatClear(&frag->fmt);
}

/** @brief 读取片段文本（空串安全）。 */
static const char* xtd_fragText(const XTDFragment* frag)
{
    const char* t;
    if (!frag || !frag->text) return "";
    t = XString_toUtf8(frag->text);
    return t ? t : "";
}

/** @brief 深拷贝图片为文档持有的堆对象（片段/资源表/clone 共用）。
 * @details **框架所有权位修复**：`XImage_copyRect` 内部走
 *          `XClassDeinit(out) + XImage_init_ex(out)`，而 `XClass_init`
 *          会把 `m_is_heap` 置 0（XClass_virtual.c:17-25）——对
 *          `XImage_create_ex` 出来的堆壳，复制后所有权位被清 ⇒ 日后
 *          `XClassDelete` 只析构不释放 40 字节壳（本测试的泄漏门实测
 *          +40/份）。此处复制后恢复该位（`Set_Class_IsHeap`）再交还，
 *          等价 Qt 的 QImage 值语义深拷贝所有权。根修已登记 sharedEdit
 *          （XImage.c 的 XImage_copyRect 应自行保留 out 的堆位）。
 * @param src 源图片（借用；NULL/空图返回 NULL）。
 * @return 新堆图片（调用方 XClassDelete 释放）；失败 NULL。
 */
static XImage* xtd_imageDeepCopy(const XImage* src)
{
    XImage* dst;
    XRect full;
    if (!src || XImage_width(src) <= 0 || XImage_height(src) <= 0) return NULL;
    dst = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!dst) return NULL;
    XRect_init(&full, 0, 0, XImage_width(src), XImage_height(src));
    XImage_copyRect(src, &full, dst);
    Set_Class_IsHeap(dst, true); /* 恢复 copyRect 清掉的堆所有权位。 */
    if (XImage_isNull(dst)) {
        XClassDelete((XClass*)dst);
        return NULL;
    }
    return dst;
}

/* ==================== §B16 文本格式池 ==================== */

/* 池元素（XTextFormat）的容器回调：XVector 按 typeSize 裸字节管理元素，
 * XTextFormat 内含属性表 XVector（堆资源）——必须挂深拷贝/移动/析构三件，
 * 否则 push 共享载荷、释放漏析构。 */

static void xtd_poolElemDeinitCb(void* data)
{
    if (data) XTextFormat_deinit((XTextFormat*)data);
}

static void xtd_poolElemCopyCb(void* data, const void* sData)
{
    XTextFormat* d;
    const XTextFormat* s;
    if (!data || !sData || data == sData) return;
    d = (XTextFormat*)data;
    s = (const XTextFormat*)sData;
    XMemset(d, 0, sizeof(XTextFormat)); /* 新槽清零（虚表空 → copy 走 init+深拷贝） */
    XTextFormat_copy(d, s);
}

static void xtd_poolElemMoveCb(void* data, const void* sData)
{
    XTextFormat* d;
    XTextFormat* s;
    if (!data || !sData || data == sData) return;
    d = (XTextFormat*)data;
    s = (XTextFormat*)sData;
    XMemset(d, 0, sizeof(XTextFormat));
    *d = *s;                        /* 结构浅转：属性表缓冲随之转移 */
    XMemset(s, 0, sizeof(XTextFormat)); /* 源置空 */
}

/** @brief 惰性建池（元素=XTextFormat 值；useCow=false——元素含堆资源）。 */
static XVector* xtd_poolEnsure(XTextDocument* self)
{
    if (!self) return NULL;
    if (self->m_formatPool) return self->m_formatPool;
    self->m_formatPool = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                           sizeof(XTextFormat), false);
    if (!self->m_formatPool) return NULL;
    XContainerSetDataCopyMethod(self->m_formatPool, xtd_poolElemCopyCb);
    XContainerSetDataMoveMethod(self->m_formatPool, xtd_poolElemMoveCb);
    XContainerSetDataDeinitMethod(self->m_formatPool, xtd_poolElemDeinitCb);
    return self->m_formatPool;
}

/** @brief 清空并释放池（条目逐条 XTextFormat_deinit；NULL 幂等）。 */
static void xtd_poolClear(XTextDocument* self)
{
    if (!self || !self->m_formatPool) return;
    XClassDelete((XClass*)self->m_formatPool); /* 堆容器：析构(逐条回调)+free */
    self->m_formatPool = NULL;
}

/** @brief 池条目数。 */
static int xtd_poolCount(const XVector* pool)
{
    if (!pool) return 0;
    return (int)XVector_size_base((const XContainer*)pool);
}

/**
 * @brief  内联格式入池（去重 upsert；对标 QTextFormatCollection 的
 *         indexForFormat：等价格式复用索引，否则追加新条目）。
 * @return 池索引；建池失败 -1（影子层失效不碍渲染——片段 m_fmtPoolIndex
 *         留 -1 语义）。
 */
static int xtd_poolUpsert(XTextDocument* self, const XTDCharFormat* fmt)
{
    XVector* pool;
    XTextFormat candidate;
    int i;
    int n;
    pool = xtd_poolEnsure(self);
    if (!pool) return -1;
    /* 栈值先清零：XTextFormat_init 的「未清零实例」防呆是启发式（虚表 +
     * 类型白名单双判），栈垃圾恰与 XVector 虚表同值时会被误判为已初始化
     * ⇒ deinit 按野计数遍历野属性表 ⇒ ASan SEGV（2026-11-18 XTextCursor
     * probeParitySequence 实测：本函数栈槽残留触发）。交给框架的局部结构
     * 体一律先 memset（AGENTS.md 结构体初值/未初始化铁律）。 */
    XMemset(&candidate, 0, sizeof(candidate));
    XTextDocument_charFormatToTextFormat(&candidate, fmt);
    n = xtd_poolCount(pool);
    for (i = 0; i < n; ++i) {
        const XTextFormat* f =
            (const XTextFormat*)XVector_at_base(pool, i);
        if (f && XTextFormat_equal(f, &candidate)) {
            XTextFormat_deinit(&candidate);
            return i;
        }
    }
    XVector_push_back_1_base(pool, &candidate); /* 回调深拷贝进池 */
    XTextFormat_deinit(&candidate);
    return n;
}

/** @brief 片段格式同步进池（影子层登记；渲染读内联字段不受影响）。 */
static void xtd_fragPoolSync(XTextDocument* self, int blockIndex,
                             int fragIndex)
{
    XTDFragment* frag;
    if (!self || !self->m_blocks) return;
    if (blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    if (fragIndex < 0 || fragIndex >= self->m_blocks[blockIndex].fragmentCount)
        return;
    frag = &self->m_blocks[blockIndex].fragments[fragIndex];
    frag->m_fmtPoolIndex = xtd_poolUpsert(self, &frag->fmt);
}

/** @brief 全文档片段重新入池（clone 后/池清空后重建）。 */
static void xtd_poolRebuild(XTextDocument* self)
{
    int b;
    int j;
    xtd_poolClear(self);
    if (!self || !self->m_blocks) return;
    for (b = 0; b < self->m_blockCount; ++b)
        for (j = 0; j < self->m_blocks[b].fragmentCount; ++j)
            xtd_fragPoolSync(self, b, j);
}

/** @brief 内容变化统一出口（对标 Qt finishEdit 的信号编排子集）：
 *         maximumBlockCount 钳位 → [markModified 时 revision 递增与
 *         modified 翻转发射 modificationChanged(true)] →
 *         contentsChange（精确区间优先，未登记则全量汇总）→
 *         [裁剪发生则补一条精确 (0, 被裁字符数, 0)] → contentsChanged →
 *         blockCountChanged（去重）。
 *
 *         发射顺序对齐 Qt `QTextDocumentPrivate::finishEdit`
 *         （qtextdocument_p.cpp:1180-1223：contentsChange → contentsChanged
 *         → blockCountChanged）。
 *
 *         clear 走 markModified=false（Qt：clear 私有直置 modified=false，
 *         不发 modificationChanged，且清空后文档保持未修改态）。 */
static void xtd_changedCore(XTextDocument* self, bool markModified)
{
    if (self) {
        int nowChars;
        int preTrimChars;
        int trimmedChars;
        /* [B4] 布局器通知用的变更区间（登记一次性消费 ⇒ 先取快照）。 */
        int layFrom;
        int layRemoved;
        int layAdded;
        /* [T1 2026-12-03] 对象索引缓存统一失效：所有经 xtd_changed /
         * xtd_changedCore 的内容/格式变更都落在这里（对齐 Qt 文档变更
         * 即让对象注册表重算）。clear 路径不经本漏斗，单独在
         * xtd_clearContentEx 收口；undo/redo 走 xtd_setPlainTextNoHistory
         * ⇒ 经 xtd_changed 覆盖。 */
        xtd_invalidateObjectCache(self);
        if (markModified) {
            self->m_modified++;
            if (!self->m_modifiedFlag) {
                self->m_modifiedFlag = true;
                xtd_emitBool(self,
                             (size_t)XTextDocument_modificationChanged_signal,
                             true);
            }
        }
        /* 先记裁剪前字符数：汇总口径的 added 按「裁剪前」算，裁剪本身
         * 另发一条精确区间（Qt：ensureMaximumBlockCount 是独立编辑块）。 */
        preTrimChars = XTextDocument_characterCountBytes(self);
        trimmedChars = xtd_enforceMaximumBlockCount(self);
        /* 变更本身的 contentsChange：登记过精确区间就按登记的 from/removed/
         * added 发射（Qt documentChange 子集）；否则退回全量汇总
         * (0, 上次发射后的字符数, 裁剪前字符数)。 */
        if (self->m_changeValid) {
            xtd_emitContentsChange(self, self->m_changeFrom,
                                   self->m_changeRemoved,
                                   self->m_changeAdded);
            layFrom = self->m_changeFrom;
            layRemoved = self->m_changeRemoved;
            layAdded = self->m_changeAdded;
        } else {
            xtd_emitContentsChange(self, 0, self->m_emittedCharCount,
                                   preTrimChars);
            layFrom = 0;
            layRemoved = self->m_emittedCharCount;
            layAdded = preTrimChars;
        }
        self->m_changeValid = 0u;   /* 登记一次性消费，异常路径也不残留。 */
        /* 块数上限裁剪：Qt 在自己的编辑块里发 contentsChange(0, 被裁字符数, 0)
         * （qtextdocument_p.cpp:1694-1707）。 */
        if (trimmedChars > 0)
            xtd_emitContentsChange(self, 0, trimmedChars, 0);
        nowChars = XTextDocument_characterCountBytes(self);
        self->m_emittedCharCount = nowChars;
        xtd_emitVoid(self, (size_t)XTextDocument_contentsChanged_signal);
        if (self->m_blockCount != self->m_emittedBlockCount) {
            self->m_emittedBlockCount = self->m_blockCount;
            xtd_emitInt(self,
                        (size_t)XTextDocument_blockCountChanged_signal,
                        self->m_blockCount);
        }
        /* [B4] 文档变更统一出口通知布局器（Qt 同款：QTextDocumentPrivate::
         * finishEdit → lout->documentChanged(from, oldLength, newLength)，
         * qtextdocument_p.cpp 的 finishEdit 段）。本类是惰性布局 ⇒ 置脏
         * 即可（下次查询重建行表）。 */
        if (self->m_layout) {
            XTextDocumentLayout_documentChanged(self->m_layout, layFrom,
                                                layRemoved, layAdded);
        }
    }
}

static void xtd_changed(XTextDocument* self)
{
    xtd_changedCore(self, true);
}

/* ==================== 块操作 ==================== */

void XTextDocument_clear(XTextDocument* self)
{
    if (!self) return;
    /* [2026-11-23 C10] 公开 QTextDocument::clear 对齐：
     *   qtextdocument.cpp:371-376 = `d->clear(); d->resources.clear();`
     * ⇒ 内容按私有 clear 口径清空，随后连 addResource 登记表一起清。 */
    xtd_clearContent(self);
    xtd_clearResources(self);
}

void XTextDocument_clearResources(XTextDocument* self)
{
    if (self) xtd_clearResources(self);
}

void XTextDocument_clearContent(XTextDocument* self)
{
    if (self) xtd_clearContent(self);
}

/** @brief 文档内容清空（= Qt 私有 `QTextDocumentPrivate::clear()`）。
 *  @details 块内容 + 锚点 + 加载缓存 + 标题元信息 + 撤销/重做栈 +
 *           modified 复位（私有直置，不发 modificationChanged——Qt 同口径）；
 *           修订计数随 init 复位（Qt QTextDocumentPrivate::init 的
 *           `revision = -1`，随后初始块插入使 revision 归 0，
 *           qtextdocument_p.cpp:162）。
 *           **资源登记表不动**（qtextdocument_p.cpp:239 的私有 clear 只清
 *           cachedResources）；公开 clear 另行调用 xtd_clearResources
 *           （qtextdocument.cpp:371-376）。内部装载路径（setPlainText /
 *           setHtml / Markdown 解析）走本函数：Qt 这三处也走私有 clear
 *           （qtextdocument.cpp setPlainText/setHtml 段），而 Markdown
 *           importer 在 Qt 里调公开 clear（连登记表清）——X 的图片解析在
 *           解析期按登记表取像素（Qt 在布局期按 resource provider 解析），
 *           抹掉登记表会使预注册图片失效 ⇒ 该内部差异单独登记（不在
 *           公开 clear 的矩阵行内）。
 *          B5 起两表分立：加载缓存 m_loadCache 在此清空，登记表 m_resources
 *          不动——clear 后再次导入会重读/重抓，用户登记不受影响。
 *          **信号口径**：Qt 的私有 clear 在 `inContentsChange` 保护下直接发
 *          一条 `contentsChange(0, len, 0)`（len = 清空前的文档字符数，
 *          qtextdocument_p.cpp:245-248；本机探针 clear "hello" ⇒ (0,6,0)），
 *          **不经 finishEdit ⇒ 不发 contentsChanged / blockCountChanged**
 *          （QTextEdit::clear 探针里额外的 changed/BCC 来自控制层，不是文档）。
 *          本函数按同一口径发射，并把去重/汇总基准同步到「1 个空块」。
 *          [text-document 2026-11-29] `emitSignal=false` 的**静默变体**供
 *          setHtml 装载路径用：Qt 的 setHtml = `d->clear()` + 导入器的
 *          一个编辑块 ⇒ 本机探针实测**两条** contentsChange
 *          （(0,旧,0) + (0,0,新)）；本波按任务书口径把内部装载路径
 *          **合并成单条 (0,旧,新)** ⇒ clear 条静默、由解析尾部统一发。 */
static void xtd_clearContentEx(XTextDocument* self, bool emitSignal)
{
    int oldChars;
    oldChars = XTextDocument_characterCountBytes(self);
    /* [T1 2026-12-03] clear 不经 xtd_changedCore ⇒ 此处单独失效对象缓存
     * （含 emitSignal=false 的 setHtml 装载内部路径）。 */
    xtd_invalidateObjectCache(self);
    xtd_clearBlocksOnly(self);
    /* [B6] 锚点表随内容 clear 清空（xtd_clearBlocksOnly 内已清；此处再
     * 显式收口一次——块数组分配失败的极端路径下 clear 也必须清表，
     * 避免「已 clear 但 scrollToAnchor 仍命中旧位置」）。 */
    xtd_anchorsClear(self);
    /* [B5] 加载缓存随文档 clear 清空（qtextdocument_p.cpp:239
     * `cachedResources.clear()`）——clear 后同 URL 会重新读盘/抓取；
     * addResource 登记表不动。条目释放、容量保留（再导入时免重分配）。 */
    xtd_loadCacheClear(self);
    if (self->m_title) XString_assign_utf8(self->m_title, "");
    xtd_clearUndoRedoArrays(self);
    self->m_modifiedFlag = false;
    self->m_modified = 0;
    xtd_notifyUndoRedo(self);
    if (emitSignal) xtd_emitContentsChange(self, 0, oldChars, 0);
    self->m_emittedCharCount = XTextDocument_characterCountBytes(self);
    self->m_emittedBlockCount = self->m_blockCount;
    self->m_changeValid = 0u;
    /* [B4] 清空同样使行表失效（clear 不经 xtd_changedCore ⇒ 此处单独
     * 通知布局器，与 Qt 的 documentChanged 口径一致）。 */
    if (self->m_layout)
        XTextDocumentLayout_documentChanged(self->m_layout, 0, oldChars, 0);
}

static void xtd_clearContent(XTextDocument* self)
{
    xtd_clearContentEx(self, true);
}

bool XTextDocument_isEmpty(const XTextDocument* self)
{
    /* 对标 Qt QTextDocument::isEmpty（qtextdocument.cpp:360-366）：
     *   `return d->length() <= 1;` ⇒ 按**字符数**判空（length() 是各块
     *   长度之和：空文档为 1、"abc" 为 4）。此前本库逐片段查「有无文本
     *   字节」⇒ 口径不同，两处可观察差异：① setPlainText("\n")（两个空块）
     *   Qt 判**非空**（length=2）而 X 判空；② 纯图片文档（Qt 字符数 2：
     *   图片占 U+FFFC 一位 + 块分隔符）Qt 判非空而 X 判空（本库图片片段
     *   的 text 恒为空串）。改用与 Qt 同单位的 characterCount 判定。 */
    if (!self) return true;
    return XTextDocument_characterCount(self) <= 1;
}

int XTextDocument_blockCount(const XTextDocument* self)
{
    return self ? self->m_blockCount : 0;
}

int XTextDocument_characterCount(const XTextDocument* self)
{
    int i, j, total = 0;
    if (!self) return 0;
    /* 对标 QTextDocument::characterCount（qtextdocument.cpp:925-930）=
     * QTextDocumentPrivate::length()（qtextdocument_p.h:190，
     * fragments.length()）⇒ 各块 `QTextBlock::length()` 之和：
     * **UTF-16 码元**（BMP 1、代理对 2）+ 每块 1 个块分隔符 U+2029。
     * 本库 XString 的内码缓冲即 XChar（uint16_t，UTF-16 码元；4 字节
     * UTF-8 码点解码为代理对），故文本部分直接用 XString_size 计码元，
     * 与 Qt 同单位。
     * 图片片段（image 非空）在 Qt 文档里是 ObjectReplacementCharacter
     * （U+FFFC）占 **1** 个字符——本机 Qt 6.8.0 offscreen 探针：
     * insertText("a")+insertImage+insertText("b") ⇒ count=4、
     * toPlainText="a\uFFFCb"、characterAt(1)=U+FFFC；仅图片 ⇒ count=2。
     * 本库图片片段 text 恒为空串（insertImageName 注），故按 1 补计。
     * 本机探针（Qt 6.8.0 offscreen）逐值：空文档 1、"abc" 4、"a\nb" 4、
     * "a\n" 3、"\n" 2、"a\n\nb" 5、"中文" 3、"a中文b" 5、"😀" 3、
     * "a😀b" 5、"中文\n中文" 6、图片占位 1。 */
    for (i = 0; i < self->m_blockCount; ++i) {
        for (j = 0; j < self->m_blocks[i].fragmentCount; ++j) {
            const XTDFragment* frag = &self->m_blocks[i].fragments[j];
            if (frag->image) {
                total += 1; /* ObjectReplacementCharacter（U+FFFC）。 */
                continue;
            }
            total += frag->text
                         ? (int)XString_size((const XContainer*)frag->text)
                         : 0;
        }
        ++total; /* 块分隔符 U+2029（QTextBlock::length() 的 +1）。 */
    }
    return total;
}

int XTextDocument_characterCountBytes(const XTextDocument* self)
{
    int i, j, total = 0;
    if (!self) return 0;
    for (i = 0; i < self->m_blockCount; ++i) {
        for (j = 0; j < self->m_blocks[i].fragmentCount; ++j)
            total += (int)XStrlen(xtd_fragText(&self->m_blocks[i].fragments[j]));
        /* 块分隔符计 1（与公开 characterCount 的 +1 位置口径同构）。 */
        ++total;
    }
    return total;
}

/* ==================== 文本导出 ==================== */

/** @brief 按「块间分隔符」拼接导出（内容字节不归一）。
 * @details 逐块拷贝片段文本，块间插入 `blockSep`（**最后一块之后不插**，
 *          与 Qt `QTextDocumentPrivate::plainText` 的「去掉尾块分隔符」
 *          同口径，qtextdocument_p.cpp:1307-1321：result.resize(length())
 *          后 `chop(1)` 砍掉末尾块分隔符）。
 *          **图片片段**：imagePlaceholder=true 时输出 U+FFFC（UTF-8
 *          EF BF BC）占一位——Qt 的 insertImage 写
 *          QChar::ObjectReplacementCharacter，`plainText()`/toPlainText
 *          因此含该字符（qtextcursor.cpp:2301-2310 /
 *          qtextdocument.cpp:1204-1219）；false 时图片不占字节（内部
 *          **字节定位**入口 findCursor/撤销快照沿用，保住
 *          `characterCountBytes` 的既有字节位置空间）。characterAt 自
 *          2026-11-26 起不再走本拼接器（按 UTF-16 码元空间逐片段读，
 *          与 characterCount 同空间——见其实现注释）。
 *          **内部按字节定位的入口（findCursor/撤销快照）必须用
 *          本函数**而不是公开 toPlainText：后者要做 NBSP/分隔符归一，字节
 *          数会缩短（NBSP 2 字节→1），与 `characterCountBytes` 的字节位置
 *          空间不再一致（光标/查找区间会整体错位）。
 * @param self 文档；NULL 返回 NULL。
 * @param blockSep 块间分隔符 UTF-8（'\n' 或 U+2029）。
 * @param sepLen 分隔符字节数。
 * @param imagePlaceholder 图片片段是否输出 U+FFFC 占位（公开导出 true）。
 * @return 堆 UTF-8（调用方 XFree_System 释放）；失败 NULL。
 */
static char* xtd_exportJoinedText(const XTextDocument* self,
                                  const char* blockSep, size_t sepLen,
                                  bool imagePlaceholder)
{
    int i, j;
    size_t total = 1; /* 终止符。 */
    size_t o = 0;
    char* out;
    if (!self) return NULL;
    for (i = 0; i < self->m_blockCount; ++i)
        for (j = 0; j < self->m_blocks[i].fragmentCount; ++j) {
            const XTDFragment* frag = &self->m_blocks[i].fragments[j];
            if (imagePlaceholder && frag->image)
                total += 3; /* U+FFFC（EF BF BC）。 */
            else
                total += XStrlen(xtd_fragText(frag));
        }
    if (self->m_blockCount > 1)
        total += (size_t)(self->m_blockCount - 1) * sepLen;
    out = (char*)XMalloc_System(total);
    if (!out) return NULL;
    for (i = 0; i < self->m_blockCount; ++i) {
        if (i > 0) {
            XMemcpy(out + o, blockSep, sepLen);
            o += sepLen;
        }
        for (j = 0; j < self->m_blocks[i].fragmentCount; ++j) {
            const XTDFragment* frag = &self->m_blocks[i].fragments[j];
            if (imagePlaceholder && frag->image) {
                out[o++] = (char)0xEF;
                out[o++] = (char)0xBF;
                out[o++] = (char)0xBC;
                continue;
            }
            {
                const char* t = xtd_fragText(frag);
                size_t len = XStrlen(t);
                XMemcpy(out + o, t, len); o += len;
            }
        }
    }
    out[o] = '\0';
    return out;
}

/** @brief toPlainText 的字符归一（对标 Qt 6.8
 *         `QTextDocument::toPlainText`，qtextdocument.cpp:1230-1257）。
 * @details 原位替换（输出恒不增长，扫描方向不必倒序）：
 *          - NBSP(U+00A0，UTF-8 C2 A0) → 空格（' '）；
 *          - U+2028/U+2029（E2 80 A8/A9）→ '\n'；
 *          - 0xFDD0/0xFDD1（QTextBeginningOfFrame/QTextEndOfFrame，
 *            EF B7 90/91）→ '\n'（Qt 同函数的 delims 一并替换）。
 *          逐字节扫描（不经 XString 解码），非法/截断序列原样拷贝；
 *          `r[1]`/`r[2]` 的最远读取落在终止符内，不会越界。
 */
static void xtd_plainTextNormalize(char* text)
{
    char* r = text;
    char* w = text;
    if (!text) return;
    while (*r) {
        unsigned char c0 = (unsigned char)r[0];
        if (c0 == 0xC2 && (unsigned char)r[1] == 0xA0) {
            *w++ = ' ';
            r += 2;
        } else if (c0 == 0xE2 && (unsigned char)r[1] == 0x80 &&
                   ((unsigned char)r[2] == 0xA8 ||
                    (unsigned char)r[2] == 0xA9)) {
            *w++ = '\n';
            r += 3;
        } else if (c0 == 0xEF && (unsigned char)r[1] == 0xB7 &&
                   ((unsigned char)r[2] == 0x90 ||
                    (unsigned char)r[2] == 0x91)) {
            *w++ = '\n';
            r += 3;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

char* XTextDocument_toPlainText(const XTextDocument* self)
{
    /* 对标 QTextDocument::toPlainText（qtextdocument.cpp:1230-1257）：
     * 块间直接写 '\n'（与「先取 U+2029 的 raw 再归一」输出等价），
     * 片段内容再按 Qt 三字符归一：NBSP→空格、U+2028/U+2029→'\n'
     * （本机 Qt 6.8.3 探针确认：raw 含 U+2029、toPlainText 变 U+000A）。
     * 块间因此仍是 '\n'——与既有断言同口径。
     * 图片片段输出 U+FFFC 占位（Qt 同源：QChar::ObjectReplacementCharacter
     * 在 plainText 里占一位）。 */
    char* out = xtd_exportJoinedText(self, "\n", 1, true);
    if (!out) return NULL;
    xtd_plainTextNormalize(out);
    return out;
}

/** @brief 按 '\n' 拆分填充块（setPlainText 与撤销快照恢复共用）。
 * @details 容量增长前补零新增槽位（realloc 不清零，旧实现直接抬
 *          m_blockCount 会让析构/clear 读到未初始化块的垃圾 fragment
 *          指针——越界读修复，见历史注）。
 *          **[B3] 末尾 '\n' 必须落成尾随空块**：Qt 6.8.0 offscreen 探针
 *          setPlainText("a\n") ⇒ blocks=2、setPlainText("\n") ⇒ blocks=2
 *          （旧实现 `while (*p)` 在终止符前收尾 ⇒ 尾空块丢失）。表格落盘
 *          形态「前导空块 + 单元格块 + 尾随空块」依赖该口径：撤销恢复
 *          （快照文本以 '\n' 结尾）少一块会让表格单元格下标整体错位。 */
static void xtd_fillPlainTextBlocks(XTextDocument* self, const char* utf8)
{
    const char* p;
    int blockIdx = 0;
    bool more = (utf8 != NULL);
    p = utf8;
    while (more) {
        const char* nl = XStrchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : XStrlen(p);
        if (blockIdx >= XTD_MAX_BLOCKS) break;
        if (blockIdx >= self->m_capacity) {
            int bi;
            int oldCap = self->m_capacity;
            xtd_ensureCapacity(self, blockIdx + 1);
            if (blockIdx >= self->m_capacity) break; /* 分配失败，截断 */
            for (bi = oldCap; bi < self->m_capacity; ++bi)
                XMemset(&self->m_blocks[bi], 0, sizeof(XTDBlock));
        }
        {
            XTDFragment* frag = &self->m_blocks[blockIdx].fragments[0];
            if (frag->text) XClassDelete(frag->text);
            frag->text = (len > 0)
                ? XString_create_with_length_utf8(p, len)
                : XString_create_utf8("");
            frag->m_fmtPoolIndex = -1; /* 未入池哨兵（块槽位 XMemset 残 0
                                          是假索引——池查询会错位取条目） */
            self->m_blocks[blockIdx].fragmentCount = 1;
        }
        blockIdx++;
        /* 有 '\n' ⇒ 继续（下一轮即使 p 指向终止符也建尾随空块）。 */
        more = (nl != NULL);
        if (more) p = nl + 1;
    }
    if (blockIdx > self->m_blockCount) self->m_blockCount = blockIdx;
    /* 装入片段统一入池（调用方 setPlainText/undo 快照恢复均先经
     * xtd_clearBlocksOnly 清池——此处重建即全量登记）。 */
    xtd_poolRebuild(self);
}

/** @brief 快照恢复专用：仅重建块内容（不清撤销/重做栈、不发
 *         documentLayoutChanged——undo/redo 内部路径，Qt 的 undo 亦不经
 *         setPlainText 公共口）。 */
static void xtd_setPlainTextNoHistory(XTextDocument* self, const char* utf8)
{
    int oldChars;
    if (!self) return;
    oldChars = XTextDocument_characterCountBytes(self);
    xtd_clearBlocksOnly(self);
    if (utf8 && utf8[0]) xtd_fillPlainTextBlocks(self, utf8);
    /* 快照恢复整体重装：removed = 恢复前字符数、added = 恢复后字符数
     * （setPlainText「清空 + 装入」两段等效的精确合并区间）。 */
    xtd_setPreciseChange(self, 0, oldChars,
                         XTextDocument_characterCountBytes(self));
    xtd_changed(self);
}

void XTextDocument_setPlainText(XTextDocument* self, const char* utf8)
{
    int newChars;
    int oldBlocks;
    if (!self) return;
    /* Qt 的 setPlainText = 清空 + 装入（同一编辑块）⇒ blockCountChanged
     * 只沿「替换前 → 替换后」发一次（本机探针：2 块被 "q" 替换 ⇒ 只有
     * 末尾的 blockCountChanged(1)）。clear() 会把去重基准同步成空文档的
     * 1 块，这里先存替换前块数、装入后回填基准，末次漏斗比较即得 Qt 口径。 */
    oldBlocks = self->m_blockCount;
    /* 对标 QTextDocument::setPlainText：撤销/重做历史随 clear 复位
     * （Qt 文档注记 "The undo/redo history is reset"）。C10 起走内容清空
     * （私有 d->clear 口径：保留 addResource 登记表，qtextdocument.cpp
     * setPlainText 调 d->clear() 而非公开 clear）。 */
    xtd_clearContent(self);
    xtd_emitVoid(self, (size_t)XTextDocument_documentLayoutChanged_signal);
    xtd_emitVoid(self, (size_t)XTextDocument_undoCommandAdded_signal);
    if (!utf8 || !utf8[0]) return;
    xtd_fillPlainTextBlocks(self, utf8);
    /* Qt 的 setPlainText = clear 后 `QTextCursor(this).insertText(text)`：
     * 装入段以 (0, 0, 新 characterCountBytes) 发射（本机探针 setPlainText("q")
     * 覆盖旧内容 ⇒ (0,6,0) + (0,0,2)；四块文本 ⇒ (0,0,8)）。 */
    newChars = XTextDocument_characterCountBytes(self);
    xtd_setPreciseChange(self, 0, 0, newChars);
    self->m_emittedBlockCount = oldBlocks;
    xtd_changed(self);
}

char* XTextDocument_toRawText(const XTextDocument* self)
{
    /* 对标 QTextDocument::toRawText（qtextdocument.cpp:1204-1219）：
     * = `QTextDocumentPrivate::plainText()` ⇒ 块间分隔符为 **U+2029**
     * （UTF-8 E2 80 A9），内容原样保留（NBSP 不折叠、不做 ASCII 归一）。
     * 本机 Qt 6.8.3 探针：raw 含 U+2029、toPlainText 变 U+000A；
     * 末块之后不插分隔符（Qt `chop(1)`，qtextdocument_p.cpp:1318-1319）。
     * 图片片段输出 U+FFFC 占位（Qt insertImage 写
     * QChar::ObjectReplacementCharacter，qtextcursor.cpp:2301-2310）。 */
    return xtd_exportJoinedText(self, "\xE2\x80\xA9", 3, true);
}


/* ==================== HTML 解析（富文本渲染子集） ==================== */

/* 内联标签嵌套上限（GAP-03/04 提升；[B9/SP-04 2026-12-08] 改**倍增
 * 扩容**）。初容量 16 层，栈满倍增至 128 层顶（Qt QTextHtmlParser 的
 * 节点栈无上限——qtexthtmlparser.cpp 的 std::vector，本层有界简化）；
 * 超顶或扩容失败的开启标签整体忽略、按溢出计数平衡丢弃，**解析收尾
 * 统一打一条日志**（不再静默，见 xtd_parseHtml 收尾 styleOverflow 同款
 * 口径）。栈为堆缓冲（XTDCharFormat × 128 ≈ 10KB，不占栈帧）；别名
 * 扫描循环仍按当前深度遍历，无第二处硬编码需同步。 */
#define XTD_INLINE_STACK_MIN 16
#define XTD_INLINE_STACK_MAX 128

/* 嵌套列表深度上限（§8.0g5）：超深 li 钳制在本层渲染（有界简化）。 */
#define XTD_LIST_MAX_DEPTH 4

/** @brief 列表上下文（嵌套栈元素：该层的 QTextListFormat 子集）。
 *  @details `type`/`start` 属性照 Qt QTextHtmlParser::applyAttributes 的
 *           Html_ul/Html_ol 分支落栈（qtexthtmlparser.cpp:1720-1747）：
 *           `type` 对 ul/ol 同一套映射（1/a/A/i/I 与 square/disc/circle/
 *           none），`start` 为列表起始序号。缺省：ul=Disc、ol=Decimal
 *           （qtexthtmlparser.cpp:2171-2177 的缺省 CSS list-style）。 */
typedef struct XTDListCtx
{
    bool ordered;
    int style;    /**< XTDListStyle（ul 缺省 Disc / ol 缺省 Decimal）。 */
    int start;    /**< 列表起始序号（缺省 1）。 */
    char suffix;  /**< 序号后缀（HTML 无此属性 ⇒ 恒 '.'，Qt 缺省）。 */
} XTDListCtx;

/** @brief HTML <font size> 1-7 标准磅值表（对标 Qt QTextHtmlParser 的
 *         字号梯度近似：8/10/12/14/18/24/36 磅）。 */
static const int xtd_fontSizeTable[7] = { 8, 10, 12, 14, 18, 24, 36 };

/** @brief 大小写不敏感匹配 p 处的标签/属性名（名称边界：后随字符须非
 *         字母数字，防止 "br" 被 "b" 误配；对标 HTML 标签大小写不敏感）。 */
static bool xtd_nameAt(const char* p, const char* name)
{
    while (*name) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != *name) return false;
        ++p;
        ++name;
    }
    if (((*p >= 'a') && (*p <= 'z')) || ((*p >= 'A') && (*p <= 'Z')) ||
        ((*p >= '0') && (*p <= '9')))
        return false;
    return true;
}

/** @brief 从 p 起找闭合标签 `</name`（大小写不敏感，名称边界同
 *         xtd_nameAt）；找不到返回 NULL。
 *  @details 只用于 `<title>` 内容跳过（标题是 head 元信息，不进正文）。
 *           扫描时逐 '<' 前进：title 文本内的其它标签会被越过，
 *           与 Qt parser 把 title 当 DisplayNone 节点整体的口径同向。 */
static const char* xtd_findCloseTag(const char* p, const char* name)
{
    while (p && *p) {
        const char* lt = XStrchr(p, '<');
        if (!lt) return NULL;
        if (lt[1] == '/' && xtd_nameAt(lt + 2, name)) return lt;
        p = lt + 1;
    }
    return NULL;
}

/** @brief 定位标签结束 '>'（引号内的 '>' 不算；对标属性值含 '>' 场景）。 */
static const char* xtd_tagEnd(const char* p)
{
    char quote = 0;
    while (*p) {
        if (quote) {
            if (*p == quote) quote = 0;
        } else if (*p == '"' || *p == '\'') {
            quote = *p;
        } else if (*p == '>') {
            return p;
        }
        ++p;
    }
    return p;
}

/** @brief 在标签体内读取属性值（双引号/单引号/无引号；属性值不做实体
 *         展开——子集边界）。 */
static bool xtd_attrValue(const char* begin, const char* end,
                          const char* name, char* out, size_t cap)
{
    size_t nlen = XStrlen(name);
    const char* q;
    if (cap == 0 || !begin || !end || nlen == 0) return false;
    out[0] = '\0';
    q = begin;
    while (q < end) {
        /* 对齐到属性名起点（跳过空白）。 */
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n'))
            ++q;
        if (q >= end) break;
        if ((size_t)(end - q) > nlen && XStrncmp(q, name, nlen) == 0) {
            const char* v = q + nlen;
            bool hit = false;
            if (*v == '=') {
                hit = true;
            } else if (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') {
                while (v < end && (*v == ' ' || *v == '\t' ||
                                   *v == '\r' || *v == '\n'))
                    ++v;
                hit = (v < end && *v == '=');
            }
            if (hit && v < end) {
                char quote = 0;
                const char* s;
                size_t n;
                ++v;
                while (v < end && (*v == ' ' || *v == '\t')) ++v;
                if (v < end && (*v == '"' || *v == '\'')) quote = *v++;
                s = v;
                while (v < end) {
                    if (quote) {
                        if (*v == quote) break;
                    } else if (*v == ' ' || *v == '\t' ||
                               *v == '\r' || *v == '\n') {
                        break;
                    }
                    ++v;
                }
                n = (size_t)(v - s);
                if (n >= cap) n = cap - 1;
                if (n > 0) XMemcpy(out, s, n);
                out[n] = '\0';
                return true;
            }
        }
        /* 跳过当前 token。 */
        while (q < end && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n')
            ++q;
    }
    return false;
}

/** @brief 解析器当前插入点 → 文档字符位置。
 *  @details 口径 = `xtd_posLocate` 的绝对位置空间：已完成的各块按
 *           「文本字节 + 1 个块分隔符」累加，再加上当前块已写入的文本
 *           字节数。锚点登记（`<a name>` / `id`）落在**当前可见字符的
 *           起点**——与 Qt 把 AnchorName 设在锚点后首字符的 charFormat
 *           上等价（qtextdocumentfragment.cpp:641-650：namedAnchors 在
 *           首个字符插入时落到 format；空锚点则由 appendBlock 落到下一
 *           块首，qtextdocumentfragment.cpp:1259-1262——本层取标签处的
 *           当前插入点，差异已登记）。
 *  @param self 目标文档。
 *  @param blockIdx 当前块下标（越界钳到块数）。
 *  @return 文档字符位置（>=0）。 */
static int xtd_parsePosition(const XTextDocument* self, int blockIdx)
{
    int i;
    int pos = 0;
    if (!self || !self->m_blocks) return 0;
    if (blockIdx < 0) blockIdx = 0;
    if (blockIdx > self->m_blockCount) blockIdx = self->m_blockCount;
    for (i = 0; i < blockIdx; ++i) {
        pos += xtd_blockCharCount(&self->m_blocks[i]);
        ++pos; /* 块分隔符（QTextBlock::length() = 文本 + 1）。 */
    }
    if (blockIdx < self->m_blockCount)
        pos += xtd_blockCharCount(&self->m_blocks[blockIdx]);
    return pos;
}

/** @brief style 属性串中取指定 CSS 属性值（分号分隔 name:value 对，
 *         名比较大小写不敏感；值截到分号/空白；§8.0g5 span 子集）。
 *  [GAP-03/04 修正] 旧实现找到冒号后 `p = q+1` 跳进**值**里，下一轮把
 *  值当属性名扫描 ⇒ 多声明 style 只有第一条能被取到（如
 *  `color:red; font-size:14pt` 取 font-size 恒 false）。现按分号推进到
 *  下一条声明，保证任意顺序的多属性都能命中。 */
static bool xtd_styleValue(const char* style, const char* prop,
                           char* out, int outCap)
{
    int plen;
    const char* p;
    if (!style || !prop || !out || outCap <= 0) return false;
    plen = (int)XStrlen(prop);
    p = style;
    while (*p) {
        const char* q;
        while (*p == ' ' || *p == '\t' || *p == ';') ++p;
        if (!*p) break;
        q = p;
        while (*q && *q != ':') ++q;
        if (*q != ':') break;
        if ((int)(q - p) == plen) {
            bool match = true;
            int i;
            for (i = 0; i < plen; ++i) {
                char c = p[i], d = prop[i];
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                if (d >= 'A' && d <= 'Z') d = (char)(d - 'A' + 'a');
                if (c != d) { match = false; break; }
            }
            if (match) {
                const char* v = q + 1;
                const char* e;
                int n;
                while (*v == ' ' || *v == '\t') ++v;
                e = v;
                while (*e && *e != ';' && *e != ' ' && *e != '\t') ++e;
                n = (int)(e - v);
                if (n > 0) {
                    if (n >= outCap) n = outCap - 1;
                    XMemcpy(out, v, (size_t)n);
                    out[n] = '\0';
                    return true;
                }
            }
        }
        /* 推进到本条声明值的末尾（分号处）；下一轮 while 跳过 ';'。 */
        p = q + 1;
        while (*p && *p != ';') ++p;
    }
    return false;
}

/**
 * @brief style 属性串中取指定 CSS 属性的**完整值**（到分号为止，去首尾
 *        空白；与 xtd_styleValue 的单值口径并行）。
 * @details `text-decoration: underline overline` 这类「空格分隔多值」属性
 *          需要整串交给列表解析（Qt QCss 按 Value 列表逐值应用，
 *           qcssparser.cpp:1235-1258）；xtd_styleValue 在第一个空格处截断
 *          会只剩首个 token。
 */
static bool xtd_styleValueFull(const char* style, const char* prop,
                               char* out, int outCap)
{
    int plen;
    const char* p;
    if (!style || !prop || !out || outCap <= 0) return false;
    plen = (int)XStrlen(prop);
    p = style;
    while (*p) {
        const char* q;
        while (*p == ' ' || *p == '\t' || *p == ';') ++p;
        if (!*p) break;
        q = p;
        while (*q && *q != ':') ++q;
        if (*q != ':') break;
        if ((int)(q - p) == plen) {
            bool match = true;
            int i;
            for (i = 0; i < plen; ++i) {
                char c = p[i], d = prop[i];
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                if (d >= 'A' && d <= 'Z') d = (char)(d - 'A' + 'a');
                if (c != d) { match = false; break; }
            }
            if (match) {
                const char* v = q + 1;
                const char* e;
                int n;
                while (*v == ' ' || *v == '\t') ++v;
                e = v;
                while (*e && *e != ';') ++e;
                while (e > v && (e[-1] == ' ' || e[-1] == '\t')) --e;
                n = (int)(e - v);
                if (n > 0) {
                    if (n >= outCap) n = outCap - 1;
                    XMemcpy(out, v, (size_t)n);
                    out[n] = '\0';
                    return true;
                }
            }
        }
        p = q + 1;
        while (*p && *p != ';') ++p;
    }
    return false;
}

/** @brief 大小写不敏感字符串比较（HTML 属性值用；对标 HTML 大小写
 *         不敏感语义）。 */
static bool xtd_ieqStr(const char* a, const char* b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

/* ---- [GAP-03/04] 常见 CSS 内联样式应用（有界对齐 Qt 6.8） ----
 * 前置声明：本段定义在 xtd_parseColor / xtd_parseAlign 之前，须先声明。
 * 单一入口 xtd_applyCssDeclarations 把 style 声明串里的常用属性落到
 * XTDCharFormat（字符级）/ 块对齐（text-align）。属性集合：
 *   color / background-color / font-size / font-family / font-weight /
 *   font-style / text-decoration / text-align。
 * 对标 QTextHtmlParser::applyCssDeclarations（qtexthtmlparser.cpp），
 * 只做纯值字段可承载的子集；不支持的声明静默忽略（子集边界，不产生
 * 假格式）。所有属性名大小写不敏感，值大小写不敏感比较。 */
static bool xtd_parseColor(const char* s, uint32_t* out);
static int xtd_parseAlign(const char* val);
/* [SP-05 2026-12-05] 区间标识符比较（定义在样式表节；text-decoration
 * 列表解析在更早的 CSS 声明节使用，需前置声明）。 */
static bool xtd_cssIdentEq(const char* p, const char* end,
                           const char* name, size_t nameLen);

/**
 * @brief font-size 声明取值：px / pt / 纯数字 → 磅值。
 * @details Qt 的 CSS font-size 到 QTextCharFormat 走 pointSize（px 按
 *          96dpi 折算约 = px*0.75，四舍五入）；本层按整磅近似承载，
 *          钳到 [1,96]（与 xtd_applyFontSize 同口径）。解析失败返回 false
 *          保持原字号。
 */
static bool xtd_cssFontSize(const char* val, int* outPt)
{
    const char* q = val;
    int n = 0;
    bool px = false;
    if (!val || !outPt) return false;
    while (*q >= '0' && *q <= '9') {
        n = n * 10 + (*q - '0');
        ++q;
        if (n > 100000) return false;
    }
    if (q == val) return false;
    if (xtd_ieqStr(q, "px")) px = true;
    else if (xtd_ieqStr(q, "pt")) px = false;
    else if (*q) return false; /* 拒绝未知单位，不猜。 */
    /* 纯数字按磅直载（与 <font size=N> 越界档同口径）。 */
    if (px) n = (n * 3 + 2) / 4; /* px→pt，四舍五入。 */
    if (n < 1) n = 1;
    if (n > 96) n = 96;
    *outPt = n;
    return true;
}

/**
 * @brief 字体族声明取值：去掉引号/comma 列表取第一族名。
 * @details 只承载首个族名（XTDCharFormat 只有单个 XString*），逗号后的
 *          回退族忽略。返回值需调用方 XClassDelete（或移交 fmt 拥有）。
 */
static XString* xtd_cssFontFamily(const char* val)
{
    const char* s;
    const char* e;
    if (!val || !*val) return NULL;
    s = val;
    while (*s && (*s == '"' || *s == '\'')) ++s;
    e = s;
    while (*e && *e != ',' && *e != '"' && *e != '\'') ++e;
    if (e == s) return NULL;
    return XString_create_with_length_utf8(s, (size_t)(e - s));
}

/**
 * @brief CSS font-family 专用入口：替换 fmt 的字族，处理别名防双释放。
 * @param fmt 当前字符格式（栈已压入其浅拷贝）。
 * @param stack 内联格式栈（可为 NULL：不检查别名，直接替换）。
 * @param depth 当前栈深。
 * @param style style 属性串。
 */
static void xtd_applyCssFontFamily(XTDCharFormat* fmt,
                                   const XTDCharFormat* stack, int depth,
                                   const char* style)
{
    char buf[128];
    XString* fam;
    int si;
    bool aliased = false;
    if (!fmt || !style) return;
    if (!xtd_styleValue(style, "font-family", buf, sizeof(buf))) return;
    fam = xtd_cssFontFamily(buf);
    if (!fam) return;
    if (fmt->fontFamily && stack) {
        for (si = 0; si < depth; ++si) {
            if (stack[si].fontFamily == fmt->fontFamily) {
                aliased = true;
                break;
            }
        }
    }
    if (fmt->fontFamily && !aliased) XClassDelete(fmt->fontFamily);
    fmt->fontFamily = fam;
}

/* ===== [SP-05 2026-12-05] 字距/词距/上划线 CSS 值解析（Qt QCss 同口径） =====
 * 依据：QCss::ValueExtractor::extractFont 对 LetterSpacing/WordSpacing/
 * TextTransform/FontVariant/TextDecoration 逐声明应用到 QFont
 * （qcssparser.cpp:1343-1372），随后 QTextCharFormat::setFont 把 QFont
 * 的字距/词距/上划线映射成属性键（qtextformat.cpp:2100-2140）。
 * 本层直接落 XTDCharFormat 纯值字段（无 QFont 中间态）：
 * - letter-spacing: `em` ⇒ 百分比档 (v+1)*100；`px` ⇒ 绝对档 v
 *   （qcssparser.cpp:1264-1280 原文公式）；其余单位忽略。
 * - word-spacing: 仅 `px`（qcssparser.cpp:1282-1293）。
 * - text-decoration: 空格分隔列表，underline/overline/line-through
 *   逐 token 置位、none 清三线（qcssparser.cpp:1235-1258）。 */

/** @brief 十进制数（可带符号/小数点；[s,end) 必须整体匹配）解析。 */
static bool xtd_cssNumber(const char* s, const char* end, double* out)
{
    bool neg = false;
    double v = 0.0;
    double frac = 0.1;
    int digits = 0;
    if (!s || !end || !out || s >= end) return false;
    if (*s == '+' || *s == '-') {
        neg = (*s == '-');
        ++s;
    }
    while (s < end && *s >= '0' && *s <= '9') {
        v = v * 10.0 + (double)(*s - '0');
        ++s;
        ++digits;
    }
    if (s < end && *s == '.') {
        ++s;
        while (s < end && *s >= '0' && *s <= '9') {
            v += (double)(*s - '0') * frac;
            frac *= 0.1;
            ++s;
            ++digits;
        }
    }
    if (digits == 0 || s != end) return false;
    *out = neg ? -v : v;
    return true;
}

/** @brief 取「数字+指定单位后缀」的值（大小写不敏感；无前缀空白）。 */
static bool xtd_cssUnitValue(const char* val, const char* unit, double* out)
{
    char tmp[64];
    size_t n;
    size_t ul;
    if (!val || !unit || !out) return false;
    while (*val == ' ' || *val == '\t') ++val;
    n = XStrlen(val);
    while (n > 0 && (val[n - 1] == ' ' || val[n - 1] == '\t')) --n;
    if (n == 0 || n >= sizeof(tmp)) return false;
    ul = XStrlen(unit);
    if (n <= ul) return false;
    XMemcpy(tmp, val, n);
    tmp[n] = '\0';
    if (!xtd_ieqStr(tmp + n - ul, unit)) return false;
    tmp[n - ul] = '\0';
    return xtd_cssNumber(tmp, tmp + n - ul, out);
}

/** @brief letter-spacing 声明应用到字符格式（未命中/非法值返回 false）。 */
static bool xtd_cssLetterSpacing(const char* val, XTDCharFormat* fmt)
{
    double v;
    if (!fmt || !val) return false;
    if (xtd_cssUnitValue(val, "px", &v)) {
        fmt->letterSpacingSet = 1;
        fmt->letterSpacingAbsolute = 1;
        fmt->letterSpacingValue = (float)v;
        return true;
    }
    if (xtd_cssUnitValue(val, "em", &v)) {
        fmt->letterSpacingSet = 1;
        fmt->letterSpacingAbsolute = 0;
        fmt->letterSpacingValue = (float)((v + 1.0) * 100.0);
        return true;
    }
    return false;
}

/** @brief word-spacing 声明应用到字符格式（Qt 只认 px）。 */
static bool xtd_cssWordSpacing(const char* val, XTDCharFormat* fmt)
{
    double v;
    if (!fmt || !val) return false;
    if (!xtd_cssUnitValue(val, "px", &v)) return false;
    fmt->wordSpacingSet = 1;
    fmt->wordSpacingValue = (float)v;
    return true;
}

/**
 * @brief [SP-05b 2026-12-06] text-transform/font-variant 声明 → capitalization。
 * @details Qt QCss setTextTransformFromValue / setFontVariantFromValue
 *          （qcssparser.cpp:1331-1347）：none/normal → MixedCase、uppercase →
 *          AllUppercase、lowercase → AllLowercase、small-caps（font-variant）
 *          → SmallCaps。capitalize 在 Qt CSS 无对应（QCss 值表无该关键字），
 *          不解析。落「已设」位（属性存在即 hasProperty=true）。
 * @param variant true=font-variant（认 normal/small-caps）；false=text-transform
 *        （认 none/uppercase/lowercase）。
 */
static bool xtd_cssCapitalization(const char* val, XTDCharFormat* fmt,
                                  bool variant)
{
    if (!fmt || !val) return false;
    if (variant) {
        if (xtd_ieqStr(val, "small-caps")) {
            fmt->capitalizationSet = 1;
            fmt->capitalization = 3u; /* XFont_SmallCaps */
            return true;
        }
        if (xtd_ieqStr(val, "normal")) {
            fmt->capitalizationSet = 1;
            fmt->capitalization = 0u; /* XFont_MixedCase */
            return true;
        }
        return false;
    }
    if (xtd_ieqStr(val, "uppercase")) {
        fmt->capitalizationSet = 1;
        fmt->capitalization = 1u; /* XFont_AllUppercase */
        return true;
    }
    if (xtd_ieqStr(val, "lowercase")) {
        fmt->capitalizationSet = 1;
        fmt->capitalization = 2u; /* XFont_AllLowercase */
        return true;
    }
    if (xtd_ieqStr(val, "none")) {
        fmt->capitalizationSet = 1;
        fmt->capitalization = 0u; /* XFont_MixedCase */
        return true;
    }
    return false;
}

/**
 * @brief [SP-05b 2026-12-06] font-stretch 声明 → stretch（百分比）。
 * @details **X 扩展，非 Qt CSS 行为**：Qt QCss 值表无 font-stretch 属性
 *          （qcssparser.cpp:100-160 属性表确认），但 QTextCharFormat::
 *          fontStretch()（qtextformat.h:497-500，键 FontStretch=0x1FEA）有
 *          属性面。为让属性往返/HTML 往返可验证，X 在 CSS 层认
 *          `font-stretch: <百分比>` 与关键字（condensed=75/expanded=125 等，
 *          XFont_Stretch 同值域），落 stretchSet+stretchValue。**绘制端
 *          无字体选面消费**（X 无 QTextEngine）——如实登记 leftover。
 */
static bool xtd_cssFontStretch(const char* val, XTDCharFormat* fmt)
{
    double v;
    if (!fmt || !val) return false;
    if (xtd_cssUnitValue(val, "%", &v)) {
        fmt->stretchSet = 1;
        fmt->stretchValue = (int)(v + 0.5);
        return true;
    }
    if (xtd_ieqStr(val, "ultra-condensed")) v = 50;
    else if (xtd_ieqStr(val, "extra-condensed")) v = 62;
    else if (xtd_ieqStr(val, "condensed")) v = 75;
    else if (xtd_ieqStr(val, "semi-condensed")) v = 87;
    else if (xtd_ieqStr(val, "normal")) v = 100;
    else if (xtd_ieqStr(val, "semi-expanded")) v = 112;
    else if (xtd_ieqStr(val, "expanded")) v = 125;
    else if (xtd_ieqStr(val, "extra-expanded")) v = 150;
    else if (xtd_ieqStr(val, "ultra-expanded")) v = 200;
    else return false;
    fmt->stretchSet = 1;
    fmt->stretchValue = (int)v;
    return true;
}

/** @brief text-decoration 声明（空格分隔列表）应用到字符格式三线。 */
static bool xtd_cssTextDecoration(const char* val, XTDCharFormat* fmt)
{
    const char* p = val;
    bool any = false;
    if (!fmt || !val) return false;
    while (*p) {
        const char* s;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
            ++p;
        if (xtd_cssIdentEq(s, p, "underline", 9)) {
            fmt->underline = true;
            any = true;
        } else if (xtd_cssIdentEq(s, p, "overline", 8)) {
            fmt->overline = true;
            any = true;
        } else if (xtd_cssIdentEq(s, p, "line-through", 12)) {
            fmt->strikeOut = true;
            any = true;
        } else if (xtd_cssIdentEq(s, p, "none", 4)) {
            fmt->underline = false;
            fmt->overline = false;
            fmt->strikeOut = false;
            any = true;
        }
        /* 未知 token：忽略（Qt default 分支同）。 */
    }
    return any;
}

/**
 * @brief CSS 声明串应用到字符格式与块对齐（有界子集）。
 * @param fmt 目标字符格式（可 NULL：只处理块对齐）。
 * @param alignOut 块对齐输出（可 NULL：只处理字符格式）；仅 text-align
 *        命中时写入，未命中保持原值。
 * @param style style 属性串；NULL/空为无操作。
 * @note font-family 不在此处理（需栈别名防双释放），走
 *       xtd_applyCssFontFamily 专用入口。
 */
static void xtd_applyCssDeclarations(XTDCharFormat* fmt, int* alignOut,
                                     const char* style)
{
    char buf[128];
    uint32_t color;
    if (!style || !*style) return;
    if (fmt && xtd_styleValue(style, "color", buf, sizeof(buf)) &&
        xtd_parseColor(buf, &color))
        fmt->fgColor = color;
    if (fmt && xtd_styleValue(style, "background-color", buf, sizeof(buf)) &&
        xtd_parseColor(buf, &color))
        fmt->bgColor = color;
    if (fmt && xtd_styleValue(style, "font-size", buf, sizeof(buf))) {
        int pt;
        if (xtd_cssFontSize(buf, &pt)) fmt->fontPointSize = (uint16_t)pt;
    }
    if (fmt && xtd_styleValue(style, "font-weight", buf, sizeof(buf))) {
        if (xtd_ieqStr(buf, "bold") || xtd_ieqStr(buf, "bolder") ||
            xtd_ieqStr(buf, "700") || xtd_ieqStr(buf, "800") ||
            xtd_ieqStr(buf, "900"))
            fmt->bold = true;
        else if (xtd_ieqStr(buf, "normal") || xtd_ieqStr(buf, "400"))
            fmt->bold = false;
    }
    if (fmt && xtd_styleValue(style, "font-style", buf, sizeof(buf))) {
        if (xtd_ieqStr(buf, "italic") || xtd_ieqStr(buf, "oblique"))
            fmt->italic = true;
        else if (xtd_ieqStr(buf, "normal"))
            fmt->italic = false;
    }
    /* [SP-05 2026-12-05] text-decoration 改**整值列表**解析（underline
     * overline line-through 可组合；none 清三线），对齐 Qt QCss 逐值
     * 应用（qcssparser.cpp:1235-1258）。旧实现按单 token 精确匹配，
     * 只认 underline/line-through/none。 */
    if (fmt && xtd_styleValueFull(style, "text-decoration", buf,
                                  sizeof(buf)))
        xtd_cssTextDecoration(buf, fmt);
    /* [SP-05 2026-12-05] 字距/词距（Qt QCss extractFont 的
     * LetterSpacing/WordSpacing，qcssparser.cpp:1264-1293）。 */
    if (fmt && xtd_styleValue(style, "letter-spacing", buf, sizeof(buf)))
        xtd_cssLetterSpacing(buf, fmt);
    if (fmt && xtd_styleValue(style, "word-spacing", buf, sizeof(buf)))
        xtd_cssWordSpacing(buf, fmt);
    /* [SP-05b 2026-12-06] text-transform/font-variant → capitalization、
     * font-stretch → stretch（Qt 前两者 qcssparser.cpp:1331-1347；
     * font-stretch 是 X 扩展——Qt CSS 无此属性，见 xtd_cssFontStretch 注）。 */
    if (fmt && xtd_styleValue(style, "text-transform", buf, sizeof(buf)))
        xtd_cssCapitalization(buf, fmt, false);
    if (fmt && xtd_styleValue(style, "font-variant", buf, sizeof(buf)))
        xtd_cssCapitalization(buf, fmt, true);
    if (fmt && xtd_styleValue(style, "font-stretch", buf, sizeof(buf)))
        xtd_cssFontStretch(buf, fmt);
    /* [基线六行簇 2026-11-30] vertical-align（Qt CssVerticalAlignment，
     * qtexthtmlparser.cpp:1347-1354）：super/sub 落对齐位；baseline/
     * normal/其余标识符/百分比值 → AlignNormal（default 分支）= 清位。
     * middle/top/bottom 本层无承载位（登记差异）⇒ 同落「无对齐位」。
     * 三基线**不由解析设定**（Qt 全解析链只落 verticalAlignment——
     * 0x2025/0x2026/0x2027 三键 HTML/CSS 侧均无写入点）⇒ 保持未设 =
     * 绘制期回落文档级缺省。不可继承（VerticalAlignment 不在
     * QCss isInheritable 集，qcssparser.cpp:364-389）⇒ 只落本入口、
     * 不落 xtd_applyCssInheritableDeclarations。 */
    if (fmt && xtd_styleValue(style, "vertical-align", buf, sizeof(buf))) {
        if (xtd_ieqStr(buf, "super")) {
            fmt->superScript = true;
            fmt->subScript = false;
        } else if (xtd_ieqStr(buf, "sub")) {
            fmt->subScript = true;
            fmt->superScript = false;
        } else {
            /* AlignNormal 及本层不可承载的 middle/top/bottom：清位。 */
            fmt->superScript = false;
            fmt->subScript = false;
        }
    }
    if (alignOut && xtd_styleValue(style, "text-align", buf, sizeof(buf))) {
        int a = xtd_parseAlign(buf);
        if (a != 0) *alignOut = a;
    }
}

/** @brief white-space 声明取值：0=normal、1=pre/pre-wrap/pre-line（保留
 *         空白）、2=nowrap。未命中返回 false。
 *  @details 对齐 Qt `QCss::Whitespace`（qcssparser.cpp 的 Value_Pre/
 *           PreWrap/NoWrap）与 HTML 侧 `standardDeclarationForNode` 给
 *           `<pre>`/`<br>`/`<nobr>` 注入的 whitespace 声明
 *           （qtexthtmlparser.cpp:2180-2218）。 */
static bool xtd_cssWhiteSpaceValue(const char* style, int* out)
{
    char buf[64];
    if (!style || !out) return false;
    if (!xtd_styleValue(style, "white-space", buf, sizeof(buf))) return false;
    if (xtd_ieqStr(buf, "pre") || xtd_ieqStr(buf, "pre-wrap") ||
        xtd_ieqStr(buf, "pre-line") || xtd_ieqStr(buf, "break-spaces"))
        *out = 1;
    else if (xtd_ieqStr(buf, "nowrap")) *out = 2;
    else if (xtd_ieqStr(buf, "normal")) *out = 0;
    else return false;
    return true;
}

/** @brief list-style-type 声明取值 → XTDListStyle（Qt `ListStyle` 同值）。
 *  @details `none` 落 `XTDListStyle_Undefined`（0），与本层
 *           `<ul type="none">` 的既有编码一致（见 XTDBlock.listStyleCode 注）。 */
static bool xtd_cssListStyleValue(const char* style, int* out)
{
    char buf[64];
    int v;
    if (!style || !out) return false;
    if (!xtd_styleValue(style, "list-style-type", buf, sizeof(buf)))
        return false;
    if (xtd_ieqStr(buf, "disc")) v = (int)XTDListStyle_Disc;
    else if (xtd_ieqStr(buf, "circle")) v = (int)XTDListStyle_Circle;
    else if (xtd_ieqStr(buf, "square")) v = (int)XTDListStyle_Square;
    else if (xtd_ieqStr(buf, "decimal")) v = (int)XTDListStyle_Decimal;
    else if (xtd_ieqStr(buf, "lower-alpha") || xtd_ieqStr(buf, "lower-latin"))
        v = (int)XTDListStyle_LowerAlpha;
    else if (xtd_ieqStr(buf, "upper-alpha") || xtd_ieqStr(buf, "upper-latin"))
        v = (int)XTDListStyle_UpperAlpha;
    else if (xtd_ieqStr(buf, "lower-roman")) v = (int)XTDListStyle_LowerRoman;
    else if (xtd_ieqStr(buf, "upper-roman")) v = (int)XTDListStyle_UpperRoman;
    else if (xtd_ieqStr(buf, "none")) v = (int)XTDListStyle_Undefined;
    else return false;
    *out = v;
    return true;
}

/* ===== [B9/SP-04 2026-12-08] CSS 盒面三属性（margin/padding/line-height）
 * 落块（XTDBlock 尾部盒字段）。Qt 口径：
 * - margin/padding：ValueExtractor::extractBox 收 margin(-top/right/
 *   bottom/left) 与 padding(-…)（qcssparser.cpp:528-557），简写经
 *   lengthValues 按 CSS 顺序 top/right/bottom/left 展开 1~4 值
 *   （qcssparser.cpp:448-470）；Qt 把 node margin 落到
 *   QTextBlockFormat 的 Block*Margin 属性。本层 `%`/`em`/`pt` 等其它
 *   单位不收（无布局承载，登记）；绘制/布局端不消费（leftover）。
 * - line-height：`<n>px` ⇒ 固定行高（Qt MinimumHeight 档）、`<n>%` ⇒
 *   比例行高（ProportionalHeight）、无单位纯数 ⇒ ×100 比例
 *   （qtexthtmlparser.cpp:1284-1311）；非法值不改（Qt SingleHeight 同效）。
 * ========================================================================= */

/** @brief 盒面长度取值：`<n>px` 与无单位纯数（CSS 仅 0 可无单位，本层
 *         按 Qt lengthValue 的宽松口径同收纯数按 px）；`%`/`em`/`pt`
 *         等其它单位不收（返回 false 保持未设）。 */
static bool xtd_cssBoxLength(const char* val, double* out)
{
    const char* s;
    const char* e;
    if (!val || !out) return false;
    if (xtd_cssUnitValue(val, "px", out)) return true;
    s = val;
    while (*s == ' ' || *s == '\t') ++s;
    e = s + XStrlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t')) --e;
    if (s >= e) return false;
    return xtd_cssNumber(s, e, out);
}

/** @brief 单边落值（isMargin 选 margin/padding 组；side 为 XTDBoxSide）。 */
static void xtd_cssBoxSideSet(XTDBlock* blk, bool isMargin, int side, double v)
{
    if (!blk || side < 0 || side > 3) return;
    if (isMargin) {
        blk->margin[side] = v;
        blk->marginSetMask |= (uint16_t)(1u << side);
    } else {
        blk->padding[side] = v;
        blk->paddingSetMask |= (uint16_t)(1u << side);
    }
}

/** @brief margin/padding 简写展开（1~4 值；顺序照 Qt lengthValues 的
 *         top/right/bottom/left，qcssparser.cpp:448-470）。
 *  @details 任一 token 非法 ⇒ 整条声明弃置（fail-closed，不猜半边）。 */
static void xtd_cssBoxShorthandApply(XTDBlock* blk, bool isMargin,
                                     const char* val)
{
    double v[4];
    int n = 0;
    const char* p = val;
    if (!blk || !val) return;
    while (*p && n < 4) {
        char tok[64];
        const char* s;
        size_t len;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        len = (size_t)(p - s);
        if (len == 0 || len >= sizeof(tok)) return;
        XMemcpy(tok, s, len);
        tok[len] = '\0';
        if (!xtd_cssBoxLength(tok, &v[n])) return; /* 非法 token：整条弃。 */
        ++n;
    }
    if (n <= 0) return;
    if (n == 1) {
        xtd_cssBoxSideSet(blk, isMargin, 0, v[0]);
        xtd_cssBoxSideSet(blk, isMargin, 1, v[0]);
        xtd_cssBoxSideSet(blk, isMargin, 2, v[0]);
        xtd_cssBoxSideSet(blk, isMargin, 3, v[0]);
    } else if (n == 2) {
        xtd_cssBoxSideSet(blk, isMargin, 0, v[0]);
        xtd_cssBoxSideSet(blk, isMargin, 2, v[0]);
        xtd_cssBoxSideSet(blk, isMargin, 1, v[1]);
        xtd_cssBoxSideSet(blk, isMargin, 3, v[1]);
    } else if (n == 3) {
        xtd_cssBoxSideSet(blk, isMargin, 0, v[0]);
        xtd_cssBoxSideSet(blk, isMargin, 1, v[1]);
        xtd_cssBoxSideSet(blk, isMargin, 2, v[2]);
        xtd_cssBoxSideSet(blk, isMargin, 3, v[1]);
    } else {
        xtd_cssBoxSideSet(blk, isMargin, 0, v[0]);
        xtd_cssBoxSideSet(blk, isMargin, 1, v[1]);
        xtd_cssBoxSideSet(blk, isMargin, 2, v[2]);
        xtd_cssBoxSideSet(blk, isMargin, 3, v[3]);
    }
}

/** @brief [返修-B9 2026-12-09] 声明名区间与 NUL 串比较（大小写不敏感；
 *         仅用于盒面属性名，name 必须是小写字面量）。 */
static bool xtd_cssNameIs(const char* s, const char* e, const char* name)
{
    size_t n = (size_t)(e - s);
    size_t i;
    if (!s || !name || n != XStrlen(name)) return false;
    for (i = 0; i < n; ++i) {
        char a = s[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != name[i]) return false;
    }
    return true;
}

/** @brief CSS 声明串的盒面三属性落块（内联 style 与样式表级联共用底层；
 *         调用方按级联序（低→高）逐条喂 ⇒ 后者覆盖前者，CSS 语义）。
 *  @details [返修-B9 2026-12-09 复核实锅] 旧实现固定「先简写、后长手」，
 *           与声明在串里的真实先后无关 ⇒ `style="margin-left:7px;
 *           margin:10px"` 得到 left=7（CSS/Qt 应为 10），`line-height`
 *           也取**第一个**匹配。Qt 的 ValueExtractor::extractBox 按
 *           declarations 顺序遍历、同属性**后者胜**
 *           （qcssparser.cpp:528-557：for 循环逐条 switch，无「简写先」
 *           的次序特权），QTextHtmlParser 的 QCss::LineHeight 分支同理
 *           （qtexthtmlparser.cpp:1284-1311）⇒ 本层同构：单趟**按声明
 *           原文顺序**解析，简写在出现位置展开、长手/line-height 各自
 *           落值（后写覆盖先写）。 */
static void xtd_applyCssBoxDeclarations(XTDBlock* blk, const char* style)
{
    static const char* const marginNames[4] = {
        "margin-top", "margin-right", "margin-bottom", "margin-left"
    };
    static const char* const paddingNames[4] = {
        "padding-top", "padding-right", "padding-bottom", "padding-left"
    };
    const char* p;
    if (!blk || !style || !*style) return;
    p = style;
    while (*p) {
        const char* nameBegin;
        const char* nameEnd;
        const char* v;
        const char* ve;
        char valBuf[128];
        size_t n;
        double d;
        int side;
        bool hit = false;
        while (*p == ' ' || *p == '\t' || *p == ';') ++p;
        if (!*p) break;
        nameBegin = p;
        while (*p && *p != ':') ++p;
        if (*p != ':') break; /* 无冒号的残片：同 xtd_styleValue 的收口。 */
        nameEnd = p;
        ++p;
        while (*p == ' ' || *p == '\t') ++p;
        v = p;
        while (*p && *p != ';') ++p;
        ve = p;
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' ||
                          ve[-1] == '\r' || ve[-1] == '\n'))
            --ve;
        n = (size_t)(ve - v);
        if (n >= sizeof(valBuf)) n = sizeof(valBuf) - 1; /* 超长截断。 */
        XMemcpy(valBuf, v, n);
        valBuf[n] = '\0';
        if (xtd_cssNameIs(nameBegin, nameEnd, "margin")) {
            xtd_cssBoxShorthandApply(blk, true, valBuf);
            hit = true;
        } else if (xtd_cssNameIs(nameBegin, nameEnd, "padding")) {
            xtd_cssBoxShorthandApply(blk, false, valBuf);
            hit = true;
        } else {
            for (side = 0; side < 4; ++side) {
                if (xtd_cssNameIs(nameBegin, nameEnd, marginNames[side])) {
                    if (xtd_cssBoxLength(valBuf, &d))
                        xtd_cssBoxSideSet(blk, true, side, d);
                    hit = true;
                    break;
                }
                if (xtd_cssNameIs(nameBegin, nameEnd, paddingNames[side])) {
                    if (xtd_cssBoxLength(valBuf, &d))
                        xtd_cssBoxSideSet(blk, false, side, d);
                    hit = true;
                    break;
                }
            }
        }
        if (hit) continue;
        if (!xtd_cssNameIs(nameBegin, nameEnd, "line-height")) continue;
        if (xtd_cssUnitValue(valBuf, "px", &d)) {
            blk->lineHeightType = (uint8_t)XTDLineHeightType_FixedPx;
            blk->lineHeightValue = d;
        } else if (xtd_cssUnitValue(valBuf, "%", &d)) {
            blk->lineHeightType = (uint8_t)XTDLineHeightType_Proportional;
            blk->lineHeightValue = d;
        } else {
            const char* s = valBuf;
            const char* e;
            while (*s == ' ' || *s == '\t') ++s;
            e = s + XStrlen(s);
            while (e > s && (e[-1] == ' ' || e[-1] == '\t')) --e;
            /* 无单位纯数 ⇒ 比例档 ×100（qtexthtmlparser.cpp:1296-1301）；
             * `normal`/非法值不改（Qt SingleHeight 同效）。 */
            if (xtd_cssNumber(s, e, &d) && d > 0.0) {
                blk->lineHeightType = (uint8_t)XTDLineHeightType_Proportional;
                blk->lineHeightValue = d * 100.0;
            }
        }
    }
}

/** @brief 样式表级联的盒面落块（命中规则按权重升序逐条喂底层 helper ⇒
 *         高权重规则后应用、同属性覆盖低者——xtd_cssApplyAlign 同款
 *         迭代口径）。定义在 xtd_cssPickMatched 之后（见该函数下方）。 */

/** @brief 只应用**可继承**的字符级声明（祖先继承路径）。
 *  @details QCss `isInheritable`（qcssparser.cpp:365-388）的可继承集里本层
 *           承载的：font-size / font-family（另一入口）/ font-weight /
 *           font-style / text-align（块对齐另走）；
 *           **color/background-color/text-decoration 不可继承** —— Qt 的
 *           正文颜色继承来自解析器 charFormat 的父子传递，不是 CSS 继承。
 *           `white-space` / `list-style-type` 通过出参交给调用方落块/空白
 *           状态。 */
static void xtd_applyCssInheritableDeclarations(XTDCharFormat* fmt,
                                                const char* style,
                                                int* whiteSpaceOut,
                                                int* listStyleOut)
{
    char buf[128];
    int v;
    if (!style) return;
    if (fmt && xtd_styleValue(style, "font-size", buf, sizeof(buf))) {
        int pt;
        if (xtd_cssFontSize(buf, &pt)) fmt->fontPointSize = (uint16_t)pt;
    }
    if (fmt && xtd_styleValue(style, "font-weight", buf, sizeof(buf))) {
        if (xtd_ieqStr(buf, "bold") || xtd_ieqStr(buf, "bolder") ||
            xtd_ieqStr(buf, "700") || xtd_ieqStr(buf, "800") ||
            xtd_ieqStr(buf, "900"))
            fmt->bold = true;
        else if (xtd_ieqStr(buf, "normal") || xtd_ieqStr(buf, "400"))
            fmt->bold = false;
    }
    if (fmt && xtd_styleValue(style, "font-style", buf, sizeof(buf))) {
        if (xtd_ieqStr(buf, "italic") || xtd_ieqStr(buf, "oblique"))
            fmt->italic = true;
        else if (xtd_ieqStr(buf, "normal"))
            fmt->italic = false;
    }
    /* [SP-05 2026-12-05] 字距/词距是 QCss 可继承属性（isInheritable：
     * LetterSpacing/WordSpacing，qcssparser.cpp:380-383）⇒ 祖先规则命中
     * 时同样下传到后代（`div{letter-spacing:2px}` 对 `<div><p>x</p>` 生效，
     * 与 Qt declarationsForNode 的继承收集同口径）。 */
    if (fmt && xtd_styleValue(style, "letter-spacing", buf, sizeof(buf)))
        xtd_cssLetterSpacing(buf, fmt);
    if (fmt && xtd_styleValue(style, "word-spacing", buf, sizeof(buf)))
        xtd_cssWordSpacing(buf, fmt);
    /* [SP-05b 2026-12-06] text-transform/font-variant 是 QCss 可继承属性
       （isInheritable，qcssparser.cpp:379-381）；font-stretch 随 X 扩展一并
       下传，祖先规则命中时传到后代。 */
    if (fmt && xtd_styleValue(style, "text-transform", buf, sizeof(buf)))
        xtd_cssCapitalization(buf, fmt, false);
    if (fmt && xtd_styleValue(style, "font-variant", buf, sizeof(buf)))
        xtd_cssCapitalization(buf, fmt, true);
    if (fmt && xtd_styleValue(style, "font-stretch", buf, sizeof(buf)))
        xtd_cssFontStretch(buf, fmt);
    if (whiteSpaceOut && xtd_cssWhiteSpaceValue(style, &v))
        *whiteSpaceOut = v;
    if (listStyleOut && xtd_cssListStyleValue(style, &v))
        *listStyleOut = v;
}

/** @brief 可继承路径的 font-family（别名防双释放口径同 xtd_applyCssFontFamily）。 */
static void xtd_applyCssInheritableFontFamily(XTDCharFormat* fmt,
                                              const XTDCharFormat* stack,
                                              int depth, const char* style)
{
    char buf[128];
    if (!fmt || !style) return;
    if (!xtd_styleValue(style, "font-family", buf, sizeof(buf))) return;
    xtd_setFontFamilyName(fmt, stack, depth, buf);
}

/* ===== [B9B 2026-12-10] `font` 简写（拆 style/weight/size/family 四键） =====
 * [宏前置] XTD_CSS_DECL_MAX 在此提前定义（本段是该宏最早的使用者——
 * xtd_applyCssFontShorthand 的前/后段缓冲；下方「缺省样式表规则数上限」
 * 块的其余宏仍留在原位）。
 * Qt 口径（本机 Qt 6.8.3 源码取证）：
 * - 解析：qcssparser.cpp:1295-1319 parseShorthandFontProperty——先
 *   **重置** style=StyleNormal/weight=Normal/sizeAdjust=-255（原文
 *   `font->setStyle(QFont::StyleNormal); font->setWeight(QFont::Normal);
 *   *fontSizeAdjustment = -255;`），再按序吃前导 font-style
 *   （normal/italic/oblique，setFontStyleFromValue :1168-1180）与
 *   font-weight（normal/bold + 数值 0..1001，setFontWeightFromValue
 *   :1194-1208）——两类可任意次序混排、各可多次；然后**一个**
 *   font-size（px/pt 长度或 small..xx-large 关键字，:1131-1166）；剩余
 *   全部值给 font-family（setFontFamilyFromValues :1216-1245，逗号
 *   分列表）。消费点 extractFont :1364 `case Font:`。
 * - 可继承：`Font` 在 QCss isInheritable 集（qcssparser.cpp:368-369）。
 * - 简写值里的 `/行距` 分量：parseShorthandFontProperty 没有任何行距
 *   消费代码 ⇒ 该分量在 Qt 端同样不落任何字段，丢弃 = 同款。
 * 本层实现（复用既有单属性路径，不重写解析器）：
 * - 风格/字重/字号三键合成 `font-style:…;font-weight:…;font-size:…`
 *   串喂 xtd_applyCssDeclarations（与单属性完全同一路径与钳制口径，
 *   含 px→pt 折算 (n*3+2)/4 与字号关键字不支持的有界差异）；
 * - 字族经 xtd_cssFontFamily 归一（去引号/逗号取首族）后走
 *   xtd_setFontFamilyName（别名防双释放，同单属性家族路径）；
 * - **源序语义**：简写声明在 style 串里前后的其它声明按源序生效
 *   （前段全量应用 → 简写（含重置）→ 后段全量应用）——与 Qt
 *   extractFont 按声明源序逐条 apply（qcssparser.cpp:1349-1372 的
 *   for 循环）一致。前/后段复用全量入口 ⇒ 同一串会被应用两次，
 *   全部是**绝对赋值** ⇒ 幂等无害。 */

/** @brief 单条规则声明块应用缓冲（超出截到最后一个 ';' 边界）。
 *  [B9B 2026-12-10] 提前定义（上方 `font` 简写段是最早使用者）。 */
#define XTD_CSS_DECL_MAX  512

/** @brief 在 style 串里定位名为 `font` 的声明（源序位置 + 值区间）。
 *  @return true=找到；各出参指向 style 串内部（declStart=声明名起、
 *          declEnd=值尾分号或串尾之后、valStart/valEnd=值去首尾空白）。 */
static bool xtd_cssFindFontDecl(const char* style, const char** declStart,
                                const char** declEnd, const char** valStart,
                                const char** valEnd)
{
    const char* p = style;
    if (!style) return false;
    while (*p) {
        const char* nameBegin;
        const char* q;
        const char* v;
        const char* e;
        while (*p == ' ' || *p == '\t' || *p == ';') ++p;
        if (!*p) break;
        nameBegin = p;
        q = p;
        while (*q && *q != ':') ++q;
        if (*q != ':') break;
        /* 名比较大小写不敏感、精确等于 "font"（不含 font-xxx）。 */
        {
            const char* nb = nameBegin;
            const char* ne = q;
            size_t n = (size_t)(ne - nb);
            bool match = (n == 4);
            size_t i;
            for (i = 0; match && i < n; ++i) {
                char c = nb[i];
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                if (c != "font"[i]) match = false;
            }
            if (!match) {
                p = q + 1;
                while (*p && *p != ';') ++p;
                continue;
            }
        }
        v = q + 1;
        while (*v == ' ' || *v == '\t') ++v;
        e = v;
        while (*e && *e != ';') ++e;
        while (e > v && (e[-1] == ' ' || e[-1] == '\t')) --e;
        if (e == v) return false;
        if (declStart) *declStart = nameBegin;
        if (declEnd) *declEnd = (*e == ';') ? e + 1 : e;
        if (valStart) *valStart = v;
        if (valEnd) *valEnd = e;
        return true;
    }
    return false;
}

/** @brief `font` 简写核心：对一个**纯值**（`italic bold 12px "Arial"`）
 *         按口径拆四键落到 fmt。返回是否落了任何键。
 *  @param valEnd 值的终点（**不含**）：指向本声明值尾的 `';'` 或串尾
 *         NUL。**[返修-B9B 2026-12-10] 新增**——此前只收 valStart，
 *         字族分支按 XStrlen 扫到串尾，把 `';'` 与其后的其它声明并进
 *         字族名。Qt 口径：简写只作用于**本声明**的值列表——声明按
 *         `';'` 切分（parseRuleset 的 `} while (test(SEMICOLON));`，
 *         qcssparser.cpp:2599-2622）⇒ 值列表不含 `';'`；字族只吃
 *         parseShorthandFontProperty（qcssparser.cpp:1295，入参即
 *         `const QList<QCss::Value> &values`＝单声明值列表）剩余的
 *         Value（setFontFamilyFromValues(values, font, i)，
 *         qcssparser.cpp:1316）。 */
static bool xtd_cssFontShorthandCore(XTDCharFormat* fmt,
                                     const XTDCharFormat* stack, int depth,
                                     const char* val, const char* valEnd)
{
    char synth[160];
    int sn = 0;
    const char* p = val;
    bool skipNumber = false; /* 独立 `/` 后的行距数字：丢弃（无消费方）。 */
    if (!fmt || !val || !*val) return false;
    if (!valEnd || valEnd < val) valEnd = val + XStrlen(val);
    /* Qt 重置口径：出现 font 简写即清 style/weight（qcssparser.cpp:
     * 1297-1299），未带分量 = 显式 Normal。 */
    fmt->italic = false;
    fmt->bold = false;
    synth[0] = '\0';
    for (;;) {
        const char* s;
        const char* e;
        char tok[64];
        size_t n;
        /* 扫描一律以 valEnd 为界（值内没有 ';'，越界即吞后续声明）。 */
        while (p < valEnd &&
               (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
            ++p;
        if (p >= valEnd) break;
        s = p;
        while (p < valEnd && *p != ' ' && *p != '\t' &&
               *p != '\r' && *p != '\n')
            ++p;
        e = p;
        n = (size_t)(e - s);
        if (n >= sizeof(tok)) {
            /* 超长 token 只可能是字族（含引号/逗号的长串）：字族从此起。 */
            p = s;
            break;
        }
        XMemcpy(tok, s, n);
        tok[n] = '\0';
        if (tok[0] == '/') {
            /* `/行距` 独立成 token：本 token 丢弃，紧随的行距数字丢弃。 */
            skipNumber = true;
            continue;
        }
        if (skipNumber) {
            /* 行距数字 token：丢弃（Qt parseShorthandFontProperty 无行距
             * 消费方）；非数字则按字族处理并清标记。 */
            const char* t = tok;
            bool isNum = (*t >= '0' && *t <= '9');
            if (isNum) continue;
            skipNumber = false;
            p = s;
            break;
        }
        if (xtd_ieqStr(tok, "italic") || xtd_ieqStr(tok, "oblique") ||
            xtd_ieqStr(tok, "normal")) {
            /* font-style 分量（normal 与字重 normal 同形——两者都先按
             * style 吃，Qt 的短路序 setFontStyleFromValue || setWeight
             * 同款）。 */
            if (sn < (int)sizeof(synth) - 40)
                sn += XSnprintf(synth + sn, sizeof(synth) - (size_t)sn,
                                "font-style:%s;", tok);
            continue;
        }
        {
            /* font-weight 分量：关键字或**纯数字**（Qt 要求 Value::Number
             * ——setFontWeightFromValue qcssparser.cpp:1194-1208；带单位
             * 的 "12px" 是 Length，归字号分支）。数值走既有单属性口径：
             * 400/normal 清粗、700/800/900/bolder 置粗，其余数值不改
             * （有界差异随单属性路径继承；Qt 端任意数值落绝对字重）。 */
            const char* t = tok;
            bool pureNum = (*t != '\0');
            while (pureNum && *t) {
                if (*t < '0' || *t > '9') pureNum = false;
                else ++t;
            }
            if (xtd_ieqStr(tok, "bold") || xtd_ieqStr(tok, "bolder") ||
                xtd_ieqStr(tok, "lighter") || pureNum) {
                if (sn < (int)sizeof(synth) - 40)
                    sn += XSnprintf(synth + sn, sizeof(synth) - (size_t)sn,
                                    "font-weight:%s;", tok);
                continue;
            }
        }
        {
            /* font-size 尝试：可带 `/行距` 后缀（分量丢弃）。 */
            char sizeTok[64];
            const char* slash = strchr(tok, '/');
            int pt = 0;
            if (slash) {
                size_t sn2 = (size_t)(slash - tok);
                if (sn2 == 0 || sn2 >= sizeof(sizeTok)) {
                    /* 空尺寸或超长：按字族处理。 */
                } else {
                    XMemcpy(sizeTok, tok, sn2);
                    sizeTok[sn2] = '\0';
                    if (xtd_cssFontSize(sizeTok, &pt)) {
                        if (sn < (int)sizeof(synth) - 40)
                            sn += XSnprintf(synth + sn,
                                            sizeof(synth) - (size_t)sn,
                                            "font-size:%s;", sizeTok);
                        continue; /* 行距分量随 '/' 丢弃。 */
                    }
                }
            } else if (xtd_cssFontSize(tok, &pt)) {
                if (sn < (int)sizeof(synth) - 40)
                    sn += XSnprintf(synth + sn, sizeof(synth) - (size_t)sn,
                                    "font-size:%s;", tok);
                continue;
            }
        }
        /* 其余 ⇒ 字族从此处起（含引号/逗号列表原样交归一）。 */
        p = s;
        break;
    }
    if (sn > 0) xtd_applyCssDeclarations(fmt, NULL, synth);
    if (p < valEnd) {
        /* 字族归一（去引号/逗号取首族，同单属性路径 xtd_cssFontFamily）
         * 后走别名安全替换。[返修-B9B 2026-12-10] 长度按 valEnd 截断：
         * 简写的值止于本声明的 ';'（Qt parseRuleset 按 ';' 切声明、
         * 值列表不含 ';'，qcssparser.cpp:2599-2622），';' 及其后的
         * 其它声明不属于字族——此前 XStrlen 扫到串尾，把
         * `; color:…` 整段并进字族名。 */
        char famBuf[128];
        const char* famSrc = p;
        size_t fn = (size_t)(valEnd - p);
        XString* fam;
        const char* u;
        while (fn > 0 && (famSrc[fn - 1] == ' ' || famSrc[fn - 1] == '\t' ||
                          famSrc[fn - 1] == '\r' || famSrc[fn - 1] == '\n'))
            --fn;
        if (fn == 0) return sn > 0;
        if (fn >= sizeof(famBuf)) fn = sizeof(famBuf) - 1;
        XMemcpy(famBuf, famSrc, fn);
        famBuf[fn] = '\0';
        fam = xtd_cssFontFamily(famBuf);
        if (!fam) return sn > 0;
        u = XString_toUtf8(fam);
        if (u && u[0]) xtd_setFontFamilyName(fmt, stack, depth, u);
        XClassDelete(fam);
        return true;
    }
    return sn > 0;
}

/** @brief `font` 简写全量入口：style 串按源序「前段 → font 简写 → 后段」
 *         应用（前/后段复用全量单属性入口，绝对赋值幂等）。 */
static void xtd_applyCssFontShorthand(XTDCharFormat* fmt,
                                      const XTDCharFormat* stack, int depth,
                                      const char* style)
{
    const char* declStart;
    const char* declEnd;
    const char* valStart;
    const char* valEnd;
    char part[XTD_CSS_DECL_MAX];
    size_t n;
    if (!fmt || !style) return;
    if (!xtd_cssFindFontDecl(style, &declStart, &declEnd, &valStart, &valEnd))
        return;
    /* 前段（font 声明之前的声明先生效）。 */
    n = (size_t)(declStart - style);
    if (n > 0 && n < sizeof(part)) {
        XMemcpy(part, style, n);
        part[n] = '\0';
        xtd_applyCssDeclarations(fmt, NULL, part);
        xtd_applyCssFontFamily(fmt, stack, depth, part);
    }
    xtd_cssFontShorthandCore(fmt, stack, depth, valStart, valEnd);
    /* 后段（font 声明之后的声明覆盖简写——源序语义）。 */
    n = (size_t)(XStrlen(style) - (size_t)(declEnd - style));
    if (n > 0 && n < sizeof(part)) {
        XMemcpy(part, declEnd, n);
        part[n] = '\0';
        xtd_applyCssDeclarations(fmt, NULL, part);
        xtd_applyCssFontFamily(fmt, stack, depth, part);
    }
}

/* ==================== [T2 2026-11-24] defaultStyleSheet 导入期应用 ==========
 * Qt 6.8 口径（qtextdocument.cpp:952-983 + qtexthtmlparser.cpp）：
 * `QTextDocument::setDefaultStyleSheet(sheet)` 不只存值——它把 sheet 解析成
 * **origin = UserAgent 的样式表**（d->parsedDefaultStyleSheet，
 * QCss::Parser）；HTML 导入时 `QTextHtmlParser::declarationsForNode`
 * （qtexthtmlparser.cpp:2223-2252）把它作为**第 0 个样式表**交给
 * QCss::StyleSelector 逐节点做选择器匹配，且**先于** HTML 呈现属性与
 * 内联 `style` 应用（:676 applyCssDeclarations → :678 applyAttributes）
 * ⇒ 级联优先级：内联 style > HTML 属性 > 缺省样式表。Qt 文档明言
 * 「改变样式表不影响既有内容」⇒ 只在导入期生效（setHtml/appendHtml），
 * 本实现同口径：每次解析入口取一次、按元素匹配一次。
 *
 * **现行能力**（手写 CSS 扫描器，覆盖 Qt 非原生路径的常用面）：
 * - 选择器：tag/`*`/`.class`/`#id` 可组合与逗号列表；**后代（空格）/子
 *   （`>`）组合器**按上下文栈匹配；**兄弟 `+`（紧邻前一个元素兄弟）/
 *   `~`（任意前序元素兄弟）**按每层已开子元素列表匹配（SP-05 2026-12-05；
 *   顶层元素无父节点 ⇒ 不匹配，与 Qt previousSiblingNode 同；每层保留
 *   最近 8 个兄弟 ⇒ `~` 有界子集）；**属性选择器 `[attr]`（存在性）/
 *   `[attr=val]`（值相等、大小写敏感）**按元素属性对表匹配（B9B
 *   2026-12-10 通用化——Qt 查节点全量属性表 qtexthtmlparser.cpp:
 *   1957-1962；本层定长 4 对、超出丢弃，名比较大小写不敏感为微小
 *   超集）；**`:link`**（`<a>` 且带 href；Qt hasHref 判非空值，
 *   qtexthtmlparser.cpp:1033-1037）；其余伪类/伪元素**不做**——
 *   本机 Qt 6.8.3 源码取证：`first-child`/`nth-child`/`last-child`/
 *   `only-child` 在 qcssparser.cpp / qtexthtmlparser.cpp /
 *   qcssparser_p.h 三文件 grep **零命中**，伪类表
 *   （qcssparser.cpp:261-307）只含 widget 状态类 ⇒ Qt 的 qtext CSS
 *   解析器不支持结构性伪类，X 不做才是对齐（B9B 2026-12-10 取证）。
 * - 声明：复用 xtd_applyCssDeclarations 属性集合（color /
 *   background-color / font-size / font-family / font-weight /
 *   font-style / text-decoration（underline/overline/line-through 可
 *   组合）/ text-align / white-space / list-style-type / letter-spacing /
 *   word-spacing / text-transform / font-variant / font-stretch，共 15 个
 *   （SP-05b 2026-12-06 补后三个；font-stretch 是 X 扩展，Qt CSS 无此
 *   属性）；逐条叠加 + **逐命中分句特异性**
 *   排序（id > class/属性/伪类 > tag，同分后者胜）。`capitalize`（大小写
 *   值）在 Qt CSS 无对应关键字故不解析；`font-stretch` 绘制端无字体选面
 *   消费（X 无 QTextEngine），仅属性往返可验证，见 leftover。
 *   [B9/SP-04 2026-12-08] 块级盒面补 **margin / padding / line-height**
 *   三项（xtd_applyCssBoxDeclarations：块级标签 p/div/h1-h6/td/th 与
 *   样式表级联同路落 XTDBlock；Qt 落 QTextBlockFormat 的 Block*Margin /
 *   LineHeight 属性，qcssparser.cpp:528-557 + qtexthtmlparser.cpp:
 *   1284-1311）；布局/绘制端不消费（行距与段距的布局实现属布局 lane，
 *   本层只落可查模型值，leftover 登记）。
 *   [B9B 2026-12-10] 补 **`font` 简写**（拆 style/weight/size/family
 *   四键、按源序生效，Qt parseShorthandFontProperty
 *   qcssparser.cpp:1295-1319；`/行距` 分量两端都无消费方 ⇒ 丢弃）。
 *   [返修-B9B 2026-12-10] 简写只作用于**本声明的值区间**（止于 ';'
 *   ——Qt parseRuleset 按 `test(SEMICOLON)` 逐声明切分、值列表不含
 *   ';'，qcssparser.cpp:2599-2622；字族只吃单声明值列表的剩余
 *   Value，setFontFamilyFromValues qcssparser.cpp:1316）⇒ `font`
 *   非末声明时字族不吞 `;` 之后的其它声明（锁：fontShorthandFamily
 *   StopsAtSemicolon）。
 * - **border 面（B9B 2026-12-10 部分落地）**：`border` 简写与
 *   `border-width` 长手的**宽度分量**落**表格**边框槽（Qt 只把
 *   border 落 frame/table 级 tableBorder/borderBrush/borderStyle
 *   与 td/th 的 tableCellBorder*，qtexthtmlparser.cpp:1232-1243/
 *   1195-1199；本层表格只有整数宽度槽 ⇒ 色/线型与 td/th 单元格
 *   边框无承载，登记渲染层缺口）；字符/块级无边框槽 ⇒ 普通
 *   p/span/div 的 border 两端都不渲染（Qt rich text 同）。逐边
 *   简写（border-top 等）Qt 的 applyCssDeclarations 亦不消费
 *   （switch 无逐边 case）⇒ 两端一致不落。
 *   [返修-B9B 2026-12-10] 宽度提取**逐声明扫描**：Qt 对规则内每条
 *   声明都 apply（applyCssDeclarations 的
 *   `for (int i = 0; i < declarations.size(); ++i)`，
 *   qtexthtmlparser.cpp:1207）⇒ 多声明规则的 border/border-width
 *   同样生效、同块多条按源序后者胜（锁：borderWidthFromNonFirst
 *   Declaration）。
 * - **只登记不改**（2026-12-08 台账 SP-04 复核 + 2026-12-10 B9B
 *   复核收敛）：border 色/线型与单元格边框（无格式槽，渲染层
 *   缺口）、`:link` 之外的伪类/伪元素（**已证 Qt 亦不支持结构性
 *   伪类**，见选择器条）。
 * - `@media` 按文档 `CssMedia` 过滤（整串、大小写不敏感；非 @media
 *   恒生效、未设 CssMedia 则不匹配，qcssparser.cpp:2234）。嵌套 @media
 *   取**最内层**媒体名、深度钳 XTD_CSS_MEDIA_MAX_DEPTH（超限整块跳过
 *   并打日志；「多层媒体同时成立」成本高，只登记——XtdCssEnv 注）。
 *   [B9B 2026-12-10 取证] 本机 Qt 6.8.3 的 @media 是**顶层扁平列表**：
 *   parseStyleSheet 把 MediaRule append 进 `styleSheet->mediaRules`
 *   （qcssparser.cpp:2423-2425），匹配侧扁平遍历（:2233-2236）；
 *   parseMedia（:2487-2503）块内只 `testRuleset()` 收 StyleRule——
 *   媒体块内再遇 @media 会使 `next(RBRACE)` 失败 ⇒ 整张样式表解析
 *   失败。**无嵌套结构** ⇒ 本层「嵌套取最内层媒体名」是有界超集，
 *   扁平语义与 Qt 同款，不再改。
 * - 内联元素字符级声明经内联栈成域；块级/未知标签不回收（既有
 *   有界差异）；块级 text-align 逐块生效。
 * ========================================================================= */

/** @brief 缺省样式表规则数上限（超出的规则丢弃；典型用法远小于此）。
 *  [B9/SP-04 2026-12-08] 32→128（倍增；来源表随之改堆分配，命中位图随之
 *  加宽为每来源 XTD_CSS_RULE_WORDS 个 uint32_t——见 XtdCssEnv/
 *  XtdCssMatched 注）。
 *  [返修-B9 2026-12-09 复核实锅] 上限提到 128 后**命中位图仍是每来源
 *  1 个 uint32_t**，`1u << i`（i 最大 127）在 C 里移位数 ≥ 位宽是 UB
 *  （x86/ARM64 按 i%32 回卷）⇒ 规则 32..127 与 0..31 共用同一批位、
 *  级联张冠李戴（探针：idx32 的 `b{color:red}` 让 idx0 的 `.zzz` 背景
 *  在 `<p>` 上生效）。故位图按 32 位字分槽：位下标 = i/32、字内位 =
 *  i%32（XTD_CSS_RULE_WORDS）。 */
#define XTD_CSS_MAX_RULES 128
/** @brief [返修-B9 2026-12-09] 命中位图每条来源的 32 位字数
 *         （128 条规则 ⇒ 4 字；规则下标 i 的位在 [i/32] 的第 i%32 位）。 */
#define XTD_CSS_RULE_WORDS ((XTD_CSS_MAX_RULES + 31) / 32)
/* [B9B 2026-12-10] XTD_CSS_DECL_MAX 已提前到上方 `font` 简写段前
 * （该段是最早使用者；值不变仍为 512）。 */
/** @brief 级联来源数上限（1 个缺省样式表 + 最多 31 个 `<style>` 块）。
 *  @details Qt 的 inlineStyleSheets 无上限；本层按定长有界（超出的
 *           `<style>` 块整块不参与级联，解析收尾记一次日志）。
 *           [B9/SP-04 2026-12-08] 8→32（倍增）；来源表随之改堆分配
 *           （XtdCssEnv 注）。 */
#define XTD_CSS_MAX_SOURCES 32
/** @brief [B9/SP-04 2026-12-08] `@media` 嵌套深度上限（登记项）。
 *  @details Qt QCss 的 @media 是**顶层扁平列表**（mediaRules append，
 *           qcssparser.cpp:2423-2425；parseMedia :2487-2503 块内只收
 *           ruleset，块内再遇 @media ⇒ next(RBRACE) 失败 ⇒ 整表解析
 *           失败——B9B 2026-12-10 取证，**无嵌套递归**）。本层「嵌套
 *           @media 取**最内层**媒体名」是有界超集，递归深度钳在本上限
 *           （超过整块跳过并打日志，防畸形嵌套把递归栈打穿）。成本高的
 *           「多层媒体同时成立」语义不做——按登记处理（台账 SP-04
 *           leftover）。 */
#define XTD_CSS_MEDIA_MAX_DEPTH 4
/** @brief 级联来源（对标 QCss::StyleSheetOrigin，数值逐值一致：
 *         UserAgent=1 / Author=3 / Inline=4；qcssparser_p.h:610-616）。
 *         来源**先于**特异性比较——Qt matchRule 的权重
 *         `origin*0x100000 + specificity*0x100 + order`
 *         （qcssparser.cpp:2177-2179）⇒ author 的 `p{}` 压过缺省样式表的
 *         `#id{}`（本机 Qt 6.8.0 探针 probe12 实测）。 */
#define XTD_CSS_ORIGIN_USER_AGENT 1
#define XTD_CSS_ORIGIN_AUTHOR     3

/** @brief 一条 CSS 规则（选择器 + 声明块 + `@media` 媒体名；均为**指向
 *         样式表串**的区间）。 */
typedef struct XtdCssRule
{
    const char* m_sel;      /**< 选择器原文起（逗号列表）。 */
    const char* m_selEnd;   /**< 选择器原文止（'{' 前）。 */
    const char* m_decl;     /**< 声明块原文起（'{' 后）。 */
    const char* m_declEnd;  /**< 声明块原文止（对应 '}' 前）。 */
    const char* m_media;    /**< `@media` 媒体名列表原文起（NULL=无条件）。 */
    const char* m_mediaEnd; /**< 媒体名列表原文止。 */
} XtdCssRule;

/** @brief 解析后的缺省样式表（定长规则表；全部指向样式表串，无分配）。 */
typedef struct XtdCssSheet
{
    XtdCssRule m_rules[XTD_CSS_MAX_RULES]; /**< 规则表。 */
    int m_count;                            /**< 已收规则数。 */
    int m_origin; /**< XTD_CSS_ORIGIN_*（缺省样式表=UserAgent；
                       `<style>` 块=Author，qtexthtmlparser.cpp:636）。 */
} XtdCssSheet;

/** @brief 级联来源集（缺省样式表在前 + 已扫到的 `<style>` 块）。
 *  @details Qt 的 `declarationsForNode` 把 [defaultStyleSheet(UA),
 *           external…, inlineStyleSheets(Author)] 一次交给 QCss 选择器
 *           （qtexthtmlparser.cpp:2228-2241）。本层同构：规则按来源集中在
 *           多张 sheet 里，匹配期逐来源叠加。**`<style>` 块是作者样式表，
 *           只对其后出现的节点生效**（Qt 在解析到 `</style>` 时才
 *           `inlineStyleSheets.append`，:632-639；本机 Qt 6.8.0 探针
 *           probe13 实测 `<p>x</p><style>p{color:red}</style><p>y</p>`
 *           ⇒ x 黑、y 红）⇒ 本层也按「解析位置已收集到的来源」参与匹配。
 *           [B9/SP-04 2026-12-08] 来源表改**堆数组**（XTD_CSS_MAX_SOURCES
 *           8→32 后 32×128 规则 × 48B ≈ 196KB，不能压在解析函数栈帧上）；
 *           分配失败 ⇒ m_count 恒 0 = 整场级联关闭（正文不受影响），由
 *           xtd_cssEnvRelease 统一释放。 */
typedef struct XtdCssEnv
{
    XtdCssSheet* m_sheets; /**< 来源表（堆数组，容量=XTD_CSS_MAX_SOURCES）。 */
    int m_count;           /**< 已用来源数。 */
} XtdCssEnv;

/** @brief 释放级联来源表（解析收尾/早期退出共用；指针置空防双释放）。 */
static void xtd_cssEnvRelease(XtdCssEnv* env)
{
    if (!env || !env->m_sheets) return;
    XFree_System(env->m_sheets);
    env->m_sheets = NULL;
    env->m_count = 0;
}

/** @brief 兄弟组合器（`+`/`~`）的已开元素兄弟记录（tag/class/id/href）。
 *  @details Qt `QTextHtmlStyleSelector::previousSiblingNode`
 *           （qtexthtmlparser.cpp:1992-2006）沿父节点 children 列表（**仅
 *           元素节点**，文本不进 children）取前一个元素兄弟；QCss 的
 *           `MatchNextSelectorIfDirectAdjecent/IfIndirectAdjecent`
 *           逐兄弟回退匹配（qcssparser.cpp:2078-2105）。
 *           本层每层保留**最近 8 个**已开元素兄弟（超过丢最老 ⇒ `~` 的
 *           有界子集；`+` 只看最近一个，恒精确）。 */
#define XTD_CSS_SIB_MAX 8

/* ---- [B9B 2026-12-10] 通用属性选择器 `[attr]`/`[attr=val]` ----
 * Qt 口径（本机 Qt 6.8.3 源码取证）：
 * - 解析：qcssparser.cpp:2707-2737 parseAttrib——`[name]`（无值判存在）、
 *   `[name=val]`（MatchEqual）等六判据；rich text 消费侧
 *   QTextHtmlStyleSelector::attributeValue（qtexthtmlparser.cpp:1957-1962）
 *   直接查**节点属性表**（parseAttributes :1654-1677 填的 name→value
 *   名值对，任意属性不止 href）。
 * - 属性表口径：parseAttributes :1660 裸属性取值 `"1"`、:1673 空值
 *   `continue`（不入表 ⇒ `[attr=""]` 不命中）、:1661 名字 toLower()；
 *   值比较大小写**敏感**（qcssparser.cpp:2121-2124 MatchEqual
 *   `attrValue != a.value`）。
 * 本层承载：解析期把开标签属性收进**定长名值对表**（超出的属性丢弃，
 * 有界子集），匹配期按名查表。名字沿用本层 HTML 侧小写化、比较大小写
 * 不敏感（`[HREF]` 也命中——Qt findAttribute 是大小写敏感 indexOf
 * 对小写键 ⇒ 本层是微小超集，登记）；值比较大小写敏感。 */
#define XTD_CSS_ATTR_MAX 4 /**< 每元素承载的属性对上限（超出丢弃）。 */
typedef struct XtdCssAttr
{
    char m_name[16]; /**< 属性名（小写）。 */
    char m_val[48];  /**< 属性值（裸属性 = "1"，Qt parseAttributes 同款）。 */
} XtdCssAttr;

typedef struct XtdCssSib
{
    char m_tag[16];    /**< 标签名（小写）。 */
    char m_cls[128];   /**< class 属性值（空白分隔多值）。 */
    char m_id[64];     /**< id 属性值。 */
    uint8_t m_hasHref; /**< 是否带 href（`[href]`/`:link` 判据）。 */
    /* [B9B 2026-12-10] 属性对表（`[attr]`/`[attr=val]` 对兄弟记录同样
     * 生效——`p[title] + p` 的左段按兄弟记录匹配）。 */
    XtdCssAttr m_attrs[XTD_CSS_ATTR_MAX]; /**< 名值对（≤4）。 */
    uint8_t m_attrCount;                  /**< 有效属性对数。 */
} XtdCssSib;

/**
 * @brief 元素上下文栈项（选择器祖先链 + 继承/作用域用）。
 *  @details 字段是**定长副本**（超长截断——有界子集）：样式表匹配在解析
 *           期按本栈做后代/子/兄弟组合器与祖先继承（Qt 的
 *           `QTextHtmlParser::declarationsForNode` 沿 `parent` 链收集可继承
 *           声明，qtexthtmlparser.cpp:2223-2252）。
 *           `m_saved/m_savedFamily` 是**元素开标签时的字符格式快照**：闭合
 *           时恢复，使块级元素的字符级声明**成域**（Qt 的节点 charFormat
 *           也是按节点作用域生效——兄弟元素不会继承上一个 div 的颜色）。
 *           旧实现让块级声明永久留在 `cur` 上（登记为「块级不回收」的
 *           有界差异）；2026-11-29 后代组合器落地时该差异会直接让
 *           `div p{color}` 泄漏到 div 外的 `<p>`，故一并收掉。
 *           `m_prev` 是**本元素开标签前**父元素已开子元素列表的快照
 *           （`+`/`~` 匹配用；顶层元素无父节点 ⇒ 恒 0，与 Qt
 *           previousSiblingNode 在 parent==0 时返回空节点一致）；
 *           `m_kids` 是本元素已开子元素列表（为后续子元素提供 m_prev）。 */
typedef struct XtdCssCtx
{
    char m_tag[16];    /**< 标签名（小写；空=合成根节点）。 */
    char m_cls[128];   /**< class 属性值（原样，空白分隔多值）。 */
    char m_id[64];     /**< id 属性值。 */
    uint8_t m_hasHref; /**< 是否带 href（`a:link` / `a[href]` 判据：
                            Qt 对 `<a href>` 传 extraPseudo="link"，
                            qtexthtmlparser.cpp:2240-2245）。 */
    /* [B9B 2026-12-10] 通用属性对表（`[attr]`/`[attr=val]` 判据）。
     * Qt 的 QTextHtmlStyleSelector::attributeValue 查节点属性表全量
     * （qtexthtmlparser.cpp:1957-1962）；本层定长有界（4 对，超出
     * 丢弃——有界子集，登记）。 */
    XtdCssAttr m_attrs[XTD_CSS_ATTR_MAX]; /**< 名值对（≤4）。 */
    uint8_t m_attrCount;                  /**< 有效属性对数。 */
    int8_t m_whiteSpace; /**< 本元素声明的 white-space（-1=未声明；
                              0=normal 1=pre、2=nowrap——继承口径见
                              xtd_cssCtxWhiteSpace）。 */
    XTDCharFormat m_saved; /**< 开标签时的字符格式（**仅标量**；两个指针
                                字段在保存时置 NULL，字族走 m_savedFamily）。 */
    XString* m_savedFamily; /**< 开标签时的字族**深拷贝**（本栈拥有；闭合
                                 时交回 cur，未闭合由收尾统一释放）。 */
    /* [SP-05 2026-12-05] 兄弟组合器快照（`+`/`~`）：
       m_prev=本元素的已开元素兄弟（父 m_kids 的开标签时快照）；
       m_kids=本元素已开子元素（供后续子元素快照）。 */
    XtdCssSib m_prev[XTD_CSS_SIB_MAX]; /**< 前序元素兄弟（最近 8 个）。 */
    uint8_t m_prevCount;               /**< m_prev 有效条数。 */
    XtdCssSib m_kids[XTD_CSS_SIB_MAX]; /**< 已开子元素（最近 8 个）。 */
    uint8_t m_kidCount;                /**< m_kids 有效条数。 */
} XtdCssCtx;

/**
 * @brief 兄弟组合器登记：本元素入父的已开子元素列表，并取父列表快照做
 *        本元素的前序兄弟列表（`+`/`~` 匹配用）。
 * @details Qt `previousSiblingNode` 取父节点 children 里本节点前一项且
 *          **顶层节点 parent==0 恒返回空**（qtexthtmlparser.cpp:1992-2006）
 *          ⇒ 本层同样只在 cssDepth>0（有真实父元素）时快照/登记；顶层
 *          元素 m_prevCount 恒 0。父列表超过 XTD_CSS_SIB_MAX 时丢最老
 *          （有界子集；`+` 只看最近一条，恒精确）。
 */
static void xtd_cssSibRegister(XtdCssCtx* stack, int cssDepth, XtdCssCtx* cx)
{
    XtdCssSib self;
    int i;
    int n;
    XMemset(&self, 0, sizeof(self));
    XStrncpy(self.m_tag, cx->m_tag, sizeof(self.m_tag) - 1);
    XStrncpy(self.m_cls, cx->m_cls, sizeof(self.m_cls) - 1);
    XStrncpy(self.m_id, cx->m_id, sizeof(self.m_id) - 1);
    self.m_hasHref = cx->m_hasHref;
    /* [B9B 2026-12-10] 属性对表随兄弟记录留存（`p[title] + p` 等左段
     * 属性判据）。 */
    {
        int ac = cx->m_attrCount;
        if (ac > XTD_CSS_ATTR_MAX) ac = XTD_CSS_ATTR_MAX;
        for (i = 0; i < ac; ++i) self.m_attrs[i] = cx->m_attrs[i];
        self.m_attrCount = (uint8_t)ac;
    }
    cx->m_prevCount = 0;
    cx->m_kidCount = 0;
    if (!stack || cssDepth <= 0) return;
    {
        XtdCssCtx* parent = &stack[cssDepth - 1];
        n = parent->m_kidCount;
        if (n > XTD_CSS_SIB_MAX) n = XTD_CSS_SIB_MAX;
        for (i = 0; i < n; ++i) cx->m_prev[i] = parent->m_kids[i];
        cx->m_prevCount = (uint8_t)n;
        if (parent->m_kidCount >= XTD_CSS_SIB_MAX) {
            XMemmove(&parent->m_kids[0], &parent->m_kids[1],
                     (size_t)(XTD_CSS_SIB_MAX - 1) * sizeof(XtdCssSib));
            parent->m_kidCount = XTD_CSS_SIB_MAX - 1;
        }
        parent->m_kids[parent->m_kidCount++] = self;
    }
}

/** @brief [B9B 2026-12-10] 从开标签属性区收名值对（定长有界）。
 *  @details 分词口径与 xtd_attrValue 同（空白分 token、`名=值`、引号值）。
 *           Qt parseAttributes（qtexthtmlparser.cpp:1654-1677）对齐：
 *           名字小写化；裸属性值 = "1"；空值不入表（:1673）；
 *           `<tag` 首 token 与 `/`、`>` 跳过。超出的属性丢弃。 */
static int xtd_cssAttrsFill(const char* begin, const char* end,
                            XtdCssAttr* out, int cap)
{
    const char* q = begin;
    int n = 0;
    if (!begin || !end || !out || cap <= 0) return 0;
    while (q < end && n < cap) {
        const char* ns;
        const char* ne;
        char quote = 0;
        size_t nl;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\r' ||
                           *q == '\n'))
            ++q;
        if (q >= end) break;
        if (*q == '<' || *q == '/' || *q == '>') {
            /* 标签名 token（'<' 粘首名）/ 自闭斜杠 / 孤立 '>'：跳过。 */
            while (q < end && *q != ' ' && *q != '\t' && *q != '\r' &&
                   *q != '\n')
                ++q;
            continue;
        }
        /* 名 token（到空白或 '='）。 */
        ns = q;
        while (q < end && *q != '=' && *q != ' ' && *q != '\t' &&
               *q != '\r' && *q != '\n')
            ++q;
        ne = q;
        nl = (size_t)(ne - ns);
        if (nl == 0) {
            /* 防御：非标识字符（如 '='）开头的残片——推进一格防死循环。 */
            ++q;
            continue;
        }
        if (nl >= sizeof(out[n].m_name)) nl = sizeof(out[n].m_name) - 1;
        {
            size_t i;
            for (i = 0; i < nl; ++i) {
                char c = ns[i];
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                out[n].m_name[i] = c;
            }
            out[n].m_name[nl] = '\0';
        }
        /* 值：`=` 直跟，或空白后跟 `=`（xtd_attrValue 的容错口径）；
         * 都没有 ⇒ 裸属性，值 = "1"（Qt parseAttributes :1660）。 */
        if (q < end && *q != '=') {
            const char* v = q;
            while (v < end && (*v == ' ' || *v == '\t' || *v == '\r' ||
                               *v == '\n'))
                ++v;
            if (v < end && *v == '=') q = v;
        }
        if (q < end && *q == '=') {
            const char* vs;
            size_t vn;
            ++q;
            while (q < end && (*q == ' ' || *q == '\t')) ++q;
            if (q < end && (*q == '"' || *q == '\'')) quote = *q++;
            vs = q;
            while (q < end) {
                if (quote) {
                    if (*q == quote) break;
                } else if (*q == ' ' || *q == '\t' || *q == '\r' ||
                           *q == '\n') {
                    break;
                }
                ++q;
            }
            vn = (size_t)(q - vs);
            if (quote && q < end) ++q;
            if (vn == 0) {
                /* 空值不入表（Qt parseAttributes :1673 空值 continue）。 */
                continue;
            }
            if (vn >= sizeof(out[n].m_val)) vn = sizeof(out[n].m_val) - 1;
            XMemcpy(out[n].m_val, vs, vn);
            out[n].m_val[vn] = '\0';
        } else {
            out[n].m_val[0] = '1';
            out[n].m_val[1] = '\0';
        }
        ++n;
    }
    return n;
}

/** @brief [B9B 2026-12-10] 属性对表查找：`[name]`（存在性）与
 *         `[name=val]`（值相等，大小写敏感——Qt MatchEqual
 *         qcssparser.cpp:2121-2124）。名比较大小写不敏感（表内已
 *         小写化；本层沿用 `[href]` 既有口径，微小超集见上注）。 */
static bool xtd_cssAttrListLookup(const XtdCssAttr* attrs, int count,
                                  const char* name, const char* nameEnd,
                                  const char* val, const char* valEnd)
{
    int i;
    if (!attrs || count <= 0) return false;
    for (i = 0; i < count; ++i) {
        if (!xtd_cssIdentEq(name, nameEnd, attrs[i].m_name,
                            XStrlen(attrs[i].m_name)))
            continue;
        if (!val) return true; /* `[name]` 存在性即命中。 */
        return (size_t)(valEnd - val) == XStrlen(attrs[i].m_val) &&
               XStrncmp(val, attrs[i].m_val, (size_t)(valEnd - val)) == 0;
    }
    return false;
}

/** @brief CSS 标识符字符判定（字母/数字/'-'/'_'；够用即可）。 */
static bool xtd_cssIdentChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_';
}

/** @brief 跳过空白与 CSS 注释（`斜杠+星号` 到 `星号+斜杠`；未闭合吃到串尾）。 */
static const char* xtd_cssSkipSpace(const char* p)
{
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) ++p;
            if (*p) p += 2;
            continue;
        }
        break;
    }
    return p;
}

/** @brief 在 [p, end) 内找与 '{' 配对的 '}'（返回其位置；找不到返回 end）。 */
static const char* xtd_cssBlockEnd(const char* p, const char* end)
{
    int depth = 1;
    while (p < end && depth > 0) {
        if (*p == '{') ++depth;
        else if (*p == '}') {
            --depth;
            if (depth == 0) return p;
        }
        ++p;
    }
    return end;
}

/** @brief 解析一段规则集（顶层或 `@media` 块内共用）。
 *  @param depth 当前 `@media` 嵌套深度（顶层 0；[B9/SP-04 2026-12-08]
 *         起有界：超过 XTD_CSS_MEDIA_MAX_DEPTH 的更深嵌套整块跳过并打
 *         日志——Qt 侧取最内层媒体名、无深度上限，本层防畸形输入打穿
 *         递归栈，登记为有界差异）。 */
static void xtd_cssParseRules(const char** pp, const char* end,
                              const char* media, const char* mediaEnd,
                              XtdCssSheet* out, int depth)
{
    const char* p = *pp;
    while (p < end && out->m_count < XTD_CSS_MAX_RULES) {
        const char* selBegin;
        const char* selEnd;
        const char* declBegin;
        const char* close;
        p = xtd_cssSkipSpace(p);
        if (p >= end) break;
        if (*p == '@') {
            /* at-rule：`@media <list> { … }` 递归收其内规则并带上媒体名；
             * `@import …;` 等整段跳过（本层无外部样式表）。 */
            const char* at = p + 1;
            while (at < end && xtd_cssIdentChar(*at)) ++at;
            if ((size_t)(at - p - 1) == 5 &&
                XStrncmp(p + 1, "media", 5) == 0) {
                const char* mBegin = xtd_cssSkipSpace(at);
                const char* mEnd = mBegin;
                while (mEnd < end && *mEnd != '{' && *mEnd != ';') ++mEnd;
                if (mEnd < end && *mEnd == '{') {
                    const char* inner = mEnd + 1;
                    const char* innerEnd = xtd_cssBlockEnd(inner, end);
                    if (depth >= XTD_CSS_MEDIA_MAX_DEPTH) {
                        /* [B9/SP-04] 嵌套过深：整块跳过（取最内层媒体名
                         * 的既有语义保留在深度上限内；过深层登记+日志）。 */
                        XPrintf("[XTextDocument] @media 嵌套超过 %d 层，"
                                "更深嵌套块整块跳过\n",
                                XTD_CSS_MEDIA_MAX_DEPTH);
                    } else {
                        xtd_cssParseRules(&inner, innerEnd, mBegin, mEnd,
                                          out, depth + 1);
                    }
                    p = (innerEnd < end) ? innerEnd + 1 : innerEnd;
                    continue;
                }
                p = mEnd;
                continue;
            }
            while (p < end && *p != ';' && *p != '{') ++p;
            if (p < end && *p == '{') p = xtd_cssBlockEnd(p + 1, end);
            if (p < end) ++p;
            continue;
        }
        if (*p == '}') { ++p; continue; } /* 防御：多余右括号。 */
        selBegin = p;
        while (p < end && *p != '{') ++p;
        if (p >= end) break; /* 选择器无声明块：尾部残片忽略。 */
        selEnd = p;
        ++p;
        declBegin = p;
        close = xtd_cssBlockEnd(p, end);
        out->m_rules[out->m_count].m_sel = selBegin;
        out->m_rules[out->m_count].m_selEnd = selEnd;
        out->m_rules[out->m_count].m_decl = declBegin;
        out->m_rules[out->m_count].m_declEnd = close;
        out->m_rules[out->m_count].m_media = media;
        out->m_rules[out->m_count].m_mediaEnd = mediaEnd;
        ++out->m_count;
        p = (close < end) ? close + 1 : close;
    }
    *pp = p;
}

/** @brief 解析一段样式表为规则表（不分配；`@media` **按媒体名收进来**，
 *         匹配期再按文档 CssMedia 过滤）。
 *  @details Qt：`@media` 内的规则先进 `StyleSheet::mediaRules`，匹配时按
 *           `selector.medium`（= `metaInformation(CssMedia)`）做
 *           `media.contains(medium, CaseInsensitive)` 过滤，且 **medium 为空
 *           时整段不参与**（qcssparser.cpp:2232-2241；本机 Qt 6.8.0 探针
 *          probe3 MEDIA 段：CssMedia="" ⇒ screen/print/all 三条全不生效、
 *          "screen" ⇒ 只 screen 生效、"all" ⇒ 只 all 生效）。
 *  @param origin XTD_CSS_ORIGIN_USER_AGENT（缺省样式表，
 *         qtextdocument.cpp:973）/ XTD_CSS_ORIGIN_AUTHOR（`<style>` 块，
 *         qtexthtmlparser.cpp:636）——级联权重按来源分档。
 *  @param countLimit 规则数上限（`<style>` 块若整块放不下则整块不参与，
 *         见解析期调用点；缺省样式表用 XTD_CSS_MAX_RULES）。 */
static void xtd_cssParseSheet(const char* sheet, XtdCssSheet* out, int origin,
                              int countLimit)
{
    const char* p = sheet;
    const char* end;
    if (!out) return;
    out->m_count = 0;
    out->m_origin = origin;
    if (!sheet) return;
    if (countLimit <= 0 || countLimit > XTD_CSS_MAX_RULES)
        countLimit = XTD_CSS_MAX_RULES;
    end = sheet + XStrlen(sheet);
    xtd_cssParseRules(&p, end, NULL, NULL, out, 0);
    if (out->m_count > countLimit) out->m_count = countLimit;
}

/** @brief 区间标识符与 NUL 串比较（大小写不敏感；CSS 标签/类名口径）。 */
static bool xtd_cssIdentEq(const char* p, const char* end,
                           const char* name, size_t nameLen)
{
    size_t n = (size_t)(end - p);
    size_t i;
    if (n != nameLen) return false;
    for (i = 0; i < n; ++i) {
        char a = p[i];
        char b = name[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

/** @brief class 属性（空白分隔多值）是否含指定类名（大小写敏感，CSS 口径）。 */
static bool xtd_cssClassHas(const char* classes,
                            const char* name, const char* nameEnd)
{
    size_t n = (size_t)(nameEnd - name);
    const char* p = classes;
    if (!classes || n == 0) return false;
    while (*p) {
        const char* s;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        if ((size_t)(p - s) == n && XStrncmp(s, name, n) == 0) return true;
    }
    return false;
}

/** @brief 简单选择器匹配（tag / `*` / `.class` / `#id` / `[attr]` /
 *         `:link` 的任意组合）。
 *  @details 组合器、伪元素与其余伪类**不支持**（整条不匹配——宁可不猜；
 *           Qt 的 QCss 支持 `>`/`+` 但 QTextHtmlStyleSelector 只实现
 *           parentNode，`+`/`~` 实际不可达，本机探针 `p + p` 实测不匹配）。 */
static bool xtd_cssSimpleMatches(const char* s, const char* e,
                                 const XtdCssCtx* ctx)
{
    const char* p = s;
    bool any = false;
    if (!ctx) return false;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
        ++p;
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' ||
                     e[-1] == '\n'))
        --e;
    if (p == e) return false;
    if (*p == '*') {
        ++p;
        any = true;
    } else if (xtd_cssIdentChar(*p)) {
        const char* n = p;
        while (n < e && xtd_cssIdentChar(*n)) ++n;
        if (!xtd_cssIdentEq(p, n, ctx->m_tag, XStrlen(ctx->m_tag)))
            return false;
        p = n;
        any = true;
    }
    while (p < e) {
        if (*p == '.') {
            const char* n = ++p;
            while (n < e && xtd_cssIdentChar(*n)) ++n;
            if (n == p) return false;
            if (!xtd_cssClassHas(ctx->m_cls, p, n)) return false;
            p = n;
            any = true;
        } else if (*p == '#') {
            const char* n = ++p;
            while (n < e && xtd_cssIdentChar(*n)) ++n;
            if (n == p) return false;
            if (XStrncmp(ctx->m_id, p, (size_t)(n - p)) != 0 ||
                ctx->m_id[n - p] != '\0')
                return false;
            p = n;
            any = true;
        } else if (*p == '[') {
            /* [B9B 2026-12-10] 属性选择器（通用化）：`[name]`（存在性）
             * 与 `[name=value]`（值相等，大小写敏感）——判据同 Qt
             * parseAttrib（qcssparser.cpp:2707-2737）与 MatchEqual
             * （:2121-2124）；查本元素属性对表（Qt 查节点属性表，
             * qtexthtmlparser.cpp:1957-1962）。`[href]` 走同一张表
             * （href 在表内；`<a href>` 裸属性值 "1" 同样命中存在性）。 */
            const char* n = ++p;
            const char* nameEnd;
            const char* close;
            const char* val = NULL;
            const char* valEnd = NULL;
            while (n < e && xtd_cssIdentChar(*n)) ++n;
            nameEnd = n;
            while (n < e && (*n == ' ' || *n == '\t')) ++n;
            if (n < e && *n == '=') {
                ++n;
                while (n < e && (*n == ' ' || *n == '\t')) ++n;
                if (n >= e) return false;
                val = n;
                close = val;
                while (close < e && *close != ']') ++close;
                if (close >= e) return false;
                valEnd = close;
                /* 去值首尾空白与成对引号（CSS 字符串字面量）。 */
                while (val < valEnd && (*val == ' ' || *val == '\t')) ++val;
                while (valEnd > val && (valEnd[-1] == ' ' ||
                                        valEnd[-1] == '\t'))
                    --valEnd;
                if (valEnd > val && (*val == '"' || *val == '\'') &&
                    valEnd[-1] == *val && valEnd - val >= 2) {
                    ++val;
                    --valEnd;
                }
                if (val >= valEnd) return false; /* 空值不命中（Qt 同）。 */
            } else {
                close = n;
                while (close < e && *close != ']') ++close;
                if (close >= e) return false;
            }
            if (!xtd_cssAttrListLookup(ctx->m_attrs, ctx->m_attrCount,
                                       p, nameEnd, val, valEnd))
                return false;
            p = close + 1;
            any = true;
        } else if (*p == ':') {
            /* 伪类：`link` 命中「`<a>` 且带 href」（Qt 的 extraPseudo），
             * 其余伪类（:hover/:visited/:first-child…）不支持 ⇒ 不匹配。 */
            const char* n = ++p;
            while (n < e && xtd_cssIdentChar(*n)) ++n;
            if (!xtd_cssIdentEq(p, n, "link", 4)) return false;
            if (XStrcmp(ctx->m_tag, "a") != 0 || !ctx->m_hasHref) return false;
            p = n;
            any = true;
        } else {
            /* 组合器（空格/'>'）、其它伪元素等：由复合选择器层处理。 */
            return false;
        }
    }
    return any;
}

/** @brief 简单选择器对**兄弟记录**匹配（临时上下文只填 tag/cls/id/href
 *         与属性对表）。 */
static bool xtd_cssSimpleMatchesSib(const char* s, const char* e,
                                    const XtdCssSib* sib)
{
    XtdCssCtx tmp;
    int i;
    int ac;
    if (!sib) return false;
    XMemset(&tmp, 0, sizeof(tmp));
    XStrncpy(tmp.m_tag, sib->m_tag, sizeof(tmp.m_tag) - 1);
    XStrncpy(tmp.m_cls, sib->m_cls, sizeof(tmp.m_cls) - 1);
    XStrncpy(tmp.m_id, sib->m_id, sizeof(tmp.m_id) - 1);
    tmp.m_hasHref = sib->m_hasHref;
    ac = sib->m_attrCount; /* [B9B 2026-12-10] 属性对表随兄弟记录生效。 */
    if (ac > XTD_CSS_ATTR_MAX) ac = XTD_CSS_ATTR_MAX;
    for (i = 0; i < ac; ++i) tmp.m_attrs[i] = sib->m_attrs[i];
    tmp.m_attrCount = (uint8_t)ac;
    return xtd_cssSimpleMatches(s, e, &tmp);
}

/** @brief 复数选择器匹配的**状态递归**核：当前节点 = ctx[level] 本身
 *         （sibIdx<0）或它的第 sibIdx 个前序元素兄弟（ctx[level].m_prev）。
 *  @details 右到左切段，命中一段后按组合器把「当前节点」移到：
 *           - `>`：父层（ctx[level-1]，兄弟与自身同父）；
 *           - ` `：祖先链任一命中者（逐个候选递归，最近者优先）；
 *           - `+`：紧邻前一个元素兄弟；
 *           - `~`：任一前序元素兄弟（逐个候选递归）。
 *           候选递归同时承担「左复合选择器是否命中」的判定，避免把
 *           剩余整串（含更左组合器）误当成本段复合选择器做兄弟搜索。 */
static bool xtd_cssMatchState(const char* s, const char* e,
                              const XtdCssCtx* ctx, int level, int sibIdx)
{
    const char* p = s;
    char comb;   /* 本段右侧的组合器：' ' / '>' / '+' / '~'。 */
    if (!s || !e || !ctx || level < 0 || level >= XTD_CSS_CTX_MAX)
        return false;
    /* 从右往左切段：先找最右段的起点（最后一个顶层组合器之后）。 */
    for (;;) {
        /* 跳段首空白：逗号列表里的 `h1, .k` 拆分后左段以空格开头，若不跳过
         * 会被当成「后代组合器」而拼出一个空左段 ⇒ 整条不命中（实测
         * `h1, .k` 的 .k 分支失效）。 */
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
            ++p;
        if (p >= e) return false;
        /* 找本段（从 p 起）到段尾 e 的顶层组合器；segStart 跟到最后一个
         * 组合器之后（= 最右复合选择器的起点）。 */
        const char* q = p;
        const char* lastComb = NULL;
        char lastCombChar = ' ';
        const char* segStart = p;
        while (q < e) {
            if (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') {
                const char* r = q;
                while (r < e && (*r == ' ' || *r == '\t' || *r == '\r' ||
                                 *r == '\n'))
                    ++r;
                if (r >= e) { q = r; continue; }
                lastComb = q;
                if (*r == '>' || *r == '+' || *r == '~') {
                    /* `… > target` / `… + target` / `… ~ target`：组合器是
                     * 符号本身，目标段从符号之后（跳过其后的空白）起——
                     * 不能把符号后的空白当后代组合器。 */
                    const char* t = r + 1;
                    while (t < e && (*t == ' ' || *t == '\t' || *t == '\r' ||
                                     *t == '\n'))
                        ++t;
                    lastCombChar = *r;
                    segStart = t;
                    q = t;
                } else {
                    lastCombChar = ' ';
                    segStart = r;
                    q = r;
                }
                continue;
            }
            if (*q == '>' || *q == '+' || *q == '~') {
                lastComb = q;
                lastCombChar = *q;
                ++q;
                while (q < e && (*q == ' ' || *q == '\t' || *q == '\r' ||
                                 *q == '\n'))
                    ++q;
                segStart = q;
                continue;
            }
            ++q;
        }
        /* 最右段 [segStart, e) 对当前节点（ctx[level] 或其前序兄弟）。 */
        if (sibIdx >= 0) {
            if (sibIdx >= (int)ctx[level].m_prevCount) return false;
            if (!xtd_cssSimpleMatchesSib(segStart, e,
                                         &ctx[level].m_prev[sibIdx]))
                return false;
        } else if (!xtd_cssSimpleMatches(segStart, e, &ctx[level])) {
            return false;
        }
        if (!lastComb) return true; /* 无更左的段 ⇒ 整条匹配。 */
        {
            const char* leftStart = p;
            const char* leftEnd = lastComb;
            comb = lastCombChar;
            if (comb == '>') {
                /* 子组合器：父必须是紧邻的上一层（且父存在）。
                 * 当前节点是 ctx[level] 或其兄弟 ⇒ 两者父同为 ctx[level-1]。 */
                if (level - 1 < 0) return false;
                return xtd_cssMatchState(leftStart, leftEnd, ctx, level - 1,
                                         -1);
            }
            if (comb == '+') {
                /* 紧邻前一个元素兄弟（文本节点不进 children，Qt 同）。 */
                int hi = (sibIdx >= 0) ? sibIdx - 1
                                       : (int)ctx[level].m_prevCount - 1;
                if (hi < 0) return false;
                return xtd_cssMatchState(leftStart, leftEnd, ctx, level, hi);
            }
            if (comb == '~') {
                /* 任意前序元素兄弟：从最近者向前逐个尝试（更早的兄弟
                 * 超出 8 条窗口时为已登记的有界子集）。 */
                int k;
                int hi = (sibIdx >= 0) ? sibIdx - 1
                                       : (int)ctx[level].m_prevCount - 1;
                for (k = hi; k >= 0; --k) {
                    if (xtd_cssMatchState(leftStart, leftEnd, ctx, level, k))
                        return true;
                }
                return false;
            }
            /* 后代组合器：在祖先链中找命中者（兄弟的祖先同样从 level-1
             * 起；最近者优先）。 */
            {
                int k;
                for (k = level - 1; k >= 0; --k) {
                    if (xtd_cssMatchState(leftStart, leftEnd, ctx, k, -1))
                        return true;
                }
                return false;
            }
        }
    }
}

/** @brief 复数选择器匹配（后代空格 / 子 `>` / 兄弟 `+`/`~` 组合器）。
 *  @param ctx 元素上下文栈（**根在前**：`ctx[depth-1]` 是当前元素、
 *             `ctx[i-1]` 是 `ctx[i]` 的父）。
 *  @details 组合器语义按 Qt 6.8.3：
 *           - 后代/子：`QTextHtmlStyleSelector::parentNode`
 *             （qtexthtmlparser.cpp:1977-1986）；
 *           - 兄弟：`QTextHtmlStyleSelector::previousSiblingNode`
 *             （qtexthtmlparser.cpp:1992-2006；父 children 只含元素节点）
 *             配合 QCss `MatchNextSelectorIfDirectAdjecent`（`+` 只看紧邻
 *             前一个）与 `IfIndirectAdjecent`（`~` 逐个前序兄弟回退）
 *             （qcssparser.cpp:2078-2105）。
 *           - **顶层元素没有父节点**：Qt `previousSiblingNode` 在 parent==0
 *             时返回空节点 ⇒ 顶级 `p + p` 不匹配（本机 Qt 6.8.0 offscreen
 *             探针实测；`<body>`/`<div>` 内的 `p + p` 均匹配）。
 *           本层兄弟数据为每层最近 XTD_CSS_SIB_MAX 个已开元素兄弟
 *           （有界子集：更早的兄弟不参与 `~`；`+` 恒精确）。
 */
static bool xtd_cssComplexMatches(const char* s, const char* e,
                                  const XtdCssCtx* ctx, int depth)
{
    if (!s || !e || !ctx || depth <= 0) return false;
    return xtd_cssMatchState(s, e, ctx, depth - 1, -1);
}

/** @brief 当前元素的有效 white-space（就近祖先继承；1=保留空白）。
 *  @details `white-space` 是 QCss 的可继承属性（qcssparser.cpp:365-388 的
 *           `isInheritable`），取值语义同 Qt 的 WhiteSpacePre/PreWrap/
 *           PreLine（保留空白）。 */
static int xtd_cssCtxWhiteSpace(const XtdCssCtx* ctx, int depth)
{
    int i;
    if (!ctx) return 0;
    for (i = depth - 1; i >= 0; --i) {
        if (ctx[i].m_whiteSpace >= 0) return (int)ctx[i].m_whiteSpace;
    }
    return 0;
}

/** @brief CSS 命中选择器列表的匹配结果：逐来源命中位图 + 逐规则**命中分句**
 *         的最高特异性（Qt matchRule 口径，见 matchMask 注）。
 *  @details [SP-04b 2026-12-05] 由单 sheet 扩为**来源集**（缺省样式表
 *           UserAgent + `<style>` 块 Author）：Qt 的匹配结果按
 *           `origin*0x100000 + specificity*0x100 + rule.order` 加权入
 *           QMultiMap（qcssparser.cpp:2174-2187），逐来源进级联。 */
typedef struct XtdCssMatched
{
    uint32_t m_mask[XTD_CSS_MAX_SOURCES]
                   [XTD_CSS_RULE_WORDS]; /**< 来源 s 的规则 i 命中：
                                              m_mask[s][i/32] 的第 i%32 位。 */
    uint32_t m_spec[XTD_CSS_MAX_SOURCES][XTD_CSS_MAX_RULES]; /**< 命中分句的
                                                                  最高特异性
                                                                  （未命中
                                                                  为 0）。 */
} XtdCssMatched;

/** @brief [返修-B9 2026-12-09] 命中位图置位（规则下标 i 的位分槽）。
 *  @details 旧写法每来源仅 1 个 uint32_t 却按 `1u << i`（i 可达 127）
 *           移位数 ≥ 位宽 ⇒ UB（x86/ARM64 按 i%32 回卷）⇒ 规则 32..127
 *           与 0..31 共用同一批位。现按字分槽，且**不依赖 i < 32**。 */
static void xtd_cssMaskSet(uint32_t* words, int i)
{
    words[i / 32] |= ((uint32_t)1u << (i % 32));
}

/** @brief [返修-B9 2026-12-09] 命中位图取位（与 xtd_cssMaskSet 同源）。 */
static bool xtd_cssMaskGet(const uint32_t* words, int i)
{
    return (words[i / 32] & ((uint32_t)1u << (i % 32))) != 0;
}

/** @brief 本标签是否由解析器的**内联分支**应用字符格式（这些标签在
 *         压栈后应用缺省样式表 ⇒ 作用域天然回收；通用钩子须跳过）。 */
static bool xtd_cssIsInlineTag(const char* tag, size_t tagLen)
{
    static const char* const names[] = {
        "b", "strong", "i", "em", "u", "s", "strike", "del",
        "sup", "sub", "font", "a", "span",
        /* [text-document 2026-11-29] 任务点名的内联标签集（压栈后应用 ⇒
         * 通用钩子跳过，作用域随闭合回收）。 */
        "code", "tt", "kbd", "samp", "var", "cite", "big", "small"
    };
    int i;
    for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); ++i) {
        if (xtd_cssIdentEq(tag, tag + tagLen, names[i], XStrlen(names[i])))
            return true;
    }
    return false;
}

/** @brief 媒体名列表是否含文档 CssMedia（**整串**比较，大小写不敏感）。
 *  @details 与 Qt `QCss::StyleSelector` 的 `media.contains(medium,
 *           CaseInsensitive)` 同口径（qcssparser.cpp:2234）：文档 CssMedia
 *           是一个串，不会按逗号拆；空串不参与（调用方先判空）。 */
static bool xtd_cssMediaMatches(const char* media, const char* mediaEnd,
                                const char* docMedia)
{
    const char* p = media;
    size_t docLen;
    /* 非 @media 规则**恒生效**（Qt 只对 `mediaRules` 做 medium 过滤，
     * styleRules 无条件参与；qcssparser.cpp:2205-2241）。 */
    if (!media || media >= mediaEnd) return true;
    if (!docMedia || !docMedia[0]) return false;
    docLen = XStrlen(docMedia);
    for (;;) {
        const char* comma;
        const char* s;
        const char* e;
        size_t n;
        while (p < mediaEnd && (*p == ' ' || *p == '\t' || *p == '\r' ||
                                *p == '\n'))
            ++p;
        comma = p;
        while (comma < mediaEnd && *comma != ',') ++comma;
        s = p;
        e = comma;
        while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' ||
                         e[-1] == '\n'))
            --e;
        n = (size_t)(e - s);
        if (n == docLen) {
            bool eq = true;
            size_t i;
            for (i = 0; i < n; ++i) {
                char a = s[i];
                char b = docMedia[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                if (a != b) { eq = false; break; }
            }
            if (eq) return true;
        }
        if (comma >= mediaEnd) break;
        p = comma + 1;
    }
    return false;
}

/** @brief 选择器的特异性三元组（id 数, class/属性/伪类数, 标签数），
 *         压成一个可比较的整数（**特异性优先、同分按出现序**）。
 *  @details CSS 2.1 §6.4.3；Qt 的 `QCss::Selector::specificity` 同口径，
 *           规则按权重进 `QMultiMap<uint, StyleRule>`（qcssparser.cpp:2244-
 *           2249）⇒ 同权重按插入序（后者胜）。本机 Qt 6.8.0 探针 probe3
 *           SPEC1..4 实测：`#i` > `.c` > `p`、`p.c` > `.c`、同分后者胜。 */
static uint32_t xtd_cssSpecificity(const char* s, const char* e)
{
    uint32_t ids = 0;
    uint32_t classes = 0;
    uint32_t tags = 0;
    const char* p = s;
    bool expectTag = true;
    while (p < e) {
        char c = *p;
        if (c == '#') {
            ++ids;
            ++p;
            while (p < e && xtd_cssIdentChar(*p)) ++p;
            expectTag = false;
        } else if (c == '.') {
            ++classes;
            ++p;
            while (p < e && xtd_cssIdentChar(*p)) ++p;
            expectTag = false;
        } else if (c == '[') {
            ++classes;
            while (p < e && *p != ']') ++p;
            if (p < e) ++p;
            expectTag = false;
        } else if (c == ':') {
            ++classes;
            ++p;
            while (p < e && xtd_cssIdentChar(*p)) ++p;
            expectTag = false;
        } else if (c == '*' || c == ' ' || c == '\t' || c == '\r' ||
                   c == '\n' || c == '>' || c == '+' || c == '~') {
            /* [SP-05 2026-12-05] '+'/'~' 与 '>' 同为组合器：其后是新复合
             * 选择器（`p+p` 的两个 p 各计 1 个 tag；不重置会把右 p 漏计）。 */
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '>' ||
                c == '+' || c == '~')
                expectTag = true;
            ++p;
        } else if (xtd_cssIdentChar(c)) {
            if (expectTag) ++tags;
            while (p < e && xtd_cssIdentChar(*p)) ++p;
            expectTag = false;
        } else {
            ++p;
        }
    }
    /* [SP-04b 2026-12-05] 编码对齐 Qt `QCss::Selector::specificity`
     * （qcssparser.cpp:1936-1948）：`ids*0x100 + classes*0x10 + tag*1`
     * ⇒ **id 一档 0x100、class 一档 0x10、tag 一档 1**。级联权重
     * `origin*0x100000 + spec*0x100 + rule.order` 与 Qt matchRule
     * （qcssparser.cpp:2177-2179）逐位同构 ⇒ **来源段（0x100000）大于
     * 一个 id 的贡献（0x10000）** ⇒ author 的 tag 规则压过 UA 的 #id
     * （探针 probe12 实测）。旧的 16/8 移位编码会把 id 段抬到 0x10000
     * ⇒ `spec*0x100` 冲进来源段，来源优先级失效。
     * 上限钳：ids ≤ 0xFF、classes ≤ 0xFFF、tags ≤ 0xF（远超实际选择器）。 */
    if (ids > 0xFF) ids = 0xFF;
    if (classes > 0xFFF) classes = 0xFFF;
    if (tags > 0xF) tags = 0xF;
    return (ids << 8) | (classes << 4) | tags;
}

/** @brief 选择器列表（逗号分隔）任一命中即匹配；命中时回填**该命中分句
 *         自身**的最高特异性。
 *  @details Qt `StyleSelector::matchRule`（qcssparser.cpp:2174-2187）逐
 *          分句 `selectorMatches`，命中即按
 *          `selector.specificity()` 入 `QMultiMap<uint, StyleRule>`——不是
 *          按整条规则的逗号列表累加。`p, #x{…}` 命中 `<p class="c">` 时
 *          只有 `p` 分句参与权重（1），不得被不命中的 `#x` 抬成 0x10001。
 *          多分句同时命中时取最高者（Qt 会把同一规则按每个命中分句各插
 *          一次，声明相同 ⇒ 最高权重那次决定最终生效值）。 */
static bool xtd_cssSelectorListMatchedSpec(const char* s, const char* e,
                                           const XtdCssCtx* ctx, int depth,
                                           uint32_t* outSpec)
{
    const char* p = s;
    uint32_t best = 0;
    bool matched = false;
    if (!s || !e) return false;
    for (;;) {
        const char* comma = p;
        while (comma < e && *comma != ',') ++comma;
        if (xtd_cssComplexMatches(p, comma, ctx, depth)) {
            uint32_t spec = xtd_cssSpecificity(p, comma);
            if (!matched || spec > best) best = spec;
            matched = true;
        }
        if (comma >= e) break;
        p = comma + 1;
    }
    if (!matched) return false;
    if (outSpec) *outSpec = best;
    return true;
}

/** @brief 逐来源逐规则匹配当前元素，写命中位图 + 逐规则命中分句特异性。
 *  @param env 级联来源集（缺省样式表 + 已收集的 `<style>` 块）。
 *  @param ctx 元素上下文栈（ctx[0]=当前元素、ctx[i+1]=祖先）。
 *  @param depth 栈深（≥1）。
 *  @param out 非 NULL 时写命中结果（mask 必写，spec 仅命中项非零）。
 *  @note 媒体过滤在这里做（`@media` 规则只在文档 CssMedia 命中时参与）。
 *  @note 特异性按**命中分句**取（Qt matchRule 口径），供
 *        `xtd_cssPickMatched` 的加权级联使用；不在匹配期算死会让
 *        `p, #x` 这类列表被整串特异性污染。 */
static uint32_t xtd_cssMatchMask(const XtdCssEnv* env,
                                 const XtdCssCtx* ctx, int depth,
                                 const char* docMedia, XtdCssMatched* out)
{
    uint32_t any = 0;
    int s;
    if (out) {
        XMemset(out, 0, sizeof(*out));
    }
    if (!env || env->m_count <= 0 || !ctx || depth <= 0) return 0;
    for (s = 0; s < env->m_count && s < XTD_CSS_MAX_SOURCES; ++s) {
        const XtdCssSheet* sheet = &env->m_sheets[s];
        int i;
        if (sheet->m_count <= 0) continue;
        for (i = 0; i < sheet->m_count && i < XTD_CSS_MAX_RULES; ++i) {
            const XtdCssRule* r = &sheet->m_rules[i];
            uint32_t spec = 0;
            if (!xtd_cssMediaMatches(r->m_media, r->m_mediaEnd, docMedia))
                continue;
            if (xtd_cssSelectorListMatchedSpec(r->m_sel, r->m_selEnd, ctx,
                                               depth, &spec)) {
                if (out) {
                    /* [返修-B9 2026-12-09] 位图按字分槽（见 XtdCssMaskSet
                     * 注）：规则下标 i 可到 127，不能写 `1u << i`。 */
                    xtd_cssMaskSet(out->m_mask[s], i);
                    out->m_spec[s][i] = spec;
                }
                any = 1;
            }
        }
    }
    return any;
}

/** @brief 取一条规则的声明串到 NUL 缓冲（超出缓冲截到最后一个 ';' 边界；
 *         连一个完整声明都放不下则整条跳过，不半条生效）。
 *  @details 换行归一为空格：`xtd_styleValue` 的声明间隔白只认
 *          空格/制表/分号（HTML 内联 style 单行口径），而样式表常多行
 *          书写 —— 不归一会让第二行起的声明整条读不到。 */
static bool xtd_cssRuleDeclText(const XtdCssRule* r, char* buf, size_t cap)
{
    size_t n;
    size_t i;
    if (!r || !buf || cap < 2) return false;
    n = (size_t)(r->m_declEnd - r->m_decl);
    if (n >= cap) {
        size_t cut = cap - 1;
        while (cut > 0 && r->m_decl[cut - 1] != ';') --cut;
        if (cut == 0) return false;
        n = cut;
    }
    for (i = 0; i < n; ++i) {
        char c = r->m_decl[i];
        buf[i] = (c == '\r' || c == '\n') ? ' ' : c;
    }
    buf[n] = '\0';
    return true;
}

/** @brief 按级联权重**升序**取下一个命中规则（选择排序；≤8×32 条）。
 *  @param matched 命中结果（逐来源位图 + 逐规则**命中分句**特异性）。
 *  @param used 已用标记（来源下标 × 规则下标：1=已取）。
 *  @param outSource/outRule 输出命中规则的来源与来源内下标。
 *  @param outSpec 输出命中分句特异性（调试/兼容用）。
 *  @details 级联方向：**低权重先应用、高权重后应用**（后者胜）。
 *           Qt matchRule 的权重（qcssparser.cpp:2177-2179）：
 *             `owner.order + selector.specificity()*0x100 +
 *              (origin + depth)*0x100000`
 *           ⇒ ① **来源优先于特异性**（Author 的 `p` 压过 UserAgent 的
 *              `#id`；本机 Qt 6.8.0 探针 probe12 实测）；
 *              ② 同来源内特异性大者胜；
 *              ③ 同来源同特异性时**规则序大者胜**（MULTIMAP 同键插入
 *                 反向遍历 ⇒ 同权重后入者先应用、先入者后应用；
 *                 探针 probe8「同键插入序 30/20/10」证实遍历为倒序，
 *                 故同键时**先入者最后应用=胜**——本层对此按「同键先
 *                 入者胜」实现，见下）。
 *           depth 是 `@media` 深度（本层恒 0）。
 *           **权重比较的位宽**：origin ≤4、rule.order ≤127
 *           （[返修-B9 2026-12-09] 规则上限 32→128 后 order 最大 127，
 *           仍 < 0x100 ⇒ 不冲进特异性的 `0x100` 位段）、特异性 ≤
 *           `0x10000` 量级，均在 `0x100000`/`0x100` 位段内，不溢出
 *           32 bit。 */
static int xtd_cssPickMatched(const XtdCssEnv* env,
                              const XtdCssMatched* matched,
                              uint8_t* used, int* outSource, int* outRule,
                              int* outSpec)
{
    int s;
    int i;
    int bestS = -1;
    int bestI = -1;
    uint32_t bestWeight = 0;
    if (!env || !matched) return -1;
    for (s = 0; s < env->m_count && s < XTD_CSS_MAX_SOURCES; ++s) {
        const XtdCssSheet* sheet = &env->m_sheets[s];
        uint32_t origin = (uint32_t)sheet->m_origin;
        for (i = 0; i < sheet->m_count && i < XTD_CSS_MAX_RULES; ++i) {
            uint32_t weight;
            if (!xtd_cssMaskGet(matched->m_mask[s], i) ||
                used[s * XTD_CSS_MAX_RULES + i])
                continue;
            weight = origin * 0x100000u + matched->m_spec[s][i] * 0x100u +
                     (uint32_t)i;
            /* 同权重取**来源下标更大**者先应用（= 来源下标小者最后应用
             * ⇒ 先入来源胜）。Qt：QMultiMap 同键插入后**反向遍历**
             * （探针 probe8：同键 10/20/30 遍历得 30/20/10）⇒ 后插入者
             * 先应用、先插入者最后应用 ⇒ **两个 `<style>` 块同权重时
             * 靠前的块胜**（探针 probe12「2 sheets red,green ⇒ 红」）。
             * 同一来源内不会出现同权重（权重含 rule.order，qcssparser
             * .cpp:2003/.2177），故本分支只跨来源生效。 */
            if (bestS < 0 || weight < bestWeight ||
                (weight == bestWeight && s > bestS)) {
                bestS = s;
                bestI = i;
                bestWeight = weight;
            }
        }
    }
    if (bestS >= 0) {
        used[bestS * XTD_CSS_MAX_RULES + bestI] = 1;
        if (outSource) *outSource = bestS;
        if (outRule) *outRule = bestI;
        if (outSpec) *outSpec = (int)matched->m_spec[bestS][bestI];
    }
    return bestS;
}

/** @brief 命中规则里最后生效的 `list-style-type`（无则 -999）。
 *  @details 用于 `<ul>/<ol>` 的列表样式基线（样式表先、`type` 属性后覆盖
 *           ——与既有级联口径「缺省样式表 < HTML 属性」一致）。 */
static int xtd_cssMatchedListStyle(const XtdCssEnv* env,
                                   const XtdCssMatched* matched)
{
    char buf[XTD_CSS_DECL_MAX];
    uint8_t used[XTD_CSS_MAX_SOURCES * XTD_CSS_MAX_RULES];
    int spec;
    int src = -1;
    int idx;
    int ls = -999;
    if (!env || !matched) return ls;
    XMemset(used, 0, sizeof(used));
    while (xtd_cssPickMatched(env, matched, used, &src, &idx, &spec) >= 0) {
        (void)spec;
        if (!xtd_cssRuleDeclText(&env->m_sheets[src].m_rules[idx], buf,
                                 sizeof(buf)))
            continue;
        xtd_cssListStyleValue(buf, &ls);
    }
    return ls;
}

/** @brief 把命中规则的字符级声明按级联权重升序叠加到 cur（低→高，后者胜）。
 *  @param onlyInheritable 非 0 时只应用**可继承**属性（祖先继承口径：
 *         QCss `isInheritable` 的 font-family/size/style/weight、
 *         white-space、list-style、text-align、line-height…；**color/
 *         background-color 不可继承**——Qt 的字符颜色继承走解析器
 *         charFormat 继承，不在此路径）。
 */
static void xtd_cssApplyCharsEx(const XtdCssEnv* env,
                                const XtdCssMatched* matched,
                                XTDCharFormat* cur,
                                const XTDCharFormat* stack, int depth,
                                bool onlyInheritable, int* whiteSpaceOut,
                                int* listStyleOut)
{
    char buf[XTD_CSS_DECL_MAX];
    uint8_t used[XTD_CSS_MAX_SOURCES * XTD_CSS_MAX_RULES];
    int spec;
    int src;
    int idx;
    if (!env || !matched) return;
    XMemset(used, 0, sizeof(used));
    for (;;) {
        int ws;
        int ls;
        if (xtd_cssPickMatched(env, matched, used, &src, &idx, &spec) < 0)
            break;
        (void)spec;
        if (!xtd_cssRuleDeclText(&env->m_sheets[src].m_rules[idx], buf,
                                 sizeof(buf)))
            continue;
        if (onlyInheritable) {
            xtd_applyCssInheritableDeclarations(cur, buf, whiteSpaceOut,
                                                listStyleOut);
            if (cur)
                xtd_applyCssInheritableFontFamily(cur, stack, depth, buf);
            /* [B9B 2026-12-10] `font` 简写在 QCss isInheritable 集
             * （qcssparser.cpp:368-369 case Font）⇒ 祖先规则命中的
             * 简写同样按口径拆四键下传（只动简写自身的四键，不走
             * 前后段全量——可继承路径不得漏不可继承属性）。 */
            if (cur) {
                char fv[128];
                /* [返修-B9B 2026-12-10] xtd_styleValueFull 已把值按 ';'
                 * 截出成 NUL 串 ⇒ valEnd = fv 尾（同值边界口径）。 */
                if (xtd_styleValueFull(buf, "font", fv, sizeof(fv)))
                    xtd_cssFontShorthandCore(cur, stack, depth, fv,
                                             fv + XStrlen(fv));
            }
            continue;
        }
        if (cur) {
            xtd_applyCssDeclarations(cur, NULL, buf);
            xtd_applyCssFontFamily(cur, stack, depth, buf);
            /* [B9B 2026-12-10] `font` 简写（源序语义：前段→简写→后段）。 */
            xtd_applyCssFontShorthand(cur, stack, depth, buf);
        }
        if (whiteSpaceOut && xtd_cssWhiteSpaceValue(buf, &ws))
            *whiteSpaceOut = ws;
        if (listStyleOut && xtd_cssListStyleValue(buf, &ls))
            *listStyleOut = ls;
    }
}

/** @brief 字符级声明叠加（全属性；内联元素压栈后/块级元素通用钩子调用）。 */
static void xtd_cssApplyChars(const XtdCssEnv* env,
                              const XtdCssMatched* matched,
                              XTDCharFormat* cur, const XTDCharFormat* stack,
                              int depth)
{
    xtd_cssApplyCharsEx(env, matched, cur, stack, depth, false, NULL, NULL);
}

/** @brief 把命中规则的块级对齐声明叠加到 align（样式表优先级最低：
 *         调用方随后按 HTML align 属性/内联 style 覆盖）。 */
static int xtd_cssApplyAlign(const XtdCssEnv* env,
                             const XtdCssMatched* matched, int align)
{
    char buf[XTD_CSS_DECL_MAX];
    uint8_t used[XTD_CSS_MAX_SOURCES * XTD_CSS_MAX_RULES];
    int spec;
    int src;
    int idx;
    if (!env || !matched) return align;
    XMemset(used, 0, sizeof(used));
    for (;;) {
        if (xtd_cssPickMatched(env, matched, used, &src, &idx, &spec) < 0)
            break;
        (void)spec;
        if (!xtd_cssRuleDeclText(&env->m_sheets[src].m_rules[idx], buf,
                                 sizeof(buf)))
            continue;
        xtd_applyCssDeclarations(NULL, &align, buf);
    }
    return align;
}

/** @brief 样式表级联的盒面落块（命中规则按权重升序逐条喂底层 helper ⇒
 *         高权重规则后应用、同属性覆盖低者——xtd_cssApplyAlign 同款
 *         迭代口径；[B9/SP-04 2026-12-08] margin/padding/line-height 的
 *         样式表路径）。 */
static void xtd_cssApplyBox(const XtdCssEnv* env,
                            const XtdCssMatched* matched, XTDBlock* blk)
{
    char buf[XTD_CSS_DECL_MAX];
    uint8_t used[XTD_CSS_MAX_SOURCES * XTD_CSS_MAX_RULES];
    int spec;
    int src;
    int idx;
    if (!env || !matched || !blk) return;
    XMemset(used, 0, sizeof(used));
    for (;;) {
        if (xtd_cssPickMatched(env, matched, used, &src, &idx, &spec) < 0)
            break;
        (void)spec;
        if (!xtd_cssRuleDeclText(&env->m_sheets[src].m_rules[idx], buf,
                                 sizeof(buf)))
            continue;
        xtd_applyCssBoxDeclarations(blk, buf);
    }
}

/* ===== [B9B 2026-12-10] `border` 简写 → 表格边框宽槽 =====
 * Qt 口径（本机 Qt 6.8.3 源码取证）：
 * - 简写展开：qcssparser.cpp:640-647 `case Border:` —— borderValue()
 *   先落 LeftEdge 再把宽/样式/色**四边复制**；borderValue
 *   （:971-1020）按「长度→样式→颜色」序逐段可缺解析（长度认
 *   Length/Number，px 与裸数）。
 * - rich text 消费落点：qtexthtmlparser.cpp:1179
 *   QTextHtmlParserNode::applyCssDeclarations 的 `case QCss::Border:`
 *   （:1232-1243）——只落 **tableBorder（宽）/borderBrush（色）/
 *   borderStyle（线型）** 三个 frame/table 级字段与 td/th 的
 *   tableCellBorder*（:1199）；`case QCss::BorderWidth:`（:1228-1231）
 *   同落 tableBorder=borders[0]。**字符/块级格式没有任何边框槽** ⇒
 *   普通 p/span/div 上的 border 简写在 Qt rich text 同样无承载
 *   （渲染层缺口，两端一致不做）。
 * - HTML border 属性与 CSS 的先后：qtexthtmlparser.cpp:1810-1811
 *   `if (key == "border" && !node->tableBorder)` —— **CSS 已给非零宽
 *   时 HTML border 属性被跳过**（attr 只补零值）。
 * 本层承载：X 只有表格级整数 `border`（XTDTable::border，像素宽）；
 *   色/线型无槽（登记渲染层缺口）⇒ 只落**宽度分量**，口径：
 *   样式表命中规则（UA→author 按级联权重升序）→ 内联 style →
 *   HTML border 属性仅在前两者皆未给非零宽时补（Qt attr 守卫同款）。 */

/** @brief border 值串取**宽度分量**（首 token 的 px/裸数；色/线型分量
 *         无槽忽略——`border: none` 无宽度 ⇒ 不改）。 */
static bool xtd_cssBorderWidthPx(const char* val, int* outPx)
{
    const char* p = val;
    long n = 0;
    bool hasDigit = false;
    if (!val || !outPx) return false;
    while (*p == ' ' || *p == '\t') ++p;
    while (*p >= '0' && *p <= '9') {
        n = n * 10 + (*p - '0');
        if (n > 100000) return false;
        hasDigit = true;
        ++p;
    }
    if (!hasDigit) return false;
    if ((p[0] == 'p' || p[0] == 'P') && (p[1] == 'x' || p[1] == 'X'))
        p += 2;
    if (*p && *p != ' ' && *p != '\t' && *p != ';') {
        /* 单位后缀不是 px/裸数：Qt 的 lengthValue 对 pt 等非 QCss 长度
         * 单位解析失败 ⇒ 宽度按 0（不落）；本层同款不落。 */
        return false;
    }
    *outPx = (int)n; /* px 与裸数在 QCss lengthValueFromData 同按像素承载。 */
    return true;
}

/** @brief 命中规则声明文本若是 `border` 简写 / `border-width` 长手，
 *         取其宽度分量（其余 border-* 声明不落——色/线型无槽，
 *         逐边简写 Qt 的 applyCssDeclarations 本就不消费）。
 *  @details **[返修-B9B 2026-12-10] 逐声明扫描**——此前只比对首个 ':'
 *           之前的名字，多声明规则（`color:red; border:3px solid`）的
 *           border 被静默丢弃。Qt 对规则内**每条**声明都 apply：
 *           applyCssDeclarations 的
 *           `for (int i = 0; i < declarations.size(); ++i)`
 *           （qtexthtmlparser.cpp:1207，case QCss::BorderWidth /
 *           QCss::Border 同在该循环内）⇒ 声明按**源序**逐条覆盖、
 *           后者胜。这里同口径：整块文本按 ';' 迭代声明，命中
 *           border / border-width 即覆盖 outPx（同块多条按源序
 *           最后一条胜），任一条取到宽度则返回 true。 */
static bool xtd_cssBorderDeclWidthPx(const char* declText, int* outPx)
{
    const char* p = declText;
    bool found = false;
    if (!declText || !outPx) return false;
    while (*p) {
        const char* nameEnd;
        const char* v;
        while (*p == ' ' || *p == '\t' || *p == ';') ++p;
        if (!*p) break;
        nameEnd = p;
        while (*nameEnd && *nameEnd != ':' && *nameEnd != ';') ++nameEnd;
        if (*nameEnd != ':') {
            /* 无 ':' 的残声明（含空名';'）：整条跳过——Qt 解析失败的
             * 声明同样不入 declarations（parseNextDeclaration 失败时
             * rewind/until(SEMICOLON) 跳过，qcssparser.cpp:2606-2620）。 */
            while (*p && *p != ';') ++p;
            continue;
        }
        {
            size_t n = (size_t)(nameEnd - p);
            if ((n == 6 && xtd_cssIdentEq(p, nameEnd, "border", 6)) ||
                (n == 12 &&
                 xtd_cssIdentEq(p, nameEnd, "border-width", 12))) {
                v = nameEnd + 1;
                while (*v == ' ' || *v == '\t') ++v;
                if (xtd_cssBorderWidthPx(v, outPx)) found = true;
            }
        }
        /* 推进过本条声明（停在 ';' 或 NUL）。 */
        p = nameEnd + 1;
        while (*p && *p != ';') ++p;
    }
    return found;
}

/** @brief 样式表级联的表格边框宽落槽（命中规则按权重升序逐条 ⇒ 高权重
 *         后应用；xtd_cssApplyBox 同款迭代口径）。 */
static void xtd_cssApplyTableBorder(const XtdCssEnv* env,
                                    const XtdCssMatched* matched,
                                    int* borderPx)
{
    char buf[XTD_CSS_DECL_MAX];
    uint8_t used[XTD_CSS_MAX_SOURCES * XTD_CSS_MAX_RULES];
    int spec;
    int src;
    int idx;
    int px;
    if (!env || !matched || !borderPx) return;
    XMemset(used, 0, sizeof(used));
    for (;;) {
        if (xtd_cssPickMatched(env, matched, used, &src, &idx, &spec) < 0)
            break;
        (void)spec;
        if (!xtd_cssRuleDeclText(&env->m_sheets[src].m_rules[idx], buf,
                                 sizeof(buf)))
            continue;
        if (xtd_cssBorderDeclWidthPx(buf, &px)) *borderPx = px;
    }
}

/**
 * @brief rgba(r,g,b,a) 函数式颜色解析（B4A）。
 * @details 导出侧 alpha≠0xFF 的底色写 `rgba(...)`
 *          （QTextHtmlExporter::colorValue，qtextdocument.cpp:2367-2390），
 *          本函数是其逆运算。r/g/b 取 0..255 整数（本层导出同形）；
 *          a 支持 **0..255 整数**与 **0.0..1.0 小数**两种写法，判据与
 *          Qt QCssParser::parseColorValue 同口径（qcssparser.cpp:784-794：
 *          值 ≤ 1 视为分数 ⇒ ×255，否则按 0..255）。
 * @note 转字节取**最近舍入**而非 Qt 的 int 截断：导出端 alpha 只有 6 位
 *       小数（如 254 -> 0.996078），截断会让 254 等档位往返掉 1 —— B4A
 *       的验收就是字节往返，故这里取最近舍入以保 alpha 逐位还原。
 *       允许分量间空白与串尾 `;`/空白（CSS 声明值口径）。
 * @return 解析成功写 *out（ARGB）并返回 true；格式不符返回 false。
 */
static bool xtd_parseRgba(const char* s, uint32_t* out)
{
    const char* p = s;
    double comp[4];
    int i;
    if (!s || !out) return false;
    while (*p == ' ' || *p == '\t') ++p;
    if (!((p[0] == 'r' || p[0] == 'R') &&
          (p[1] == 'g' || p[1] == 'G') &&
          (p[2] == 'b' || p[2] == 'B') &&
          (p[3] == 'a' || p[3] == 'A')))
        return false;
    p += 4;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '(') return false;
    ++p;
    for (i = 0; i < 4; ++i) {
        char* end = NULL;
        while (*p == ' ' || *p == '\t') ++p;
        comp[i] = XStrtod(p, &end);
        if (!end || end == p) return false;
        p = end;
        while (*p == ' ' || *p == '\t') ++p;
        if (i < 3) {
            if (*p != ',') return false;
            ++p;
        }
    }
    if (*p != ')') return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == ';') ++p;
    if (*p != '\0') return false;
    /* r/g/b：0..255 且为整数值（小数色分量不在本层导出面内）。 */
    for (i = 0; i < 3; ++i) {
        if (comp[i] < 0.0 || comp[i] > 255.0) return false;
        if (comp[i] != (double)(int)comp[i]) return false;
    }
    {
        double av = comp[3];
        unsigned r = (unsigned)(int)comp[0];
        unsigned g = (unsigned)(int)comp[1];
        unsigned b = (unsigned)(int)comp[2];
        unsigned a;
        if (av < 0.0) return false;
        if (av <= 1.0) av *= 255.0; /* Qt 口径：≤1 为 0.0..1.0 分数。 */
        if (av > 255.0) return false;
        a = (unsigned)(av + 0.5);
        if (a > 255u) a = 255u;
        *out = (a << 24) | (r << 16) | (g << 8) | b;
        return true;
    }
}

/** @brief 颜色字面量解析：#RGB/#RRGGBB、rgba(...) 与常用命名色（对标
 *         Qt 颜色名解析的常量子集；解析失败返回 false 保持默认色）。 */
static bool xtd_parseColor(const char* s, uint32_t* out)
{
    static const struct XTDNamedColor
    {
        const char* name;
        uint32_t argb;
    } named[] = {
        { "black",   0xFF000000u }, { "white",   0xFFFFFFFFu },
        { "red",     0xFFFF0000u }, { "green",   0xFF008000u },
        { "blue",    0xFF0000FFu }, { "yellow",  0xFFFFFF00u },
        { "cyan",    0xFF00FFFFu }, { "magenta", 0xFFFF00FFu },
        { "gray",    0xFF808080u }, { "grey",    0xFF808080u },
        { "orange",  0xFFFFA500u }, { "purple",  0xFF800080u }
    };
    int i;
    if (!s || !s[0] || !out) return false;
    for (i = 0; i < (int)(sizeof(named) / sizeof(named[0])); ++i) {
        if (xtd_ieqStr(s, named[i].name)) {
            *out = named[i].argb;
            return true;
        }
    }
    /* [B4A 2026-12-07] rgba(r,g,b,a)：导出侧 alpha≠0xFF 的底色格式
       （qtextdocument.cpp:2367-2390），此前无此分支 ⇒ 带 alpha 的底色
       经 setHtml→toHtml→setHtml 丢失（底色变 0/默认）。 */
    if (xtd_parseRgba(s, out)) return true;
    if (*s == '#') {
        uint32_t r = 0, g = 0, b = 0;
        const char* hx = s + 1;
        int n = 0;
        while (n < 6 && hx[n]) {
            int d;
            char c = hx[n];
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else break;
            if (n < 2) r = r * 16 + (uint32_t)d;
            else if (n < 4) g = g * 16 + (uint32_t)d;
            else b = b * 16 + (uint32_t)d;
            ++n;
        }
        if (n == 6) {
            *out = 0xFF000000u | (r << 16) | (g << 8) | b;
            return true;
        }
        if (n == 3) {
            /* #RGB 短格式：半字节展开（对标 HTML 颜色简写）。 */
            r = (r << 4) | r;
            g = (g << 4) | g;
            b = (b << 4) | b;
            *out = 0xFF000000u | (r << 16) | (g << 8) | b;
            return true;
        }
    }
    return false;
}

/** @brief <font size> 值应用：1-7 查表（对标 Qt HTML 字号梯度）；带
 *         +/- 号为相对调整（以当前字号在表中的就近档位为基准）；超出
 *         1-7 的纯数字按磅值直接承载（与 toHtml 导出口径互逆）。 */
static void xtd_applyFontSize(XTDCharFormat* fmt, const char* val)
{
    const char* q = val;
    int n = 0;
    int sign = 0;
    int i;
    if (!fmt || !val || !val[0]) return;
    if (*q == '+') { sign = 1; ++q; }
    else if (*q == '-') { sign = -1; ++q; }
    while (*q >= '0' && *q <= '9') {
        n = n * 10 + (*q - '0');
        ++q;
    }
    if (q == val || (sign != 0 && q == val + 1)) return; /* 无数字。 */
    if (sign != 0) {
        int base = 0;
        i = 0;
        for (i = 0; i < 7; ++i) {
            if (xtd_fontSizeTable[i] <= fmt->fontPointSize) base = i;
        }
        i = base + sign * n;
        if (i < 0) i = 0;
        if (i > 6) i = 6;
        fmt->fontPointSize = xtd_fontSizeTable[i];
    } else if (n >= 1 && n <= 7) {
        fmt->fontPointSize = xtd_fontSizeTable[n - 1];
    } else {
        if (n < 1) n = 1;
        if (n > 96) n = 96;
        fmt->fontPointSize = n;
    }
}

/** @brief align 属性词映射（对标 Qt::Alignment 数值承载：Left=1/
 *         Right=2/HCenter=4/Justify=8）。 */
static int xtd_parseAlign(const char* val)
{
    if (!val || !val[0]) return 0;
    if (xtd_ieqStr(val, "center") || xtd_ieqStr(val, "middle"))
        return (int)XTDAlignment_HCenter;
    if (xtd_ieqStr(val, "right")) return (int)XTDAlignment_Right;
    if (xtd_ieqStr(val, "justify")) return (int)XTDAlignment_Justify;
    return (int)XTDAlignment_Left;
}

/**
 * @brief  `<ul type>`/`<ol type>` 属性值 → XTDListStyle。
 * @details 逐值照 Qt QTextHtmlParser::applyAttributes 的 Html_ol/Html_ul
 *          分支（qtexthtmlparser.cpp:1720-1744）：先按单字符罗马/字母档
 *          精确匹配（1/a/A/i/I），再转小写匹配 square/disc/circle/none。
 *          **未匹配返回 false 且不改 style**——Qt 同款（缺分支即保持该
 *          标签的缺省 Disc/Decimal，而不是落 Undefined）。
 * @param val 属性值（UTF-8，大小写敏感——'a' 与 'A' 是两个档）。
 * @param style [out] 命中的 XTDListStyle。
 * @return 命中返回 true；未识别返回 false。
 */
static bool xtd_parseListType(const char* val, int* style)
{
    if (!val || !val[0] || !style) return false;
    if (val[1] == '\0') {
        switch (val[0]) {
        case '1': *style = (int)XTDListStyle_Decimal; return true;
        case 'a': *style = (int)XTDListStyle_LowerAlpha; return true;
        case 'A': *style = (int)XTDListStyle_UpperAlpha; return true;
        case 'i': *style = (int)XTDListStyle_LowerRoman; return true;
        case 'I': *style = (int)XTDListStyle_UpperRoman; return true;
        default: break;
        }
    }
    if (xtd_ieqStr(val, "square")) {
        *style = (int)XTDListStyle_Square;
        return true;
    }
    if (xtd_ieqStr(val, "disc")) {
        *style = (int)XTDListStyle_Disc;
        return true;
    }
    if (xtd_ieqStr(val, "circle")) {
        *style = (int)XTDListStyle_Circle;
        return true;
    }
    if (xtd_ieqStr(val, "none")) {
        *style = (int)XTDListStyle_Undefined; /* Qt ListStyleUndefined。 */
        return true;
    }
    return false;
}

/**
 * @brief  整数属性解析（对标 Qt setIntAttribute / QString::toInt 的宽松口
 *         径：允许前后空白与正负号，非数字尾部截断，全无数字回落 def）。
 * @param val 属性值串（UTF-8）。
 * @param def 无有效数字时的回落值。
 * @return 解析值。
 */
static int xtd_parseIntAttr(const char* val, int def)
{
    const char* s = val;
    int sign = 1;
    long v = 0;
    int digits = 0;
    if (!s) return def;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    if (*s == '+' || *s == '-') {
        if (*s == '-') sign = -1;
        ++s;
    }
    while (*s >= '0' && *s <= '9') {
        if (v < 214748364L) v = v * 10 + (*s - '0');
        ++s;
        ++digits;
    }
    if (digits == 0) return def;
    v *= sign;
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    return (int)v;
}

/** @brief 向当前块追加 len 字节（ASCII 时 len=1；UTF-8 多字节序列须
 *         整序列写入——XString 的 UTF-8 流转换对单字节残序列拒收）：
 *         同格式并入末片段；格式变化新建片段；末片段为图片片段时不可
 *         并入（文本新开片段——图片是原子承载）；片段槽满时一律并入
 *         末片段（含尾片段为图片的情形——格式差异与图片原子性丢弃、
 *         文本不丢——子集边界）。 */
static void xtd_appendSpan(XTextDocument* self, int blockIdx,
                           const char* s, int len,
                           const XTDCharFormat* cur)
{
    XTDBlock* blk;
    int fi;
    if (!self || !self->m_blocks || blockIdx < 0 ||
        blockIdx >= XTD_MAX_BLOCKS || len <= 0)
        return;
    xtd_ensureCapacity(self, blockIdx + 1);
    if (blockIdx >= self->m_capacity) return; /* 扩容失败：截断。 */
    if (blockIdx >= self->m_blockCount) self->m_blockCount = blockIdx + 1;
    blk = &self->m_blocks[blockIdx];
    fi = blk->fragmentCount;
    if (fi < 0) fi = 0; /* 防御边界：脏负计数钳回合法区，防负下标越界。 */
    if (fi >= XTD_MAX_FRAGMENTS_PER_BLOCK) {
        /* P0 根因修复（钳位）：旧实现池满且尾片段为图片时绕过合并分支
         * 直落新建片段分支，&blk->fragments[fi]（= fragmentCount 标量区
         * 起点）被 XMemset/formatAssign 越界写覆写，并置
         * fragmentCount=fi+1 级联越界；触发链：256 块上限致
         * advanceBlock 拒绝推进后同块继续追加。对标同文件
         * addFragment/insertImage 的池满钳位：满池不再新建片段，一律
         * 并入末片段保文本不丢（图片片段 text 本为空串，并入即顺延
         * 追加）。 */
        XTDFragment* pf =
            &blk->fragments[XTD_MAX_FRAGMENTS_PER_BLOCK - 1];
        if (!pf->text) pf->text = XString_create();
        if (pf->text) XString_append_with_length_utf8(pf->text, s, (size_t)len);
        return;
    }
    if (fi > 0 && !blk->fragments[fi - 1].image &&
        xtd_formatEqual(&blk->fragments[fi - 1].fmt, cur)) {
        XTDFragment* pf = &blk->fragments[fi - 1];
        if (!pf->text) pf->text = XString_create();
        if (pf->text) XString_append_with_length_utf8(pf->text, s, (size_t)len);
        return;
    }
    {
        /* 新建片段分支：fi < XTD_MAX_FRAGMENTS_PER_BLOCK 由上方钳位保证。 */
        XTDFragment* nf = &blk->fragments[fi];
        XMemset(nf, 0, sizeof(XTDFragment));
        nf->m_fmtPoolIndex = -1; /* 未入池哨兵（池索引 0 起） */
        xtd_formatAssign(&nf->fmt, cur);
        nf->text = XString_create();
        if (nf->text) XString_append_with_length_utf8(nf->text, s, (size_t)len);
        blk->fragmentCount = fi + 1;
        xtd_fragPoolSync(self, blockIdx, fi); /* 影子池登记 */
    }
}

/** @brief 向当前块追加一个 ASCII 字节（xtd_appendSpan 的单字节形态）。 */
static void xtd_appendByte(XTextDocument* self, int blockIdx, char ch,
                           const XTDCharFormat* cur)
{
    xtd_appendSpan(self, blockIdx, &ch, 1, cur);
}

/** @brief p 处一个 UTF-8 序列的字节长度（前导字节定长；残序列/游离
 *         续字节按 1 处理——XString 校验拒收后丢弃，与既有口径一致）；
 *         序列越过多字节尾则截到 NUL 为止。 */
static int xtd_utf8SeqLen(const char* p)
{
    unsigned char c = (unsigned char)p[0];
    int seq = 1;
    if (c >= 0xC2 && c < 0xE0) seq = 2;
    else if (c >= 0xE0 && c < 0xF0) seq = 3;
    else if (c >= 0xF0 && c < 0xF5) seq = 4;
    while (seq > 1 && p[seq - 1] == '\0') --seq;
    return seq;
}

/** @brief 提交源空白折叠产生的待定空格：块级边界（文档起始/块级标签
 *         之后）的行首空白整段剥离，其余折叠为单个空格；随后清除块
 *         起始态，后续空格按词间隔保留。对标 QTextHtmlParser 的空白
 *         处理子集（连续空白折叠 + 块界换行剥离）；<pre> 内容区的空白
 *         保真由解析主循环的 inPre 分支逐字节直载，不经过本折叠路径。 */
static void xtd_flushPendingSpace(XTextDocument* self, int blockIdx,
                                  const XTDCharFormat* cur,
                                  bool* pendingSpace, bool* atBlockStart)
{
    if (*pendingSpace) {
        if (!*atBlockStart)
            xtd_appendByte(self, blockIdx, ' ', cur);
        *pendingSpace = false;
    }
    *atBlockStart = false;
}

/** @brief 另起新块（容量钳位；容量不足时保持原块不换——子集边界）。 */
static void xtd_advanceBlock(XTextDocument* self, int* blockIdx,
                             int alignment, int headingLevel,
                             bool listItem, bool ordered)
{
    if (!self || !blockIdx || !self->m_blocks) return;
    if (*blockIdx + 1 >= XTD_MAX_BLOCKS) return;
    xtd_ensureCapacity(self, *blockIdx + 2);
    if (*blockIdx + 1 >= self->m_capacity) return; /* 扩容失败。 */
    (*blockIdx)++;
    if (*blockIdx >= self->m_blockCount) self->m_blockCount = *blockIdx + 1;
    XMemset(&self->m_blocks[*blockIdx], 0, sizeof(XTDBlock));
    self->m_blocks[*blockIdx].alignment = alignment;
    self->m_blocks[*blockIdx].headingLevel = headingLevel;
    self->m_blocks[*blockIdx].isListItem = listItem;
    self->m_blocks[*blockIdx].isOrdered = ordered;
}

/** @brief [返修-B9 2026-12-09] 格内标题帧记录上限（格内 h1-h6 嵌套层数；
 *         超出按「未记录」处理——该 `</hN>` 不动内联栈，与格外游离闭合
 *         同口径，宁可少弹不误弹）。 */
#define XTD_CELL_HEADING_MAX 8

/** @brief h1-h6 标签名识别：命中返回级别 1-6，否则 0。 */
static int xtd_headingName(const char* p)
{
    static const char* const names[6] = { "h1", "h2", "h3", "h4", "h5", "h6" };
    int i;
    for (i = 0; i < 6; ++i) {
        if (xtd_nameAt(p, names[i])) return i + 1;
    }
    return 0;
}

/** @brief [B9/SP-04 2026-12-08] 标题的**字符级**字号分级（格内 <hN> 用；
 *         格外标题走块级 headingLevel + 渲染层千分比缩放，不走这里）。
 *  @details Qt 给 h1-h5 注入 font-weight:bold 与 font-size 关键字
 *           XXLarge/XLarge/Large/Medium/Small（qtexthtmlparser.cpp:
 *           2086-2119），QCss 关键字换算 FontSizeAdjustment 步进
 *           +3/+2/+1/0/-1（qcssparser.cpp:1136-1140），以
 *           FontSizeAdjustment 属性落在字符格式（qtexthtmlparser.cpp:
 *           1510-1511）；步进按标准字号表（本层 xtd_fontSizeTable 同表
 *           {8,10,12,14,18,24,36}）以 medium=12pt 档换算 ⇒
 *           h1=24 / h2=18 / h3=14 / h4=不变 / h5=10；h6 无 font-size
 *           声明（:2112-2119 的 case 表无 h6 ⇒ default break）⇒ 只加粗。
 *           调用方（格内标题分支）先压内联栈再改 ⇒ </hN> 弹栈成域回收。 */
static void xtd_applyHeadingCharGrade(XTDCharFormat* cur, int level)
{
    /* h1..h6 的目标磅值；0 = 不改字号（h4=medium 档即正文缺省、
     * h6 无 font-size 声明）。 */
    static const int headingPt[6] = { 24, 18, 14, 0, 10, 0 };
    if (!cur || level < 1 || level > 6) return;
    cur->bold = true;
    if (headingPt[level - 1] > 0)
        cur->fontPointSize = (uint16_t)headingPt[level - 1];
}

/** @brief 开启内联标签：栈未满压栈（浅拷贝：标量复制+对象指针共享）后
 *         由调用方应用变更；栈满先**倍增扩容**（初容 16 → 顶 128，
 *         [B9/SP-04 2026-12-08]），超顶/扩容失败则溢出计数（标签整体
 *         忽略，闭合时按溢出计数平衡丢弃；解析收尾统一打日志）。
 *  @param stack 栈缓冲指针（堆，可随扩容搬迁——调用方持有的是本指针
 *         的宿主变量，别名扫描等后续使用点自动拿到新缓冲）。 */
static bool xtd_openInline(XTDCharFormat** stack, int* cap, XTDCharFormat* cur,
                           int* depth, int* overflow, int* overflowTotal)
{
    if (!stack || !cap || !cur || !depth || !overflow || !overflowTotal)
        return false;
    if (*depth >= *cap) {
        /* [B9/SP-04] 倍增扩容：初容 16，每次 ×2，顶格 128。 */
        int newCap = (*cap > 0) ? (*cap * 2) : XTD_INLINE_STACK_MIN;
        XTDCharFormat* grown;
        if (newCap > XTD_INLINE_STACK_MAX) {
            /* overflow 计数服务「平衡闭合丢弃」；overflowTotal 只增不减，
             * 供解析收尾判定「本次解析发生过溢出」并打日志（平衡闭合会把
             * overflow 归零，不能拿它当留痕）。 */
            (*overflow)++;
            (*overflowTotal)++;
            return false;
        }
        grown = (XTDCharFormat*)XRealloc_System(
            *stack, sizeof(XTDCharFormat) * (size_t)newCap);
        if (!grown) {
            (*overflow)++; /* 扩容失败：本标签按溢出处理（原栈仍有效）。 */
            (*overflowTotal)++;
            return false;
        }
        *stack = grown;
        *cap = newCap;
    }
    (*stack)[(*depth)++] = *cur;
    return true;
}

/** @brief 闭合内联标签：溢出优先消耗；否则弹栈恢复整个格式状态。
 *         <a> 新建的 href 对象在恢复点释放（片段已深拷贝，不受影响）；
 *         [GAP-03/04] CSS font-family 在 span 内新建的字族对象同样在
 *         恢复点释放——仅当它不再被任何剩余栈条目别名引用时（同 </pre>
 *         的别名扫描口径，宁漏不悬）。弹栈恢复的指针若与当前相同则不
 *         释放（别名共享，避免双 freeing）。 */
static void xtd_closeInline(XTDCharFormat* cur, XTDCharFormat* stack,
                            int* depth, int* overflow)
{
    XTDCharFormat top;
    if (!cur || !stack || !depth || !overflow) return;
    if (*overflow > 0) {
        (*overflow)--;
        return;
    }
    if (*depth <= 0) return;
    top = stack[--(*depth)];
    if (cur->anchorHref != top.anchorHref && cur->anchorHref)
        XClassDelete(cur->anchorHref);
    if (cur->fontFamily && cur->fontFamily != top.fontFamily) {
        int si;
        bool aliased = false;
        for (si = 0; si < *depth; ++si) {
            if (stack[si].fontFamily == cur->fontFamily) {
                aliased = true;
                break;
            }
        }
        if (!aliased) XClassDelete(cur->fontFamily);
    }
    *cur = top;
}

/** @brief [返修-B9 2026-12-09] 单元格作用域收口：把内联格式栈弹回开格
 *         时的栈深。
 *  @details Qt 的 parseCloseTag 命中 `td`/`th`/`tr`/`table` 节点后
 *           `newNode(at(p).parent)`（qtexthtmlparser.cpp:707-737）——
 *           该格内开过的**所有**子节点（含未闭合的 b/span/hN）随格关闭
 *           一并结束；旧实现只按单个 bool 弹一层标题帧，泄漏的内联帧会
 *           让后续 `</b>`/`</td>` 弹错层，把标题字号/粗体串到后面的文本
 *           甚至下一个单元格（复核探针实锅）。本函数按栈深收口，未闭合
 *           的内联帧一律随格结束。
 *  @param baseDepth 开格时的内联栈深（<0 = 不在格内，无操作）。
 *  @note 溢出计数优先消耗（与逐标签闭合同口径）；循环每步必减
 *        depth 或 overflow，二者均有限 ⇒ 不会死循环。 */
static void xtd_closeCellScope(XTDCharFormat* cur, XTDCharFormat* stack,
                               int* depth, int* overflow, int baseDepth)
{
    if (!cur || !stack || !depth || !overflow || baseDepth < 0) return;
    while (*depth > baseDepth) xtd_closeInline(cur, stack, depth, overflow);
}

/** @brief 文档起始的空首块占用（对标 Qt：文档起始的 <p>/<li> 直接使用
 *         首个空块，不产生前置空行；返回 true 表示已占用，调用方不再
 *         另起新块）。 */
static bool xtd_claimStartBlock(XTextDocument* self, int* blockIdx,
                                int alignment, int headingLevel,
                                bool listItem, bool ordered,
                                bool* startClaimed)
{
    if (!self || !self->m_blocks || !blockIdx || !startClaimed) return false;
    if (*startClaimed || *blockIdx != 0 || self->m_blockCount <= 0 ||
        self->m_capacity <= 0)
        return false;
    if (self->m_blocks[0].fragmentCount != 0 ||
        self->m_blocks[0].headingLevel != 0 || self->m_blocks[0].isListItem)
        return false;
    self->m_blocks[0].alignment = alignment;
    self->m_blocks[0].headingLevel = headingLevel;
    self->m_blocks[0].isListItem = listItem;
    self->m_blocks[0].isOrdered = ordered;
    *startClaimed = true;
    (void)blockIdx;
    return true;
}

/** @brief [GAP-03/04] HTML 表格单元格建块：另起新块 + 注册进表格容器。
 *  @details 一单元格一块（对齐 Markdown 导入与 Qt 落盘形态）。新块经
 *           xtd_advanceBlock 顺序创建，再由 XTextDocument_setBlockTableItem
 *           按行优先连续注册（相邻格自动并入上一格所在表 / 扩展网格）；
 *           块位 isTable/tableRow/tableCol 由容器写出的派生镜像消费。
 *           @see XTextDocument_setBlockTableItem 的单源纪律。
 *  @return 新单元格块下标（越界/容量不足返回 -1）。 */
static int xtd_htmlOpenCell(XTextDocument* self, int* blockIdx,
                            int row, int col, int alignment)
{
    if (!self || !blockIdx) return -1;
    xtd_advanceBlock(self, blockIdx, alignment, 0, false, false);
    if (*blockIdx < 0 || *blockIdx >= self->m_blockCount ||
        *blockIdx >= self->m_capacity)
        return -1;
    XTextDocument_setBlockTableItem(self, *blockIdx, row, col);
    return *blockIdx;
}

/** @brief [SP-04 leftover C 2026-12-05 复核] 单元格内的**块级边界**并入：
 *         一格一块模型下不能另起块。
 *  @details 本层 XTDTableCell 只有单个 blockIndex（块=格），而 Qt 允许
 *           一个单元格承载多个子块（qtextdocumentfragment.cpp:1057 起
 *           `td 内块建在 cell 里`）⇒ 单元格内所有块级标签（p/div/br/
 *           h1-6/pre/hr/li）只能把内容并入**当前格块**；否则新块不属于
 *           任何单元格 ⇒ 相邻格判据断裂、整张表被拆成每格一张表，表属性
 *           与格文本一并丢失（复核实锅：`<td>a<br>b</td>` ⇒ 2 张表、
 *           cell00="a"、父表 2/3/5 属性丢失）。
 *  @param separator true=原块边界需要词间隔（标题/列表项/hr/格内段落）
 *                   ⇒ 格块已有文本时先补一个空格（块内无换行字符：
 *                   '\n' 是块分隔符，不能进片段文本）。
 *  @note  [B9/SP-04 2026-12-08 登记收口] 格内块级标签的承载现状：
 *         - `<br>`：**已改真软换行**（U+2028 进格块文本，Qt 同字符
 *           口径；不再走本 helper 的空格并入——见解析 br 分支）；
 *         - `<h1>-<h6>`：压内联栈 + 字符级字号分级（xtd_applyHeadingCharGrade）
 *           + 对齐仍落格块；
 *         - `<pre>`/`<hr>`/`<li>`：维持空格并入的**有界降级，只登记**
 *           （pre 的空白保真在格内仍由 inPre 分支逐字节直载；hr 的
 *           块位/绘制与 li 的标记缩进需要格内子块承载，模型外，
 *           台账 SP-04 leftover 继续）；
 *         - `<p>`/`<div>`：文本并格块 + 对齐/盒面三属性落格块。 */
static void xtd_htmlCellMergeBlockStart(XTextDocument* self, int blockIdx,
                                        XTDCharFormat* cur, bool separator)
{
    if (!self || !cur || blockIdx < 0 || blockIdx >= self->m_blockCount) return;
    if (separator) {
        const XTDBlock* blk = &self->m_blocks[blockIdx];
        if (blk->fragmentCount > 0 && xtd_blockCharCount(blk) > 0)
            xtd_appendByte(self, blockIdx, ' ', cur);
    }
}

/* ===== [SP-04 2026-12-05] HTML 表格基础属性（有界对齐 Qt 6.8） =====
 * 依据：qtexthtmlparser.cpp:1778-1834（Html_th/Html_td 的 bgcolor/
 * rowspan/colspan、Html_tr 的 bgcolor、Html_table 的
 * border/cellspacing/cellpadding）与 qtextdocumentfragment.cpp:992-1002
 * （表格式落 QTextTableFormat）、:1102-1114（单元格背景/继承）。
 * 子集边界：width/height/bordercolor/background/`<table bgcolor>`/valign
 * 在 XTDTable/XTDTableCell 无对应槽位（无宽高、无垂直对齐、无表背景）
 * ⇒ 不落值，登记残余；其中 `<table bgcolor>` 是**表帧背景**，本层不
 * 近似成单元格底色（Qt 6.8.0 探针 cell.format().background() 为空）。
 * borderCollapse：Qt QTextHtmlParserNode 缺省 borderCollapse=false，
 * importer 无条件 setBorderCollapse(node.borderCollapse)
 * （qtextdocumentfragment.cpp:1002）；`style="border-collapse:collapse"`
 * 经 QTextHtmlParser 的 CSS 声明落到 node.borderCollapse
 * （qtexthtmlparser.cpp:1246-1248 → qcssparser.cpp:1850-1856 只认单值
 * "collapse"）。本层同步：`<table style>` 的 border-collapse 声明由
 * xtd_parseHtml 先取出（xtd_styleValue），再经本函数落容器。
 * 属性缺省按 Qt 6.8.0 offscreen 探针（/tmp/qt68_html_probe，本批实测）：
 * 无属性 `<table>` ⇒ border=0、cellSpacing=2、cellPadding=0、align=0。 */

/** @brief 表级格式落到 XTDTable（border/spacing/padding/alignment/
 *         borderCollapse）。
 *  @details 直接写容器字段后同步块镜像位；调用点处于导入路径且已
 *           xtd_editBeforeChange（单步撤销口径同 setBlockTableItem）。
 *  @param collapse `<table style>` 的 border-collapse 是否为 collapse
 *                  （无声明/separate ⇒ false；Qt node 缺省 false 同口径）。 */
static void xtd_htmlTableApplyFormat(XTextDocument* self, int tableIndex,
                                     int border, int cellSpacing,
                                     int cellPadding, int alignment,
                                     bool collapse)
{
    XTDTable* t;
    if (!self || tableIndex < 0 || tableIndex >= self->m_tableCount) return;
    t = &self->m_tables[tableIndex];
    t->border = border;
    t->cellSpacing = cellSpacing;
    t->cellPadding = cellPadding;
    t->alignment = alignment;
    /* 导入侧 collapse 以解析结果为准（缺省 false）；容器缺省 true 必须
     * 改回 node 值，否则渲染层 `if (collapse) spacing=0` 会吞掉
     * cellspacing（Qt 的 node 缺省同样是 false，见上）。 */
    t->borderCollapse = collapse;
    xtd_tableSyncBits(self, t);
}

/** @brief 手工网格放置一个单元格（含 span 的表格；越过
 *         setBlockTableItem 的「相邻格自动并入」判据——span 留下的列
 *         空洞会让相邻判据失败并拆表）。
 *  @details 容器不存在时用 xtd_tableAdd 建网格并把槽位清成 -1；目标
 *           位置经 xtd_tableResizeGrid 扩展后落块下标与跨度。
 *  @return true=已落位；false=分配/扩容失败（调用方降级为普通单元格）。 */
static bool xtd_htmlTablePlaceCell(XTextDocument* self, int* tableIndex,
                                   int blockIndex, int row, int col,
                                   int rowSpan, int colSpan)
{
    XTDTable* t;
    int i;
    int n;
    if (!self || !tableIndex) return false;
    if (row < 0) row = 0;
    if (col < 0) col = 0;
    if (row > XTD_MAX_TABLE_ROWS - 1) row = XTD_MAX_TABLE_ROWS - 1;
    if (col > XTD_MAX_TABLE_ROWS - 1) col = XTD_MAX_TABLE_ROWS - 1;
    if (*tableIndex < 0) {
        int ti = xtd_tableAdd(self, row + 1, col + 1, 0);
        if (ti < 0) return false;
        t = &self->m_tables[ti];
        n = t->rows * t->columns;
        for (i = 0; i < n; ++i) t->cells[i].blockIndex = -1;
        *tableIndex = ti;
    }
    t = &self->m_tables[*tableIndex];
    {
        /* 只扩不缩：目标位置只需 row+1/col+1，但另一维必须保持现网格
         * （否则列/行游标推进到较小的另一维会把已落格的列整列裁掉）。 */
        int nr = row + 1 > t->rows ? row + 1 : t->rows;
        int nc = col + 1 > t->columns ? col + 1 : t->columns;
        if (!xtd_tableResizeGrid(t, nr, nc)) return false;
    }
    t->cells[row * t->columns + col].blockIndex = blockIndex;
    t->cells[row * t->columns + col].continued = 0;
    t->cells[row * t->columns + col].rowSpan = rowSpan > 1 ? rowSpan : 0;
    t->cells[row * t->columns + col].columnSpan = colSpan > 1 ? colSpan : 0;
    xtd_tableSyncBits(self, t);
    return true;
}

/** @brief 标记跨度覆盖格为 continued（无承载块、渲染跳过）。
 *  @details 网格先扩到跨度覆盖的右下角（rowspan 可跨尚未出现的行，
 *           收口 xtd_htmlTableFinalize 再按实际 <tr> 行数回缩）；已有
 *           真实块的槽位不覆盖（防御：列游标错位时宁保留数据）。
 *  @return false=网格扩容失败（预算/分配）——调用方必须回滚主格跨度，
 *          否则会留下「有跨度、覆盖格未标 continued」的错位结构。 */
static bool xtd_htmlTableMarkSpan(XTextDocument* self, int tableIndex,
                                  int row, int col, int rowSpan, int colSpan)
{
    XTDTable* t;
    int r;
    int c;
    if (!self || tableIndex < 0 || tableIndex >= self->m_tableCount)
        return false;
    t = &self->m_tables[tableIndex];
    {
        int nr = row + rowSpan > t->rows ? row + rowSpan : t->rows;
        int nc = col + colSpan > t->columns ? col + colSpan : t->columns;
        if (!xtd_tableResizeGrid(t, nr, nc)) return false;
    }
    for (r = row; r < row + rowSpan; ++r) {
        for (c = col; c < col + colSpan; ++c) {
            XTDTableCell* cell;
            if (r == row && c == col) continue;
            cell = &t->cells[r * t->columns + c];
            if (cell->blockIndex >= 0) continue;
            cell->blockIndex = -1;
            cell->rowSpan = 0;
            cell->columnSpan = 0;
            cell->continued = 1;
        }
    }
    xtd_tableSyncBits(self, t);
    return true;
}

/** @brief 跨度钳制：≥1；行列不超过镜像位宽；网格乘积不超块预算
 *         （XTD_MAX_BLOCKS；与 xtd_tableAdd/xtd_tableResizeGrid 同口径）。 */
static void xtd_htmlClampSpan(int row, int col, int* rowSpan, int* colSpan)
{
    if (!rowSpan || !colSpan) return;
    if (*rowSpan < 1) *rowSpan = 1;
    if (*colSpan < 1) *colSpan = 1;
    if (row < 0) row = 0;
    if (col < 0) col = 0;
    if (row + *rowSpan > XTD_MAX_TABLE_ROWS)
        *rowSpan = XTD_MAX_TABLE_ROWS - row;
    if (col + *colSpan > XTD_MAX_TABLE_ROWS)
        *colSpan = XTD_MAX_TABLE_ROWS - col;
    if (*rowSpan < 1) *rowSpan = 1;
    if (*colSpan < 1) *colSpan = 1;
    while (*rowSpan > 1 &&
           (row + *rowSpan) * (col + *colSpan) > XTD_MAX_BLOCKS)
        --(*rowSpan);
    while (*colSpan > 1 &&
           (row + *rowSpan) * (col + *colSpan) > XTD_MAX_BLOCKS)
        --(*colSpan);
}

/** @brief 表格收口：按实际 <tr> 行数钳制跨度并重建 continued 标记。
 *  @details Qt 6.8 的 HTML 导入先按实际 <tr> 数建 effectiveRow 行
 *           （qtextdocumentfragment.cpp:982 `table.rows = effectiveRow`），
 *           再 mergeCells（同文件 :1046-1049）⇒ 越界 rowspan 在合并时被
 *           钳到表边界。本机 Qt 6.8.0 offscreen 探针（/tmp/qt68_html_probe）
 *           实测：`<table><tr><td rowspan="5">A</td></tr></table>` ⇒
 *           rows=1、rs=1；`rowspan=3` 且实 2 行 ⇒ rows=2、rs=2；主格在第 2
 *           行、实 3 行 ⇒ rows=3、rs=2。本层网格在解析期按跨度即时扩展
 *           （rowspan 可跨尚未出现的行），收口时回缩到实际行数、把主格
 *           跨度钳到剩余行/列，并**重建** continued——预算/分配半途失败
 *           时也不留「有跨度无覆盖格」的错位结构。
 *  @param rowsLimit 实际 <tr> 行数；0=无 <tr>（裸单元格降级路径，不钳行）。 */
static void xtd_htmlTableFinalize(XTextDocument* self, int tableIndex,
                                  int rowsLimit)
{
    XTDTable* t;
    int r;
    int c;
    if (!self || tableIndex < 0 || tableIndex >= self->m_tableCount) return;
    t = &self->m_tables[tableIndex];
    if (rowsLimit > 0 && rowsLimit < t->rows) {
        /* 先钳主格行跨（缩格会丢弃尾行槽位），再缩网格。 */
        for (r = 0; r < rowsLimit; ++r) {
            for (c = 0; c < t->columns; ++c) {
                XTDTableCell* cell = &t->cells[r * t->columns + c];
                int remain;
                if (cell->blockIndex < 0) continue;
                remain = rowsLimit - r;
                if (cell->rowSpan > remain) cell->rowSpan = remain;
            }
        }
        if (!xtd_tableResizeGrid(t, rowsLimit, t->columns)) {
            /* 缩容分配失败（OOM）：行优先布局只砍尾行、不移动列 ⇒ 直接
             * 截行仍是自洽结构（尾行内存随容器整体释放，不悬垂）。 */
            t->rows = rowsLimit;
        }
    }
    /* 统一钳制（行/列都夹到网格边界；1 归一为 0=未设，读侧按 1 解）。 */
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < t->columns; ++c) {
            XTDTableCell* cell = &t->cells[r * t->columns + c];
            int rs;
            int cs;
            if (cell->blockIndex < 0) {
                cell->continued = 0;
                continue;
            }
            rs = cell->rowSpan > 0 ? cell->rowSpan : 1;
            cs = cell->columnSpan > 0 ? cell->columnSpan : 1;
            if (r + rs > t->rows) rs = t->rows - r;
            if (c + cs > t->columns) cs = t->columns - c;
            if (rs < 1) rs = 1;
            if (cs < 1) cs = 1;
            cell->rowSpan = rs > 1 ? rs : 0;
            cell->columnSpan = cs > 1 ? cs : 0;
        }
    }
    /* 重建 continued：先清空槽（上一循环已清），再按主格跨度标记覆盖位。 */
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < t->columns; ++c) {
            const XTDTableCell* master = &t->cells[r * t->columns + c];
            int rs;
            int cs;
            int rr;
            int cc;
            if (master->blockIndex < 0) continue;
            rs = master->rowSpan > 0 ? master->rowSpan : 1;
            cs = master->columnSpan > 0 ? master->columnSpan : 1;
            for (rr = r; rr < r + rs; ++rr) {
                for (cc = c; cc < c + cs; ++cc) {
                    XTDTableCell* covered;
                    if (rr == r && cc == c) continue;
                    covered = &t->cells[rr * t->columns + cc];
                    if (covered->blockIndex >= 0) continue;
                    covered->blockIndex = -1;
                    covered->rowSpan = 0;
                    covered->columnSpan = 0;
                    covered->continued = 1;
                }
            }
        }
    }
    xtd_tableSyncBits(self, t);
}

/* ---- [text-document 2026-11-29] HTML 解析子项：实体表 / 数字引用 / 字族 / 字号 ---- */

/** @brief HTML 命名实体表（**逐条对齐 Qt 6.8.3
 *         qtexthtmlparser.cpp:28-289 的 `entities[]`**，**258 条**（含 `AMP/LT/GT/QUOT`
 *         及小写四兄弟等 8 条十进制码点项）；同名值
 *         逐字相同）。
 *  @details Qt 表按名字 ASCII 升序 ⇒ 本表同样升序，二分查找。Qt 的
 *           数字引用另外把 0x80..0x9F 映射到 windows-1252 扩展字符
 *           （同文件 :320-…），见 xtd_htmlNumRef。 */
typedef struct XtdHtmlEntity
{
    const char* m_name;
    uint16_t m_code;
} XtdHtmlEntity;

static const XtdHtmlEntity xtd_htmlEntities[] = {
    { "AElig", 0x00c6 }, { "AMP", 38 }, { "Aacute", 0x00c1 },
    { "Acirc", 0x00c2 }, { "Agrave", 0x00c0 }, { "Alpha", 0x0391 },
    { "Aring", 0x00c5 }, { "Atilde", 0x00c3 }, { "Auml", 0x00c4 },
    { "Beta", 0x0392 }, { "Ccedil", 0x00c7 }, { "Chi", 0x03a7 },
    { "Dagger", 0x2021 }, { "Delta", 0x0394 }, { "ETH", 0x00d0 },
    { "Eacute", 0x00c9 }, { "Ecirc", 0x00ca }, { "Egrave", 0x00c8 },
    { "Epsilon", 0x0395 }, { "Eta", 0x0397 }, { "Euml", 0x00cb },
    { "GT", 62 }, { "Gamma", 0x0393 }, { "Iacute", 0x00cd },
    { "Icirc", 0x00ce }, { "Igrave", 0x00cc }, { "Iota", 0x0399 },
    { "Iuml", 0x00cf }, { "Kappa", 0x039a }, { "LT", 60 },
    { "Lambda", 0x039b }, { "Mu", 0x039c }, { "Ntilde", 0x00d1 },
    { "Nu", 0x039d }, { "OElig", 0x0152 }, { "Oacute", 0x00d3 },
    { "Ocirc", 0x00d4 }, { "Ograve", 0x00d2 }, { "Omega", 0x03a9 },
    { "Omicron", 0x039f }, { "Oslash", 0x00d8 }, { "Otilde", 0x00d5 },
    { "Ouml", 0x00d6 }, { "Phi", 0x03a6 }, { "Pi", 0x03a0 },
    { "Prime", 0x2033 }, { "Psi", 0x03a8 }, { "QUOT", 34 },
    { "Rho", 0x03a1 }, { "Scaron", 0x0160 }, { "Sigma", 0x03a3 },
    { "THORN", 0x00de }, { "Tau", 0x03a4 }, { "Theta", 0x0398 },
    { "Uacute", 0x00da }, { "Ucirc", 0x00db }, { "Ugrave", 0x00d9 },
    { "Upsilon", 0x03a5 }, { "Uuml", 0x00dc }, { "Xi", 0x039e },
    { "Yacute", 0x00dd }, { "Yuml", 0x0178 }, { "Zeta", 0x0396 },
    { "aacute", 0x00e1 }, { "acirc", 0x00e2 }, { "acute", 0x00b4 },
    { "aelig", 0x00e6 }, { "agrave", 0x00e0 }, { "alefsym", 0x2135 },
    { "alpha", 0x03b1 }, { "amp", 38 }, { "and", 0x22a5 },
    { "ang", 0x2220 }, { "apos", 0x0027 }, { "aring", 0x00e5 },
    { "asymp", 0x2248 }, { "atilde", 0x00e3 }, { "auml", 0x00e4 },
    { "bdquo", 0x201e }, { "beta", 0x03b2 }, { "brvbar", 0x00a6 },
    { "bull", 0x2022 }, { "cap", 0x2229 }, { "ccedil", 0x00e7 },
    { "cedil", 0x00b8 }, { "cent", 0x00a2 }, { "chi", 0x03c7 },
    { "circ", 0x02c6 }, { "clubs", 0x2663 }, { "cong", 0x2245 },
    { "copy", 0x00a9 }, { "crarr", 0x21b5 }, { "cup", 0x222a },
    { "curren", 0x00a4 }, { "dArr", 0x21d3 }, { "dagger", 0x2020 },
    { "darr", 0x2193 }, { "deg", 0x00b0 }, { "delta", 0x03b4 },
    { "diams", 0x2666 }, { "divide", 0x00f7 }, { "eacute", 0x00e9 },
    { "ecirc", 0x00ea }, { "egrave", 0x00e8 }, { "empty", 0x2205 },
    { "emsp", 0x2003 }, { "ensp", 0x2002 }, { "epsilon", 0x03b5 },
    { "equiv", 0x2261 }, { "eta", 0x03b7 }, { "eth", 0x00f0 },
    { "euml", 0x00eb }, { "euro", 0x20ac }, { "exist", 0x2203 },
    { "fnof", 0x0192 }, { "forall", 0x2200 }, { "frac12", 0x00bd },
    { "frac14", 0x00bc }, { "frac34", 0x00be }, { "frasl", 0x2044 },
    { "gamma", 0x03b3 }, { "ge", 0x2265 }, { "gt", 62 },
    { "hArr", 0x21d4 }, { "harr", 0x2194 }, { "hearts", 0x2665 },
    { "hellip", 0x2026 }, { "iacute", 0x00ed }, { "icirc", 0x00ee },
    { "iexcl", 0x00a1 }, { "igrave", 0x00ec }, { "image", 0x2111 },
    { "infin", 0x221e }, { "int", 0x222b }, { "iota", 0x03b9 },
    { "iquest", 0x00bf }, { "isin", 0x2208 }, { "iuml", 0x00ef },
    { "kappa", 0x03ba }, { "lArr", 0x21d0 }, { "lambda", 0x03bb },
    { "lang", 0x2329 }, { "laquo", 0x00ab }, { "larr", 0x2190 },
    { "lceil", 0x2308 }, { "ldquo", 0x201c }, { "le", 0x2264 },
    { "lfloor", 0x230a }, { "lowast", 0x2217 }, { "loz", 0x25ca },
    { "lrm", 0x200e }, { "lsaquo", 0x2039 }, { "lsquo", 0x2018 },
    { "lt", 60 }, { "macr", 0x00af }, { "mdash", 0x2014 },
    { "micro", 0x00b5 }, { "middot", 0x00b7 }, { "minus", 0x2212 },
    { "mu", 0x03bc }, { "nabla", 0x2207 }, { "nbsp", 0x00a0 },
    { "ndash", 0x2013 }, { "ne", 0x2260 }, { "ni", 0x220b },
    { "not", 0x00ac }, { "notin", 0x2209 }, { "nsub", 0x2284 },
    { "ntilde", 0x00f1 }, { "nu", 0x03bd }, { "oacute", 0x00f3 },
    { "ocirc", 0x00f4 }, { "oelig", 0x0153 }, { "ograve", 0x00f2 },
    { "oline", 0x203e }, { "omega", 0x03c9 }, { "omicron", 0x03bf },
    { "oplus", 0x2295 }, { "or", 0x22a6 }, { "ordf", 0x00aa },
    { "ordm", 0x00ba }, { "oslash", 0x00f8 }, { "otilde", 0x00f5 },
    { "otimes", 0x2297 }, { "ouml", 0x00f6 }, { "para", 0x00b6 },
    { "part", 0x2202 }, { "percnt", 0x0025 }, { "permil", 0x2030 },
    { "perp", 0x22a5 }, { "phi", 0x03c6 }, { "pi", 0x03c0 },
    { "piv", 0x03d6 }, { "plusmn", 0x00b1 }, { "pound", 0x00a3 },
    { "prime", 0x2032 }, { "prod", 0x220f }, { "prop", 0x221d },
    { "psi", 0x03c8 }, { "quot", 34 }, { "rArr", 0x21d2 },
    { "radic", 0x221a }, { "rang", 0x232a }, { "raquo", 0x00bb },
    { "rarr", 0x2192 }, { "rceil", 0x2309 }, { "rdquo", 0x201d },
    { "real", 0x211c }, { "reg", 0x00ae }, { "rfloor", 0x230b },
    { "rho", 0x03c1 }, { "rlm", 0x200f }, { "rsaquo", 0x203a },
    { "rsquo", 0x2019 }, { "sbquo", 0x201a }, { "scaron", 0x0161 },
    { "sdot", 0x22c5 }, { "sect", 0x00a7 }, { "shy", 0x00ad },
    { "sigma", 0x03c3 }, { "sigmaf", 0x03c2 }, { "sim", 0x223c },
    { "spades", 0x2660 }, { "sub", 0x2282 }, { "sube", 0x2286 },
    { "sum", 0x2211 }, { "sup", 0x2283 }, { "sup1", 0x00b9 },
    { "sup2", 0x00b2 }, { "sup3", 0x00b3 }, { "supe", 0x2287 },
    { "szlig", 0x00df }, { "tau", 0x03c4 }, { "there4", 0x2234 },
    { "theta", 0x03b8 }, { "thetasym", 0x03d1 }, { "thinsp", 0x2009 },
    { "thorn", 0x00fe }, { "tilde", 0x02dc }, { "times", 0x00d7 },
    { "trade", 0x2122 }, { "uArr", 0x21d1 }, { "uacute", 0x00fa },
    { "uarr", 0x2191 }, { "ucirc", 0x00fb }, { "ugrave", 0x00f9 },
    { "uml", 0x00a8 }, { "upsih", 0x03d2 }, { "upsilon", 0x03c5 },
    { "uuml", 0x00fc }, { "weierp", 0x2118 }, { "xi", 0x03be },
    { "yacute", 0x00fd }, { "yen", 0x00a5 }, { "yuml", 0x00ff },
    { "zeta", 0x03b6 }, { "zwj", 0x200d }, { "zwnj", 0x200c },
};

/** @brief 命名实体查表（大小写**敏感**：Qt `entities[]` 二分按 ASCII
 *         序，`&AMP;`/`&amp;` 都在表里但 `&Amp;` 不命中）。
 *  @param name 实体名（不含 `&`/`;`）。
 *  @param len 名字长度。
 *  @param out 命中写入码点。
 *  @return 命中 true。 */
static bool xtd_htmlEntityLookup(const char* name, int len, uint32_t* out)
{
    int lo = 0;
    int hi = (int)(sizeof(xtd_htmlEntities) / sizeof(xtd_htmlEntities[0])) - 1;
    if (!name || len <= 0 || !out) return false;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int cmp = XStrncmp(xtd_htmlEntities[mid].m_name, name, (size_t)len);
        int nlen;
        if (cmp == 0) {
            nlen = (int)XStrlen(xtd_htmlEntities[mid].m_name);
            if (nlen == len) {
                *out = xtd_htmlEntities[mid].m_code;
                return true;
            }
            cmp = (nlen < len) ? -1 : 1;
        }
        if (cmp < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return false;
}

/** @brief Qt 6.8.3 qtexthtmlparser.cpp 的 windows-1252 扩展映射表
 *         （0x80..0x9F ⇒ Unicode；Qt 数字引用专用）。 */
static const uint16_t xtd_htmlWin1252[0xA0 - 0x80] = {
    0x20ac, 0x0081, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008d, 0x017d, 0x008f,
    0x0090, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x009d, 0x017e, 0x0178
};

/** @brief 解析一个实体（`&` 之后）并把码点以 UTF-8 追加到当前块。
 *  @details 对齐 Qt `QTextHtmlParser::parseEntity`（qtexthtmlparser.cpp:
 *           768-793 / :795-822）：
 *           - 命名实体查 258 条表（大小写敏感）；
 *           - `&#NN;` 十进制 / `&#xHH;` 十六进制 ⇒ **任意码点**（>0xFFFF 走
 *             代理对，不再只认 ASCII——此前子集边界）；
 *           - 0x80..0x9F 按 windows-1252 表映射（Qt 同款）；
 *           - 名字长度上限 9（Qt `pos - recover > 9` 判失败）。
 *           未命中按字面 `&` 输出（Qt 同：`pos = recover; return "&"`）。
 *  @param p 指向 `&` 之后首字符。
 *  @return 消费到的源指针（未命中时返回 p 原位，调用方输出 '&' 并 ++p）。 */
static const char* xtd_htmlAppendEntity(XTextDocument* self, int blockIdx,
                                        const char* p,
                                        const XTDCharFormat* cur)
{
    const char* q = p;
    int len = 0;
    uint32_t cp = 0;
    unsigned char utf8[4];
    int n = 0;
    if (!self || !p) return p;
    while (*q && *q != ';' && len <= 9) {
        if (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') break;
        ++q;
        ++len;
    }
    if (!len || *q != ';') return p; /* 无 ';' 或过长 ⇒ 不当实体。 */
    if (p[0] == '#') {
        int base = 10;
        int digits = 0;
        uint32_t value = 0;
        const char* d = p + 1;
        if (*d == 'x' || *d == 'X') {
            base = 16;
            ++d;
        }
        while (d < q) {
            int digit;
            char c = *d;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (base == 16 && c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (base == 16 && c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else return p; /* 非法数字 ⇒ 字面量。 */
            value = value * (uint32_t)base + (uint32_t)digit;
            if (value > 0x10FFFFu) return p;
            ++digits;
            ++d;
        }
        if (!digits) return p;
        cp = value;
        if (cp >= 0x80u && cp < 0xA0u)
            cp = xtd_htmlWin1252[cp - 0x80u];
        if (cp == 0) cp = 0xFFFD; /* U+0000 不合法的文本节点内容。 */
    } else {
        if (!xtd_htmlEntityLookup(p, len, &cp)) return p;
    }
    /* UTF-8 编码（含 4 字节码点 ⇒ XString 内码落代理对）。 */
    if (cp < 0x80u) {
        utf8[n++] = (unsigned char)cp;
    } else if (cp < 0x800u) {
        utf8[n++] = (unsigned char)(0xC0u | (cp >> 6));
        utf8[n++] = (unsigned char)(0x80u | (cp & 0x3Fu));
    } else if (cp < 0x10000u) {
        utf8[n++] = (unsigned char)(0xE0u | (cp >> 12));
        utf8[n++] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        utf8[n++] = (unsigned char)(0x80u | (cp & 0x3Fu));
    } else {
        utf8[n++] = (unsigned char)(0xF0u | (cp >> 18));
        utf8[n++] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
        utf8[n++] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        utf8[n++] = (unsigned char)(0x80u | (cp & 0x3Fu));
    }
    xtd_appendSpan(self, blockIdx, (const char*)utf8, n, cur);
    return q + 1;
}

/** @brief 替换片段的字体族（堆串），并避免内联栈别名双释放。
 *  @details 与 xtd_applyCssFontFamily 的「别名防双释放」口径同源：旧串仍
 *           被内联栈条目共享时不释放（宁漏不悬）。 */
static void xtd_setFontFamilyName(XTDCharFormat* cur,
                                 const XTDCharFormat* stack, int depth,
                                 const char* name)
{
    XString* fam;
    int si;
    bool aliased = false;
    if (!cur || !name || !*name) return;
    fam = XString_create_utf8(name);
    if (!fam) return;
    if (cur->fontFamily && stack) {
        for (si = 0; si < depth; ++si) {
            if (stack[si].fontFamily == cur->fontFamily) {
                aliased = true;
                break;
            }
        }
    }
    if (cur->fontFamily && !aliased) XClassDelete(cur->fontFamily);
    cur->fontFamily = fam;
}

/** @brief 按倍率缩放片段字号（`<big>`/`<small>`；Qt：
 *         big=×1.2、small=×0.8，本机 Qt 6.8.0 探针 9pt ⇒ 10.8/7.2）。
 *  @param cur 当前字符格式（字号 0=未设 ⇒ 取文档缺省格式的字号，仍无则
 *         取 10pt 基线——本层渲染缺省 10 磅，见 XTextEdit 的 m_fontPointSize）。
 *  @param num/den 倍率分数（如 6/5、4/5）。
 */
static void xtd_scaleFontSize(XTextDocument* self, XTDCharFormat* cur,
                              int num, int den)
{
    int base;
    int pt;
    if (!cur || num <= 0 || den <= 0) return;
    base = (int)cur->fontPointSize;
    if (base <= 0) base = (int)self->m_defaultFormat.fontPointSize;
    if (base <= 0) base = 10;
    pt = (base * num + den / 2) / den;
    if (pt < 1) pt = 1;
    if (pt > 96) pt = 96;
    cur->fontPointSize = (uint16_t)pt;
}

/** @brief HTML 解析核心（setHtml 全量替换 / appendHtml 尾部追加共用）。
 * @details 渲染子集：b/strong、i/em、u、s/strike/del、sup/sub、
 *          code/tt/kbd/samp（等宽）、var/cite（斜体）、big/small（相对
 *          字号 ×1.2/×0.8）、q/nobr（无字符格式；Qt 同：q 不写引号、
 *          nobr 只改空白模式——本层无折行模型 ⇒ 登记为子集边界）、
 *          img(src/alt/title)、hr、script/style（整段跳过，<style> 的
 *          CSS 不参与级联 ⇒ 登记残余）、
 *          font(color/size)、span(style background-color)、
 *          br、p/div(align)、h1-h6、ul/ol/li（嵌套分级，§8.0g5）、pre、
 *          a(href)；实体
 *          **Qt 6.8.3 全表 258 条**（qtexthtmlparser.cpp:28-289）+
 *          `&#NN;`/`&#xHH;` **任意码点**（多字节/代理对，含 0x80..0x9F 的
 *          windows-1252 映射）、注释 `<!-- … -->` 整段跳过。内联嵌套
 *          上限**倍增扩容**：初容 16 层、顶 128 层（[B9/SP-04 2026-12-08]
 *          ，XTD_INLINE_STACK_MIN/MAX），超顶的开启标签忽略并平衡闭合、
 *          收尾打日志；另支持 table/tr/td/th 基础表格（单元格块注册进
 *          XTDTable 容器）与 span/font/div 的常见 CSS 内联样式
 *          （color/background-color/font-size/font-family/text-align）；
 *          块级标签另落盒面三属性 margin/padding/line-height（[B9④]）。
 *          源空白
 *          按 HTML 语义折叠（对标 QTextHtmlParser）：空格/制表/回车/
 *          换行的连续串折叠为单个空格，块级标签（p/div/h1-h6/li/br）
 *          边界的换行与缩进整段剥离（延迟提交实现：段尾/块界前未
 *          提交的空白自然丢弃）；<pre> 例外：内容区空白逐字节保真
 *          （不折叠、不剥离），字体族切为 monospace（对标
 *          QTextHtmlParser 的 Html_pre：WhiteSpacePre + monospace 字族，
 *          字体层不可解析时按默认字体回退），退出 pre 恢复折叠。 */
static void xtd_parseHtml(XTextDocument* self, const char* html,
                          bool clearFirst)
{
    const char* p;
    XTDCharFormat cur;
    /* [B9/SP-04 2026-12-08] 内联格式栈改**堆缓冲 + 倍增扩容**（初容
     * XTD_INLINE_STACK_MIN=16、顶 XTD_INLINE_STACK_MAX=128；Qt 的解析
     * 节点栈无上限——std::vector，本层有界）。溢出（超顶/扩容失败）
     * 计数、收尾统一打日志（原先静默）。 */
    XTDCharFormat* stack = NULL;
    int stackCap = 0;
    int depth = 0;
    int overflow = 0;
    int overflowTotal = 0; /* [B9/SP-04] 溢出**事件**总数（只增不减；
                              overflow 会被平衡闭合消耗归零，留痕用本值）。 */
    int blockIdx;
    XTDListCtx listStack[XTD_LIST_MAX_DEPTH]; /* 嵌套列表上下文栈。 */
    int listDepth = 0;
    int freshAtLevel = 0; /* 最近一次列表开标签所在层（li 序号重起标记）。 */
    bool startClaimed = false; /* 文档起始空首块已被块级标签占用。 */
    bool pendingSpace = false; /* 源空白延迟提交：连续空白折叠为单空格。 */
    bool atBlockStart = true;  /* 块级边界后（文档起始亦算）：行首空白剥离。 */
    bool inPre = false;        /* <pre> 内容区：空白逐字节保真（不折叠）。 */
    /* [SP-04b 2026-12-05] `</table>` 之后的尾随块**惰性创建**：Qt 在
     * Html_table 的 closeTag 把 cursor 移到「表格之后」的位置
     * （qtextdocumentfragment.cpp:826-849），该位置恒有块：
     *   - `</table>tail` ⇒ 纯文本写进尾随块（探针 probe15：3 块
     *     空/A/tail）；
     *   - `</table><p>y</p>` ⇒ 尾随块 + `<p>` 另起块（4 块 空/A/空/y）。
     * 若 `</table>` 后**再没有内容**，尾随块不存在（Qt 仅表格 ⇒ 3 块 =
     * 前导空块 + 格 + 尾随块：Qt 的 frame 结束块恒存在但 toHtml 不输出；
     * 本层 toHtml 会输出空块 ⇒ 为保住既有 toHtml 往返幂等，本层在无后续
     * 内容时不建尾随块，有内容时才建 —— 与 Qt 的可观察结构一致）。 */
    bool tableTailPending = false; /* `</table>` 后待建尾随块（见上）。 */
    XString* preSavedFamily = NULL; /* 进入 pre 前的字体族（退出恢复用）。 */
    /* [GAP-03/04] 表格解析状态（有界：一单元格一块，行优先连续）。
     * tableRow 初值 -1：<tr> 时先 ++ ⇒ 首行 row=0；无 <tr> 的裸单元格
     * 按 row=0 承载（有界降级）。tableCol 每开一格 ++。 */
    bool inTable = false;      /* 处于 <table> 内。 */
    int tableRow = -1;         /* 当前单元格行号（<tr> 递增）。 */
    int tableCol = 0;          /* 当前单元格列号（<td>/<th> 递增）。 */
    bool cellOpen = false;     /* 当前 <td>/<th> 已开块（文本内容进去）。 */
    /* [返修-B9 2026-12-09] <th> 的粗体压栈不再用单独 bool 记：格内
     * 所有内联帧统一由 cellScopeDepth 收口（</th>/</td>/</tr>/</table>
     * 与新格开标签都弹回开格栈深）。 */
    /* [返修-B9 2026-12-09 复核实锅] 格内 <h1>-<h6> 改**逐帧记录**（取代
     * 单个 bool cellHeadingOpen）：
     *   - 单个 bool 只能记「有没有压过」——`<td><h1>a<h3>b</td>` 多压一层
     *     就丢账（`</h3>` 把 bool 清掉后 `</td>` 不再弹 h1 帧）⇒ 标题字号/
     *     粗体串到下一格；`<td><b><h1>…</h1>x</b>y</td>` 的 `</b>` 会弹到
     *     泄漏的 h1 帧、y 退不掉粗体（复核探针两向实测）。
     *   - 每项记「级别 + 压栈前栈深」，`</hN>` 按级别找最近项并弹回该栈深
     *     （嵌套标题各自成域）；格关闭时按 cellScopeDepth 全量收口。
     *   - Qt：parseCloseTag 沿 parent 链找对应开节点后 newNode(其 parent)
     *     （qtexthtmlparser.cpp:707-737）——嵌套/未闭合子节点随格结束。 */
    int cellHeadingLevel[XTD_CELL_HEADING_MAX];
    int cellHeadingBase[XTD_CELL_HEADING_MAX];
    int cellHeadingCount = 0;
    /* 开格时的内联栈深（-1 = 不在格内）：`</td>/</th>/</tr>/</table>`
     * 与新格开标签都按它把格内未闭合的内联帧一并弹回（防跨格泄漏）。 */
    int cellScopeDepth = -1;
    /* [SP-04 2026-12-05] 表格基础属性/跨度解析态。表级缺省按 Qt 6.8.0
     * offscreen 探针（无属性 `<table>` ⇒ border=0/spacing=2/padding=0/
     * align=0）；htmlTableIndex=当前表的容器下标（首格建容器后回填），
     * htmlTableManual=本表出现过 colspan/rowspan ⇒ 手工网格放置；
     * htmlRowSpanUntil[c]=第 c 列被前序行跨覆盖到的行号（不含）——
     * 列游标据此跳过被覆盖格（Qt qtextdocumentfragment.cpp:940-958 的
     * rowColSpanForColumn 同口径）。 */
    int htmlTableBorder = 0;
    int htmlTableCellSpacing = 2;
    int htmlTableCellPadding = 0;
    int htmlTableAlign = 0;
    /* [SP-04 leftover C 2026-12-05] `<table style>` 的 border-collapse
     * 声明态（0=缺省/separate，1=collapse）：Qt 由 CSS 声明落
     * node.borderCollapse（qtexthtmlparser.cpp:1246-1248），表级格式
     * 落到容器（qtextdocumentfragment.cpp:1002）——toHtml 侧据此决定是否
     * 输出 `style=" border-collapse:collapse;"`（qtextdocument.cpp:3649）。 */
    bool htmlTableCollapse = false;
    int htmlTableIndex = -1;
    int htmlLastCellBlock = -1;
    bool htmlTableManual = false;
    int htmlTableRowCount = 0;   /* 本表实际 <tr> 数（收口钳 rowspan 用）。 */
    int htmlTableFirstIndex = -1; /* 本表首个容器下标（收口遍历新增容器）。 */
    int htmlRowSpanUntil[XTD_MAX_TABLE_ROWS + 1];
    uint32_t htmlRowBg = 0;
    bool htmlRowBgSet = false;
    /* [T2 2026-11-24] 文档缺省样式表（defaultStyleSheet）：导入期取一次、
     * 按元素匹配（Qt UserAgent origin 口径，见上方 T2 段注释）。规则表
     * 只存指针区间 ⇒ 样式表串在本次解析期间不得改动（本函数不改它）。 */
    /* [SP-04b 2026-12-05] 级联来源集：缺省样式表（UserAgent）+ 解析途中
     * 已扫到的 `<style>` 块（Author）。Qt `declarationsForNode` 把
     * defaultStyleSheet 与 inlineStyleSheets 一并交给 QCss
     * （qtexthtmlparser.cpp:2228-2241）⇒ 本层同构。 */
    XtdCssEnv sheet;
    /* `<style>` 块内容缓冲（Qt 在 `</style>` 处才把整块文本交给
     * QCss::Parser，:632-639；本层同样先收集后解析）。规则表存的是**指向
     * 样式表串**的区间 ⇒ 每块的文本必须落在**不会随追加移动**的稳定
     * 内存里，故逐块独立堆拷贝、函数收尾统一释放（≤7 块）。
     * `styleOverflow`：来源数已满后仍有 `<style>` 块 ⇒ 只记一次日志。 */
    char* styleBufs[XTD_CSS_MAX_SOURCES];
    int styleOverflow = 0;
    int replacedChars = -1;    /* clearFirst 时的「装载前字符数」（合并
                                  contentsChange 的 removed 侧；-1=追加路径）。 */
    /* [text-document 2026-11-29] 元素上下文栈（根在前）：缺省样式表的
     * 后代/子组合器匹配与祖先继承都按它算（Qt 的 declarationsForNode 沿
     * QTextHtmlParser 的 parent 链收集，qtexthtmlparser.cpp:2223-2252）。 */
    XtdCssCtx cssStack[XTD_CSS_CTX_MAX];
    int cssDepth = 0;
    const char* docMedia;

    if (!self || !html || !self->m_blocks) return;
    /* [B9/SP-04 2026-12-08] 内联格式栈初容分配（倍增扩容见 xtd_openInline）；
     * 分配失败 ⇒ cap=0 ⇒ 全部开启标签按溢出处理（收尾统一打日志），
     * 正文不受影响。 */
    stack = (XTDCharFormat*)XMalloc_System(
        sizeof(XTDCharFormat) * (size_t)XTD_INLINE_STACK_MIN);
    if (stack) stackCap = XTD_INLINE_STACK_MIN;
    XMemset(&sheet, 0, sizeof(sheet));
    /* [B9/SP-04] 级联来源表堆分配（32 来源 × 128 规则 ≈ 196KB 不上栈）；
     * 失败 ⇒ m_count 恒 0 = 级联整场关闭，正文不受影响。 */
    sheet.m_sheets = (XtdCssSheet*)XMalloc_System(
        sizeof(XtdCssSheet) * (size_t)XTD_CSS_MAX_SOURCES);
    if (sheet.m_sheets)
        XMemset(sheet.m_sheets, 0,
                sizeof(XtdCssSheet) * (size_t)XTD_CSS_MAX_SOURCES);
    XMemset(styleBufs, 0, sizeof(styleBufs));
    XMemset(cssStack, 0, sizeof(cssStack));
    XMemset(htmlRowSpanUntil, 0, sizeof(htmlRowSpanUntil));
    if (self->m_defaultStyleSheet && sheet.m_sheets) {
        const char* defCls = XString_toUtf8(self->m_defaultStyleSheet);
        if (defCls && defCls[0]) {
            xtd_cssParseSheet(defCls, &sheet.m_sheets[0],
                              XTD_CSS_ORIGIN_USER_AGENT, XTD_CSS_MAX_RULES);
            if (sheet.m_sheets[0].m_count > 0) sheet.m_count = 1;
        }
    }
    docMedia = self->m_cssMedia ? XString_toUtf8(self->m_cssMedia) : "";
    if (!docMedia) docMedia = "";
    XMemset(&cur, 0, sizeof(cur));
    if (clearFirst) {
        /* HTML 导入开场清空走私有 d->clear 口径（保留 addResource 登记表；
         * Qt QTextDocument::setHtml 调 d->clear() 而非公开 clear，
         * qtextdocument.cpp setHtml 段；C10）。
         * [text-document 2026-11-29] **静默清空**：内部装载路径按任务书
         * 合并成单条 contentsChange(0,旧,新)（见函数尾部），故 clear 自己
         * 那条 (0,旧,0) 不发，由解析尾部统一发。 */
        replacedChars = XTextDocument_characterCountBytes(self);
        xtd_clearContentEx(self, false);
        blockIdx = 0;
    } else {
        xtd_ensureCapacity(self, self->m_blockCount > 0 ? self->m_blockCount : 1);
        blockIdx = self->m_blockCount - 1;
        if (blockIdx < 0) blockIdx = 0;
        if (blockIdx >= self->m_capacity) {
            /* 早期退出也必须收掉堆上的解析态（[B9/SP-04] 栈/来源表）。 */
            if (stack) XFree_System(stack);
            xtd_cssEnvRelease(&sheet);
            return;
        }
        /* 末块非空：另起新段追加（对标 QTextDocument::appendHtml）。 */
        if (self->m_blocks[blockIdx].fragmentCount > 0)
            xtd_advanceBlock(self, &blockIdx, 0, 0, false, false);
    }
    /* [text-document 2026-11-29] **不合成 html/body 节点**（Qt 真语义）：
     * Qt 的 QTextHtmlParser 只建输入里真实出现的标签节点
     * （qtexthtmlparser.cpp:539-551 的 parse() 只有一个空根节点），
     * 故 `body{...}` 对**没有 `<body>` 标签**的片段不生效；`*{...}` 命中
     * 具体元素节点。本机 Qt 6.8.0 探针 probe4 BODYF 段实测：
     * `body{color}` + "plain" ⇒ 黑字；`<body><p>x</p></body>` ⇒ 红字；
     * `*{color}` + `<p>x</p>` ⇒ 红字。
     * （旧实现开场按 html→body 各匹配一次是错的，T2-2 锁已按此翻正。） */
    p = html;
    while (*p && blockIdx < XTD_MAX_BLOCKS) {
        if (*p == '<') {
            const char* tagEnd;
            ++p;
            if (*p == '/') {
                ++p;
                /* [text-document 2026-11-29] 元素上下文栈的**通用回退**：
                 * 越过所有同层/更深层，直到命中同名帧（HTML 容错口径）；
                 * 未命中则不动（未知闭合标签忽略）。CSS 的后代/子组合器与
                 * white-space 继承都靠本栈，闭合必须回收作用域。 */
                {
                    char closeName[16];
                    int cn = 0;
                    int k;
                    while (cn < 15 && xtd_cssIdentChar(p[cn])) {
                        char ch = p[cn];
                        if (ch >= 'A' && ch <= 'Z')
                            ch = (char)(ch - 'A' + 'a');
                        closeName[cn] = ch;
                        ++cn;
                    }
                    closeName[cn] = '\0';
                    for (k = cssDepth - 1; k >= 0; --k) {
                        if (XStrcmp(cssStack[k].m_tag, closeName) == 0) {
                            /* 本帧及其上各帧一并作用域回收（由内向外恢复）。 */
                            int m;
                            for (m = cssDepth - 1; m >= k; --m) {
                                XtdCssCtx* fx = &cssStack[m];
                                if (xtd_cssIsInlineTag(fx->m_tag,
                                                       XStrlen(fx->m_tag))) {
                                    /* 内联标签：作用域由**内联格式栈**负责
                                     * （xtd_closeInline 会整份恢复 cur）——
                                     * 本帧只做两件清理：
                                     * ① 释放自己的字族副本（若开标签时
                                     *    cur 有字族）；
                                     * ② 释放**本元素新引入**的字族串（如
                                     *    `<code>` 的 monospace）——它不在
                                     *    内联栈里（栈里存的是压栈前的旧
                                     *    指针），closeInline 直接覆盖 cur
                                     *    会把它漏掉；仍被栈共享时不动
                                     *    （宁漏不悬）。 */
                                    int si;
                                    bool aliased = false;
                                    if (fx->m_savedFamily) {
                                        XClassDelete(fx->m_savedFamily);
                                        fx->m_savedFamily = NULL;
                                    }
                                    if (cur.fontFamily) {
                                        for (si = 0; si < depth; ++si) {
                                            if (stack[si].fontFamily ==
                                                cur.fontFamily) {
                                                aliased = true;
                                                break;
                                            }
                                        }
                                        if (!aliased) {
                                            XClassDelete(cur.fontFamily);
                                            cur.fontFamily = NULL;
                                        }
                                    }
                                    continue;
                                }
                                if (fx->m_savedFamily || cur.fontFamily) {
                                    /* cur 的当前字族：仍被内联栈共享则不释放
                                     * （宁漏不悬，同 </pre> 口径）。 */
                                    int si;
                                    bool aliased = false;
                                    XString* savedFam = fx->m_savedFamily;
                                    if (cur.fontFamily) {
                                        for (si = 0; si < depth; ++si) {
                                            if (stack[si].fontFamily ==
                                                cur.fontFamily) {
                                                aliased = true;
                                                break;
                                            }
                                        }
                                        if (!aliased)
                                            XClassDelete(cur.fontFamily);
                                    }
                                    cur.fontFamily = savedFam;
                                    fx->m_savedFamily = NULL;
                                }
                                /* 标量恢复（颜色/字号/粗斜体/上下标等）。 */
                                cur.fgColor = fx->m_saved.fgColor;
                                cur.bgColor = fx->m_saved.bgColor;
                                cur.fontPointSize = fx->m_saved.fontPointSize;
                                cur.bold = fx->m_saved.bold;
                                cur.italic = fx->m_saved.italic;
                                cur.underline = fx->m_saved.underline;
                                cur.strikeOut = fx->m_saved.strikeOut;
                                cur.superScript = fx->m_saved.superScript;
                                cur.subScript = fx->m_saved.subScript;
                                /* [基线六行簇 2026-11-30] 三基线随作用域
                                 * 快照恢复（m_saved=cur 整值快照已含）。 */
                                cur.superScriptBaselineSet =
                                    fx->m_saved.superScriptBaselineSet;
                                cur.subScriptBaselineSet =
                                    fx->m_saved.subScriptBaselineSet;
                                cur.baselineOffsetSet =
                                    fx->m_saved.baselineOffsetSet;
                                cur.superScriptBaseline =
                                    fx->m_saved.superScriptBaseline;
                                cur.subScriptBaseline =
                                    fx->m_saved.subScriptBaseline;
                                cur.baselineOffset =
                                    fx->m_saved.baselineOffset;
                                /* [SP-05 2026-12-05] 上划线 + 字距/词距随
                                 * 作用域快照恢复（m_saved=cur 整值快照已含）。 */
                                cur.overline = fx->m_saved.overline;
                                cur.letterSpacingSet =
                                    fx->m_saved.letterSpacingSet;
                                cur.letterSpacingAbsolute =
                                    fx->m_saved.letterSpacingAbsolute;
                                cur.letterSpacingValue =
                                    fx->m_saved.letterSpacingValue;
                                cur.wordSpacingSet =
                                    fx->m_saved.wordSpacingSet;
                                cur.wordSpacingValue =
                                    fx->m_saved.wordSpacingValue;
                            }
                            cssDepth = k;
                            break;
                        }
                    }
                }
                if (xtd_nameAt(p, "b") || xtd_nameAt(p, "strong") ||
                    xtd_nameAt(p, "i") || xtd_nameAt(p, "em") ||
                    xtd_nameAt(p, "u") || xtd_nameAt(p, "s") ||
                    xtd_nameAt(p, "strike") || xtd_nameAt(p, "del") ||
                    xtd_nameAt(p, "font") || xtd_nameAt(p, "a") ||
                    xtd_nameAt(p, "sup") || xtd_nameAt(p, "sub") ||
                    /* [text-document 2026-11-29] Qt 6.8 的内联元素集补齐
                     * （qtexthtmlparser.cpp:350-400 的 Html_code/Html_tt/
                     * Html_kbd/Html_samp/Html_var/Html_cite/Html_big/
                     * Html_small）：均压过内联栈，闭合弹回。 */
                    xtd_nameAt(p, "code") || xtd_nameAt(p, "tt") ||
                    xtd_nameAt(p, "kbd") || xtd_nameAt(p, "samp") ||
                    xtd_nameAt(p, "var") || xtd_nameAt(p, "cite") ||
                    xtd_nameAt(p, "big") || xtd_nameAt(p, "small")) {
                    xtd_closeInline(&cur, stack, &depth, &overflow);
                } else if (xtd_headingName(p) > 0) {
                    /* [返修-B9 2026-12-09 复核实锅] </h1>-</h6>：按**逐帧
                     * 记录**（级别 + 压栈前栈深）找最近的同级别帧弹回。
                     * - 嵌套：`<td><h1>a<h3>b</h3>c</h1>` 两个帧各自成域；
                     * - 多压的帧（`<td><h1>a<h3>b</td>`）由格关闭的
                     *   cellScopeDepth 收口，本分支不猜；
                     * - 格外标题走块级承载未压栈 ⇒ 无记录 ⇒ 游离闭合不动
                     *   内联栈（防误弹外层未闭合的内联格式）。
                     * Qt：parseCloseTag 沿 parent 链找对应 tag 的开节点后
                     * newNode(其 parent)（qtexthtmlparser.cpp:707-737）
                     * ⇒ 闭合只结束该节点及其后代。 */
                    int hi;
                    for (hi = cellHeadingCount - 1; hi >= 0; --hi) {
                        if (cellHeadingLevel[hi] == xtd_headingName(p)) {
                            while (depth > cellHeadingBase[hi])
                                xtd_closeInline(&cur, stack, &depth,
                                                &overflow);
                            cellHeadingCount = hi;
                            break;
                        }
                    }
                } else if (xtd_nameAt(p, "ul") || xtd_nameAt(p, "ol")) {
                    /* 嵌套列表逐层弹栈（§8.0g5；越界闭合钳在 0）。 */
                    if (listDepth > 0) --listDepth;
                } else if (xtd_nameAt(p, "span")) {
                    xtd_closeInline(&cur, stack, &depth, &overflow);
                } else if (xtd_nameAt(p, "pre")) {
                    if (inPre) {
                        inPre = false;
                        /* 恢复进入 pre 前的字体族；monospace 串若仍被
                         * 内联栈条目别名共享则不释放（同 anchorHref 的
                         * 别名防双释放口径，宁漏不悬）。 */
                        if (cur.fontFamily != preSavedFamily) {
                            int si;
                            bool aliased = false;
                            for (si = 0; si < depth; ++si) {
                                if (stack[si].fontFamily == cur.fontFamily) {
                                    aliased = true;
                                    break;
                                }
                            }
                            if (!aliased && cur.fontFamily)
                                XClassDelete(cur.fontFamily);
                            cur.fontFamily = preSavedFamily;
                        }
                        preSavedFamily = NULL;
                    }
                    pendingSpace = false; /* 块界：待定空白不带入后续文本。 */
                    atBlockStart = true;  /* 退出 pre 恢复折叠，行首空白剥离。 */
                } else if (xtd_nameAt(p, "td") || xtd_nameAt(p, "th")) {
                    /* [GAP-03/04] 单元格闭合：关格标记（不另起块——下一格
                     * 由 <td>/<th> 开标签另起新块）；<th> 的粗体压栈弹回。
                     * [返修-B9 2026-12-09] 格内**所有未闭合的内联帧**
                     * （b/span/hN/…）按开格时的栈深全量收口——不再靠
                     * 单个 bool 猜层数（泄漏帧会让后续闭合弹错层、格式
                     * 串格）。Qt：parseCloseTag 命中 td 节点后
                     * newNode(parent) 结束整棵子树（qtexthtmlparser.cpp:
                     * 707-737）。 */
                    xtd_closeCellScope(&cur, stack, &depth, &overflow,
                                       cellScopeDepth);
                    cellHeadingCount = 0;
                    cellScopeDepth = -1;
                    cellOpen = false;
                    pendingSpace = false;
                    atBlockStart = true;
                } else if (xtd_nameAt(p, "tr")) {
                    xtd_closeCellScope(&cur, stack, &depth, &overflow,
                                       cellScopeDepth);
                    cellHeadingCount = 0;
                    cellScopeDepth = -1;
                    if (inTable && cellOpen) cellOpen = false;
                    /* [SP-04] 行底色作用域结束（只作用于本 <tr> 的格）。 */
                    htmlRowBgSet = false;
                    pendingSpace = false;
                    atBlockStart = true;
                } else if (xtd_nameAt(p, "table")) {
                    /* 表格闭合：回退到普通段落流，后续文本另起块。 */
                    xtd_closeCellScope(&cur, stack, &depth, &overflow,
                                       cellScopeDepth);
                    cellHeadingCount = 0;
                    cellScopeDepth = -1;
                    inTable = false;
                    cellOpen = false;
                    tableRow = -1;
                    tableCol = 0;
                    /* [SP-04] 收口：按实际 <tr> 行数钳 rowspan/colspan 并
                     * 重建 continued（Qt qtextdocumentfragment.cpp:982/
                     * :1046-1049：先按 effectiveRow 建表、mergeCells 钳到
                     * 表边界）。遍历本次 <table> 新建的全部容器（畸形表
                     * 可能拆出多个），各行按其自身行数收口。 */
                    {
                        int ti;
                        for (ti = htmlTableFirstIndex; ti >= 0 &&
                                                     ti < self->m_tableCount;
                             ++ti)
                            xtd_htmlTableFinalize(self, ti,
                                                  htmlTableRowCount);
                    }
                    /* [SP-04] 表级解析态复位（下一张表重新取属性/建容器）。 */
                    htmlTableIndex = -1;
                    htmlLastCellBlock = -1;
                    htmlTableManual = false;
                    htmlTableRowCount = 0;
                    htmlTableFirstIndex = -1;
                    htmlRowBgSet = false;
                    XMemset(htmlRowSpanUntil, 0, sizeof(htmlRowSpanUntil));
                    /* [SP-04b 2026-12-05] `</table>` 之后的文本必须另起
                     * **非单元格块**：blockIdx 停在最后一格，若后续文本直接
                     * 写进去会被并进单元格（复现实测 `<table><tr><td>A</td>
                     * </tr></table>tail` ⇒ 格文本 "Atail"）。Qt 在
                     * `closeTag` 的 Html_table 分支把 cursor 移到
                     * 「表格/frame 之后」的位置（qtextdocumentfragment.cpp:
                     * 826-849：`cursor = doc->rootFrame()->lastCursorPosition()`
                     * / 父格 lastCursorPosition），随后文本走新的块——
                     * 探针实测 `…</table>tail` ⇒ 块 0 空 / 格 A / 块
                     * "tail"（3 块）。本层同构：推进到新空块（块级标签
                     * 语义，剥离后续行首空白）。 */
                    tableTailPending = true; /* 惰性建块（见开头声明）。 */
                    pendingSpace = false;
                    atBlockStart = true;
                }
                tagEnd = xtd_tagEnd(p);
                p = (*tagEnd) ? tagEnd + 1 : tagEnd;
            } else if (*p == '!' || *p == '?') {
                /* 注释/处理指令：`<!-- … -->` 整段跳到 `-->`（Qt：
                 * QTextHtmlParser::parseTag 的 Html_comment 分支把 `<!--`
                 * 之后扫到 `-->` 为止，qtexthtmlparser.cpp:740-766）；
                 * `<!DOCTYPE …>`/`<?…>` 仍跳到 `>`。 */
                if (p[0] == '!' && p[1] == '-' && p[2] == '-') {
                    const char* dashes = p + 3;
                    while (*dashes &&
                           !(dashes[0] == '-' && dashes[1] == '-' &&
                             dashes[2] == '>'))
                        ++dashes;
                    p = (*dashes) ? dashes + 3 : dashes;
                } else {
                    tagEnd = xtd_tagEnd(p);
                    p = (*tagEnd) ? tagEnd + 1 : tagEnd;
                }
            } else if (xtd_nameAt(p, "script") || xtd_nameAt(p, "style")) {
                /* <script>/<style>：**不产生正文**（Qt：两者
                 * displayMode=DisplayNone，qtexthtmlparser.cpp:395-399；
                 * 本机 Qt 6.8.0 探针 `<style>…</style><p>ok</p>` ⇒
                 * toPlainText "ok"）。
                 * [SP-04b 2026-12-05] `<style>` 的内容**当 author 样式表
                 * 参与级联**（Qt 在 `</style>` 处把整块文本交给
                 * QCss::Parser、`sheet.origin = StyleSheetOrigin_Author` 后
                 * 追加进 `inlineStyleSheets`，qtexthtmlparser.cpp:632-639）
                 * ⇒ 本层在 `</style>` 处收集进级联来源集（只有其后出现的
                 * 元素吃到，与 Qt 的逐节点 `declarationsForNode` 时序一致；
                 * 本机 Qt 6.8.0 探针 probe13 实测 `<p>x</p><style>…</style>
                 * <p>y</p>` ⇒ x 黑、y 红）。
                 * **`<script>` 仍整段丢弃**（Qt 不把 script 当样式表）。 */
                bool isStyle = xtd_nameAt(p, "style");
                const char* close = xtd_findCloseTag(
                    p, isStyle ? "style" : "script");
                if (!close) {
                    /* 未闭合：整段吞掉（Qt 的 parseCloseTag 缺失时节点文本
                     * 就是余下全部；不当作样式表——中途没有 `</style>`）。 */
                    p += XStrlen(p);
                    continue;
                }
                if (isStyle) {
                    /* 块内容 = 开标签 '>' 之后到 `</style` 之前。 */
                    const char* openEnd = xtd_tagEnd(p);
                    const char* cssBegin = (openEnd && openEnd < close)
                                               ? openEnd + 1 : close;
                    size_t cssLen = (size_t)(close - cssBegin);
                    if (sheet.m_sheets && sheet.m_count < XTD_CSS_MAX_SOURCES) {
                        char* buf = (char*)XMalloc_System(cssLen + 1);
                        if (buf) {
                            XtdCssSheet* dst = &sheet.m_sheets[sheet.m_count];
                            XMemcpy(buf, cssBegin, cssLen);
                            buf[cssLen] = '\0';
                            /* 规则表全部指向本缓冲 ⇒ 必须活到解析收尾
                             * （收尾统一释放）。
                             * [复核 2026-12-06 根修] 缓冲索引必须**绑定
                             * sheet.m_count**——旧写法用独立的紧凑计数对
                             * 每个 <style> 块递增，但 sheet.m_count 只在
                             * 该块含规则时递增 ⇒ 连续 9+ 个空 `<style></style>`
                             * 会让 styleBufs[8+] 越界写栈、收尾 free 无效指针
                             * （本机探针 selfcheck2：12 空块 ⇒ free(): invalid
                             * pointer / abort）。空块不占来源槽也不占缓冲槽。 */
                            /* styleBufs 按**来源槽**索引（非紧凑计数）：
                             * 收尾循环遍历 sheet.m_count 个来源槽，逐个 free
                             * 非空缓冲。旧写法紧凑计数 + styleBufs[来源槽]
                             * 稀疏索引混用——当
                             * sheet[0] 是 UA（无自有缓冲）时作者缓冲落在
                             * styleBufs[1] 但 styleBufCount=1 ⇒ 收尾只遍历
                             * 槽 0（NULL）、漏 free 槽 1（17 字节泄漏；
                             * probe selfcheck6「default + author」实测）。
                             * 另：空样式表不占来源槽 ⇒ 缓冲可立即释放。 */
                            xtd_cssParseSheet(buf, dst, XTD_CSS_ORIGIN_AUTHOR,
                                              XTD_CSS_MAX_RULES);
                            if (dst->m_count > 0) {
                                styleBufs[sheet.m_count] = buf;
                                ++sheet.m_count;
                            } else {
                                XFree_System(buf);
                            }
                        }
                        /* 分配失败：该样式表整块不参与（正文不受影响）。 */
                    } else {
                        styleOverflow = 1;
                    }
                }
                {
                    const char* closeEnd = xtd_tagEnd(close + 1);
                    p = closeEnd ? closeEnd + 1 : close + XStrlen(close);
                }
                continue;
            } else {
                const char* content = p;
                size_t tagLen = 0;
                XtdCssMatched sheetMatch;
                /* [SP-04b] `</table>` 后紧跟块级开标签：Qt 先有尾随块、
                 * 该标签再另起一块（probe15：`</table><p>y</p>` ⇒ 4 块
                 * 空/A/空/y）。本层同构——块级标签到达时先落尾随块，
                 * 其自身 xtd_advanceBlock 再推进一格。 */
                if (tableTailPending) {
                    bool isBlockTag =
                        xtd_nameAt(p, "p") || xtd_nameAt(p, "div") ||
                        xtd_headingName(p) > 0 || xtd_nameAt(p, "ul") ||
                        xtd_nameAt(p, "ol") || xtd_nameAt(p, "li") ||
                        xtd_nameAt(p, "pre") || xtd_nameAt(p, "hr") ||
                        xtd_nameAt(p, "table") || xtd_nameAt(p, "br") ||
                        xtd_nameAt(p, "blockquote");
                    if (isBlockTag) {
                        if (!(clearFirst &&
                              xtd_claimStartBlock(self, &blockIdx, 0, 0,
                                                  false, false,
                                                  &startClaimed)))
                            xtd_advanceBlock(self, &blockIdx, 0, 0, false,
                                             false);
                        tableTailPending = false;
                    }
                }
                bool genericChars;
                int cssInheritWs = -1;
                int cssInheritLs = -1;
                XMemset(&sheetMatch, 0, sizeof(sheetMatch));
                tagEnd = xtd_tagEnd(p);
                /* [T2] 本元素的缺省样式表命中位图（选择器含 class/id/
                 * 属性/伪类 + 后代/子组合器；标签名长度按标识符字符收）。 */
                while (xtd_cssIdentChar(p[tagLen])) ++tagLen;
                /* [text-document 2026-11-29] 元素上下文栈：先按**祖先**
                 * 做可继承声明的下传（Qt declarationsForNode 的 parent
                 * 循环，qtexthtmlparser.cpp:2246-2252），再把本元素压栈做
                 * 自身规则匹配（含后代/子组合器）。 */
                if (sheet.m_count > 0 && tagLen > 0) {
                    XtdCssMatched ancMatch;
                    xtd_cssMatchMask(&sheet, cssStack, cssDepth, docMedia,
                                     &ancMatch);
                    xtd_cssApplyCharsEx(&sheet, &ancMatch, &cur, stack, depth,
                                        true, &cssInheritWs, &cssInheritLs);
                }
                if (cssDepth < XTD_CSS_CTX_MAX && tagLen > 0) {
                    XtdCssCtx* cx = &cssStack[cssDepth];
                    char attrBuf[128];
                    char styleBuf[256];
                    size_t ti;
                    XMemset(cx, 0, sizeof(*cx));
                    for (ti = 0; ti < tagLen && ti + 1 < sizeof(cx->m_tag);
                         ++ti) {
                        char ch = p[ti];
                        if (ch >= 'A' && ch <= 'Z')
                            ch = (char)(ch - 'A' + 'a');
                        cx->m_tag[ti] = ch;
                    }
                    cx->m_tag[ti] = '\0';
                    if (xtd_attrValue(content, tagEnd, "class", attrBuf,
                                      sizeof(attrBuf)))
                        XStrncpy(cx->m_cls, attrBuf, sizeof(cx->m_cls) - 1);
                    if (xtd_attrValue(content, tagEnd, "id", attrBuf,
                                      sizeof(attrBuf)))
                        XStrncpy(cx->m_id, attrBuf, sizeof(cx->m_id) - 1);
                    if (xtd_attrValue(content, tagEnd, "href", attrBuf,
                                      sizeof(attrBuf)) && attrBuf[0])
                        cx->m_hasHref = 1;
                    /* [B9B 2026-12-10] 通用属性对表（`[attr]`/`[attr=val]`
                     * 判据；Qt 查节点全量属性表
                     * qtexthtmlparser.cpp:1957-1962，本层定长 4 对）。 */
                    cx->m_attrCount = (uint8_t)xtd_cssAttrsFill(
                        content, tagEnd, cx->m_attrs, XTD_CSS_ATTR_MAX);
                    /* [SP-05 2026-12-05] 兄弟组合器数据：本元素入父的
                     * 已开子元素列表 + 取父列表快照为本元素前序兄弟
                     * （必须在下面 depth+1 的选择器匹配之前）。 */
                    xtd_cssSibRegister(cssStack, cssDepth, cx);
                    cx->m_whiteSpace = -1;
                    /* 作用域快照：**标量**字符格式 + 字族深拷贝（指针字段
                     * 不直接留存，防 cur 修改时悬垂）。 */
                    cx->m_saved = cur;
                    cx->m_saved.fontFamily = NULL;
                    cx->m_saved.anchorHref = NULL;
                    cx->m_savedFamily = cur.fontFamily
                                            ? XString_create_copy(cur.fontFamily)
                                            : NULL;
                    /* white-space：自声明（style 或样式表命中）优先，否则
                     * 继承祖先的有效值。 */
                    if (xtd_attrValue(content, tagEnd, "style", styleBuf,
                                      sizeof(styleBuf))) {
                        int ws = -1;
                        int ls = -1;
                        xtd_cssWhiteSpaceValue(styleBuf, &ws);
                        xtd_cssListStyleValue(styleBuf, &ls);
                        if (ws >= 0) cx->m_whiteSpace = (int8_t)ws;
                        if (ls >= 0) cssInheritLs = ls;
                    }
                    xtd_cssMatchMask(&sheet, cssStack, cssDepth + 1, docMedia,
                                     &sheetMatch);
                    if (cx->m_whiteSpace < 0) {
                        int ws = -1;
                        int idx2;
                        int src2 = -1;
                        char buf2[XTD_CSS_DECL_MAX];
                        uint8_t used2[XTD_CSS_MAX_SOURCES *
                                      XTD_CSS_MAX_RULES];
                        int spec2;
                        XMemset(used2, 0, sizeof(used2));
                        while (xtd_cssPickMatched(&sheet, &sheetMatch, used2,
                                                  &src2, &idx2, &spec2) >= 0) {
                            (void)spec2;
                            if (!xtd_cssRuleDeclText(
                                    &sheet.m_sheets[src2].m_rules[idx2], buf2,
                                    sizeof(buf2)))
                                continue;
                            xtd_cssWhiteSpaceValue(buf2, &ws);
                        }
                        if (ws >= 0) cx->m_whiteSpace = (int8_t)ws;
                    }
                    if (cx->m_whiteSpace < 0) {
                        int inherited =
                            xtd_cssCtxWhiteSpace(cssStack, cssDepth);
                        cx->m_whiteSpace = (int8_t)inherited;
                    }
                    ++cssDepth;
                }
                (void)cssInheritWs;
                (void)cssInheritLs;
                /* [T2] 非内联元素（内联元素在**压栈后**由各分支应用 ⇒
                 * 作用域回收）、非 pre/title 的字符级声明在此通用应用
                 * （Qt：缺省样式表先于 HTML 属性/内联 style 应用）。
                 * 同一处再叠**内联 style 的字符级声明**：块级标签
                 * （p/div/h1-h6/td/th/未知标签…）没有自己的 style 字符
                 * 应用分支（此前 `<p style="color:…">` 的字符声明被静默
                 * 丢弃、只吃 text-align），若不在此应用，缺省样式表的颜色
                 * 会在块级元素上**倒压**内联 style —— 与 Qt 级联相反。 */
                genericChars = !xtd_cssIsInlineTag(p, tagLen) &&
                               !xtd_nameAt(p, "pre") &&
                               !xtd_nameAt(p, "title");
                if (genericChars) {
                    char styleBuf[256];
                    xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack, depth);
                    if (xtd_attrValue(content, tagEnd, "style", styleBuf,
                                      sizeof(styleBuf))) {
                        xtd_applyCssDeclarations(&cur, NULL, styleBuf);
                        xtd_applyCssFontFamily(&cur, stack, depth, styleBuf);
                        /* [B9B 2026-12-10] `font` 简写（源序语义）。 */
                        xtd_applyCssFontShorthand(&cur, stack, depth, styleBuf);
                    }
                }
                if (xtd_nameAt(p, "b") || xtd_nameAt(p, "strong")) {
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        cur.bold = true;
                    }
                } else if (xtd_nameAt(p, "i") || xtd_nameAt(p, "em")) {
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        cur.italic = true;
                    }
                } else if (xtd_nameAt(p, "u")) {
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        cur.underline = true;
                    }
                } else if (xtd_nameAt(p, "s") || xtd_nameAt(p, "strike") ||
                           xtd_nameAt(p, "del")) {
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        cur.strikeOut = true;
                    }
                } else if (xtd_nameAt(p, "sup")) {
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        cur.superScript = true;
                    }
                } else if (xtd_nameAt(p, "sub")) {
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        cur.subScript = true;
                    }
                } else if (xtd_nameAt(p, "code") || xtd_nameAt(p, "tt") ||
                           xtd_nameAt(p, "kbd") || xtd_nameAt(p, "samp")) {
                    /* [text-document 2026-11-29] 等宽族内联（Qt
                     * QTextHtmlParser 的 standardDeclarationForNode 给
                     * Html_code/Html_tt/Html_kbd/Html_samp 注入
                     * `font-family:monospace`；本机 Qt 6.8.0 探针：
                     * 三者 font().family()=="monospace"、字号沿用正文
                     * 9pt）。压栈后设置 ⇒ 闭合弹回原字族。 */
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        xtd_setFontFamilyName(&cur, stack, depth, "monospace");
                    }
                } else if (xtd_nameAt(p, "var") || xtd_nameAt(p, "cite")) {
                    /* 视觉语义：斜体（Qt 探针 var/cite/dfn/address 均
                     * italic；本层只补任务点名的 var/cite）。 */
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        cur.italic = true;
                    }
                } else if (xtd_nameAt(p, "big") || xtd_nameAt(p, "small")) {
                    /* 相对字号：big=×1.2、small=×0.8（Qt 探针 9pt ⇒
                     * 10.8 / 7.2）。压栈后改 ⇒ 闭合弹回原字号。 */
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        if (xtd_nameAt(p, "big"))
                            xtd_scaleFontSize(self, &cur, 6, 5);
                        else
                            xtd_scaleFontSize(self, &cur, 4, 5);
                    }
                } else if (xtd_nameAt(p, "q")) {
                    /* <q>：Qt 的 QTextHtmlImporter 不插入引号、也不改字符
                     * 格式（本机 Qt 6.8.0 探针 `<p>x<q>y</q>z</p>` ⇒
                     * toPlainText "xyz"）⇒ 本层按下标忽略（无栈、无格式）。
                     * 只吞掉标签本身即可（由尾部统一跳过）。 */
                } else if (xtd_nameAt(p, "nobr")) {
                    /* <nobr>：Qt 只把空白模式设为 NoWrap
                     * （qtexthtmlparser.cpp:2201-2218 的 whitespace:nowrap
                     * 声明）——本层无折行模型 ⇒ 无字符格式可落，登记为
                     * 子集边界（无栈、无格式）。 */
                } else if (xtd_nameAt(p, "font")) {
                    char buf[256];
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        uint32_t color;
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        if (xtd_attrValue(content, tagEnd, "color", buf,
                                          sizeof(buf)) &&
                            xtd_parseColor(buf, &color))
                            cur.fgColor = color;
                        if (xtd_attrValue(content, tagEnd, "size", buf,
                                          sizeof(buf)))
                            xtd_applyFontSize(&cur, buf);
                        /* [GAP-03/04] <font style="..."> CSS 子集：Qt 6.8
                         * 把 style 声明与 HTML 属性一起应用（style 优先）。 */
                        if (xtd_attrValue(content, tagEnd, "style", buf,
                                          sizeof(buf))) {
                            xtd_applyCssDeclarations(&cur, NULL, buf);
                            xtd_applyCssFontFamily(&cur, stack, depth, buf);
                            /* [B9B 2026-12-10] `font` 简写（源序语义）。 */
                            xtd_applyCssFontShorthand(&cur, stack, depth, buf);
                        }
                    }
                } else if (xtd_nameAt(p, "a")) {
                    char buf[512];
                    char nameBuf[512];
                    /* [B6] `<a name="x">` 命名锚点登记（qtexthtmlparser.cpp:
                     * 1759-1761：Html_a 的 name 属性 ⇒ setAnchorNames）。
                     * 登记位置 = 标签处的当前插入点（即锚点后首字符的
                     * 起点）；与内联栈是否可压（depth 溢出）无关——Qt 的
                     * 锚点属性不受嵌套格式深度影响。 */
                    if (xtd_attrValue(content, tagEnd, "name", nameBuf,
                                      sizeof(nameBuf)) &&
                        nameBuf[0])
                        xtd_anchorRegister(self, nameBuf,
                                           xtd_parsePosition(self, blockIdx));
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        if (xtd_attrValue(content, tagEnd, "href", buf,
                                          sizeof(buf)) &&
                            buf[0]) {
                            /* href 对象独立新建。压栈为浅拷贝：旧 href 若
                             * 仍被内联栈条目别名共享（嵌套 <a>）则不释放
                             * （宁漏不悬，同 </pre> 字族恢复口径），弹栈
                             * 恢复时仍指向有效对象，避免双释放。 */
                            if (cur.anchorHref) {
                                int si;
                                bool aliased = false;
                                for (si = 0; si < depth; ++si) {
                                    if (stack[si].anchorHref ==
                                        cur.anchorHref) {
                                        aliased = true;
                                        break;
                                    }
                                }
                                if (!aliased)
                                    XClassDelete(cur.anchorHref);
                            }
                            cur.anchorHref = XString_create_utf8(buf);
                        }
                    }
                } else if (xtd_nameAt(p, "br")) {
                    /* br 继承当前段对齐/标题（对标 Qt：同段内软换行）。 */
                    if (inTable && cellOpen && blockIdx >= 0 &&
                        blockIdx < self->m_blockCount) {
                        /* [B9/SP-04 2026-12-08] 格内 <br> 改**真软换行**：
                         * Qt 的 Html_br 就是往当前块文本里插一个
                         * LineSeparator(U+2028) 字符（qtexthtmlparser.cpp:
                         * 1092-1093 `text = QChar(QChar::LineSeparator)`），
                         * 一格一块的约束不妨碍**块内字符**承载——'\n' 是块
                         * 分隔符不能进片段，但 U+2028 可以（XString 的
                         * UTF-8 校验按合法码点收；toPlainText 侧 U+2028→
                         * '\n' 归一，见 xtd_exportJoinedText 注 ⇒ 格文本
                         * 真换行可查）。旧实现退格成空格（登记项就此收口）。
                         * 渲染端把 U+2028 画成可视换行属布局 lane（leftover）。 */
                        if (pendingSpace && !atBlockStart) {
                            xtd_appendByte(self, blockIdx, ' ', &cur);
                            pendingSpace = false;
                        }
                        xtd_appendSpan(self, blockIdx, "\xE2\x80\xA8", 3,
                                       &cur);
                        atBlockStart = true; /* br 后行首空白剥离（块界同款）。 */
                    } else {
                        int align = 0;
                        int heading = 0;
                        if (blockIdx < self->m_blockCount &&
                            blockIdx < self->m_capacity) {
                            align = self->m_blocks[blockIdx].alignment;
                            heading = self->m_blocks[blockIdx].headingLevel;
                        }
                        xtd_advanceBlock(self, &blockIdx, align, heading,
                                         false, false);
                        atBlockStart = true; /* 块界：剥离后续行首空白。 */
                    }
                } else if (xtd_nameAt(p, "img")) {
                    /* [text-document 2026-11-29] `<img src alt title>`：
                     * Qt 建 **image 片段**（name=src、ImageAltText/
                     * ImageTitle 属性，qtextdocumentfragment.cpp:1070-1092），
                     * 文本占 U+FFFC（本层 image 片段口径同
                     * XTextDocument_characterAt）。
                     * 像素解析：Qt 在**布局期**经 resource provider 查
                     * （本机 Qt 6.8.0 探针：未 addResource 时
                     * resource(ImageResource, src) 为空但片段 name 仍是
                     * src）。本层在**导入期**查资源表/加载缓存
                     * （XTextDocument_resource，Markdown 导入同款）：
                     * 命中即有像素片段；未命中落 alt 文本（有则），
                     * 并把 name 记进解析残余（无像素的图片片段本层无法
                     * 承载——XTDFragment.image==NULL 即非图片片段）。 */
                    char srcBuf[512];
                    char altBuf[512];
                    char titleBuf[512];
                    bool hasSrc = xtd_attrValue(content, tagEnd, "src",
                                                srcBuf, sizeof(srcBuf));
                    bool hasAlt = xtd_attrValue(content, tagEnd, "alt",
                                                altBuf, sizeof(altBuf));
                    bool hasTitle = xtd_attrValue(content, tagEnd, "title",
                                                  titleBuf, sizeof(titleBuf));
                    const XImage* img = NULL;
                    if (hasSrc && srcBuf[0])
                        img = (const XImage*)XTextDocument_resource(
                            self, (int)XTDResourceType_ImageResource, srcBuf);
                    if (img && XImage_width(img) > 0 &&
                        XImage_height(img) > 0) {
                        int fi = XTextDocument_insertImageName(self, srcBuf,
                                                               img);
                        if (fi >= 0 && (hasAlt || hasTitle)) {
                            int bi = self->m_blockCount - 1;
                            XTextDocument_setFragmentImageText(
                                self, bi, fi, hasAlt ? altBuf : NULL,
                                hasTitle ? titleBuf : NULL);
                        }
                    } else if (hasAlt && altBuf[0]) {
                        /* 无像素 ⇒ 用 alt 文本占位（可访问性文本，Qt 的
                         * 图片片段在无像素时也保留 alt 供无障碍/导出读）。 */
                        xtd_appendSpan(self, blockIdx, altBuf,
                                       (int)XStrlen(altBuf), &cur);
                    }
                    pendingSpace = false;
                    atBlockStart = false;
                } else if (xtd_nameAt(p, "hr")) {
                    /* [text-document 2026-11-29] `<hr>`：Qt 建一个**空块**
                     * 并置块格式 `BlockTrailingHorizontalRulerWidth`
                     * （本机 Qt 6.8.0 探针 `<p>a</p><hr><p>b</p>` ⇒
                     * 3 块：a / 空 / b，ruler 属性 true，toPlainText
                     * "a\n\nb"）。本层以 `XTDBlock.isHorizontalRule` 位
                     * 承载同一事实（Markdown 导入/导出共用该位）。
                     * **残余**：布局/绘制画线在 XTextDocumentLayout.c
                     * （非本波文件）——本层只落模型位。
                     * [SP-04 leftover C 2026-12-05 复核] 格内 <hr>：一格
                     * 一块无格内子块承载 ⇒ 不落块位、不另起块（只留词
                     * 间隔），否则表被拆散。 */
                    if (inTable && cellOpen && blockIdx >= 0 &&
                        blockIdx < self->m_blockCount) {
                        xtd_htmlCellMergeBlockStart(self, blockIdx, &cur,
                                                    true);
                        pendingSpace = false;
                        atBlockStart = true;
                    } else {
                        if (!(clearFirst &&
                              xtd_claimStartBlock(self, &blockIdx, 0, 0, false,
                                                  false, &startClaimed)))
                            xtd_advanceBlock(self, &blockIdx, 0, 0, false,
                                             false);
                        XTextDocument_setBlockHorizontalRule(self, blockIdx,
                                                             true);
                        pendingSpace = false;
                        atBlockStart = true;
                    }
                } else if (xtd_nameAt(p, "p") || xtd_nameAt(p, "div")) {
                    char buf[256];
                    /* [T2] 缺省样式表 text-align 是**最低优先级**基线：
                     * 随后的 align 属性与内联 style 依次覆盖。 */
                    int align = xtd_cssApplyAlign(&sheet, &sheetMatch, 0);
                    if (xtd_attrValue(content, tagEnd, "align", buf,
                                      sizeof(buf)))
                        align = xtd_parseAlign(buf);
                    /* [GAP-03/04] style="text-align:..." 覆盖 align 属性
                     * （Qt CSS 优先）。其它声明静默。 */
                    if (xtd_attrValue(content, tagEnd, "style", buf,
                                      sizeof(buf)))
                        xtd_applyCssDeclarations(NULL, &align, buf);
                    if (inTable && cellOpen && blockIdx >= 0 &&
                        blockIdx < self->m_blockCount) {
                        /* [SP-04 leftover C 2026-12-05] 单元格内段落：
                         * 本层一格一块（XTDTableCell.blockIndex）⇒ 不能
                         * 像 Qt 那样在格内另起块（qtextdocumentfragment.cpp:
                         * 1057 起 td 内块建在 cell 里），文本并入当前
                         * 单元格块。toHtml 的 `<td>\n<p>…</p></td>` 由此
                         * 可被**自身导入器**读回；否则 <p> 会开出非单元格
                         * 块 ⇒ 相邻格判据断裂、整张表被拆成每格一张表。
                         * 格内多段是模型外情形：段间以空格相接（有界
                         * 降级，登记）。段落对齐落当前格块（导出侧正是把
                         * 格块对齐写在 <p align>）。 */
                        xtd_htmlCellMergeBlockStart(self, blockIdx, &cur, true);
                        if (align != 0)
                            self->m_blocks[blockIdx].alignment = align;
                        atBlockStart = true;
                    } else {
                        if (!(clearFirst &&
                              xtd_claimStartBlock(self, &blockIdx, align, 0,
                                                  false, false,
                                                  &startClaimed)))
                            xtd_advanceBlock(self, &blockIdx, align, 0,
                                             false, false);
                        atBlockStart = true; /* 块界：剥离后续行首空白。 */
                    }
                    /* [B9/SP-04 2026-12-08] 盒面三属性（margin/padding/
                     * line-height）：样式表命中基线 + 内联 style 覆盖，
                     * 落到本标签承载的块（格内段落到格块——有界承载）。
                     * 布局端暂不消费（leftover 登记）。 */
                    if (blockIdx >= 0 && blockIdx < self->m_blockCount) {
                        xtd_cssApplyBox(&sheet, &sheetMatch,
                                        &self->m_blocks[blockIdx]);
                        if (xtd_attrValue(content, tagEnd, "style", buf,
                                          sizeof(buf)))
                            xtd_applyCssBoxDeclarations(
                                &self->m_blocks[blockIdx], buf);
                    }
                } else if (xtd_headingName(p) > 0) {
                    char buf[256];
                    int level = xtd_headingName(p);
                    /* [T2] 同上：缺省样式表 text-align 先、align 属性覆盖。 */
                    int align = xtd_cssApplyAlign(&sheet, &sheetMatch, 0);
                    if (xtd_attrValue(content, tagEnd, "align", buf,
                                      sizeof(buf)))
                        align = xtd_parseAlign(buf);
                    if (inTable && cellOpen && blockIdx >= 0 &&
                        blockIdx < self->m_blockCount) {
                        /* [SP-04 leftover C 2026-12-05 复核] 格内标题：
                         * 标题级（块级 headingLevel）样式无格内子块承载
                         * ⇒ 文本并入当前格块、只落对齐（有界降级，登记）；
                         * 不另起块（否则表被拆散、格文本丢失）。
                         * [B9/SP-04 2026-12-08] 字号分级改走**字符格式**
                         * （压栈成域 + Qt FontSizeAdjustment 步进换算，
                         * 见 xtd_applyHeadingCharGrade）——格内 h1-h6 与
                         * 混排共存时只有标题段变字号，比整格块级分级更
                         * 贴近 Qt 的可见行为。 */
                        xtd_htmlCellMergeBlockStart(self, blockIdx, &cur,
                                                    true);
                        if (align != 0)
                            self->m_blocks[blockIdx].alignment = align;
                        /* [返修-B9 2026-12-09] 逐帧记录（级别 + 压栈前栈
                         * 深），取代单个 bool：多压/嵌套的 <hN> 各成一帧，
                         * `</hN>` 按级别弹回本帧基线、格关闭按
                         * cellScopeDepth 全量收口（见声明处注）。 */
                        if (cellHeadingCount < XTD_CELL_HEADING_MAX) {
                            int base = depth;
                            if (xtd_openInline(&stack, &stackCap, &cur,
                                               &depth, &overflow,
                                               &overflowTotal)) {
                                xtd_cssApplyChars(&sheet, &sheetMatch, &cur,
                                                  stack, depth);
                                xtd_applyHeadingCharGrade(&cur, level);
                                cellHeadingLevel[cellHeadingCount] = level;
                                cellHeadingBase[cellHeadingCount] = base;
                                ++cellHeadingCount;
                            }
                        } else {
                            /* 记录满：仍按标题分级落格式（可见行为不退
                             * 化），只是 `</hN>` 无从配对——由格关闭收口。 */
                            if (xtd_openInline(&stack, &stackCap, &cur,
                                               &depth, &overflow,
                                               &overflowTotal)) {
                                xtd_cssApplyChars(&sheet, &sheetMatch, &cur,
                                                  stack, depth);
                                xtd_applyHeadingCharGrade(&cur, level);
                            }
                        }
                        atBlockStart = true;
                    } else {
                        if (!(clearFirst &&
                              xtd_claimStartBlock(self, &blockIdx, align,
                                                  level, false, false,
                                                  &startClaimed)))
                            xtd_advanceBlock(self, &blockIdx, align, level,
                                             false, false);
                        atBlockStart = true; /* 块界：剥离后续行首空白。 */
                    }
                    /* [B9/SP-04 2026-12-08] 盒面三属性（同 p/div；格内标题
                     * 落格块——有界承载）。 */
                    if (blockIdx >= 0 && blockIdx < self->m_blockCount) {
                        xtd_cssApplyBox(&sheet, &sheetMatch,
                                        &self->m_blocks[blockIdx]);
                        if (xtd_attrValue(content, tagEnd, "style", buf,
                                          sizeof(buf)))
                            xtd_applyCssBoxDeclarations(
                                &self->m_blocks[blockIdx], buf);
                    }
                } else if (xtd_nameAt(p, "ul")) {
                    /* 嵌套列表（§8.0g5）：上下文栈逐层下压（超深钳制
                     * 在上限层——与内联栈同口径的有界简化）。type/start
                     * 属性按 Qt QTextHtmlParser 同口径落栈。 */
                    if (listDepth < XTD_LIST_MAX_DEPTH) {
                        char buf[32];
                        int cssLs;
                        listStack[listDepth].ordered = false;
                        listStack[listDepth].style = (int)XTDListStyle_Disc;
                        listStack[listDepth].start = 1;
                        listStack[listDepth].suffix = '.';
                        /* [text-document 2026-11-29] `ul{list-style-type:…}`
                         * 作基线（Qt 探针：`ul{list-style-type:square}` ⇒
                         * 列表 style=-3），`type` 属性随后覆盖。 */
                        cssLs = xtd_cssMatchedListStyle(&sheet, &sheetMatch);
                        if (cssLs != -999) listStack[listDepth].style = cssLs;
                        if (xtd_attrValue(content, tagEnd, "type", buf,
                                          sizeof(buf))) {
                            int st;
                            if (xtd_parseListType(buf, &st))
                                listStack[listDepth].style = st;
                        }
                        /* 无 type 属性 ⇒ **恒 Disc**（含嵌套层）：Qt 6.8 在
                           initNode 里给 ul/ol 注入缺省 `list-style` 声明
                           （qtexthtmlparser.cpp:2169-2180 →
                           applyCssDeclarations → setListStyle
                           :1118-1138 置 hasOwnListStyle=true）⇒
                           qtextdocumentfragment.cpp:686 的 nextListStyle
                           分支（Disc→Circle→Square 逐级推进）在启用 CSS
                           的构建里是**死代码**。本机 Qt 6.8.0 offscreen 探针
                           /tmp/b5rev_probe.cpp 实测：三层嵌套 <ul> ⇒
                           style=-1/-1/-1；<ul type="square"> 内嵌无 type
                           的 <ul> ⇒ 子层 -1。故此处不推进样式。 */
                        if (xtd_attrValue(content, tagEnd, "start", buf,
                                          sizeof(buf)))
                            listStack[listDepth].start = xtd_parseIntAttr(buf, 1);
                        ++listDepth;
                        freshAtLevel = listDepth;
                    }
                } else if (xtd_nameAt(p, "ol")) {
                    if (listDepth < XTD_LIST_MAX_DEPTH) {
                        char buf[32];
                        int cssLs;
                        listStack[listDepth].ordered = true;
                        listStack[listDepth].style = (int)XTDListStyle_Decimal;
                        listStack[listDepth].start = 1;
                        listStack[listDepth].suffix = '.';
                        cssLs = xtd_cssMatchedListStyle(&sheet, &sheetMatch);
                        if (cssLs != -999) listStack[listDepth].style = cssLs;
                        if (xtd_attrValue(content, tagEnd, "type", buf,
                                          sizeof(buf))) {
                            int st;
                            if (xtd_parseListType(buf, &st))
                                listStack[listDepth].style = st;
                        }
                        if (xtd_attrValue(content, tagEnd, "start", buf,
                                          sizeof(buf)))
                            listStack[listDepth].start = xtd_parseIntAttr(buf, 1);
                        ++listDepth;
                        freshAtLevel = listDepth;
                    }
                } else if (xtd_nameAt(p, "li")) {
                    bool liOrdered = listDepth > 0 &&
                                     listStack[listDepth - 1].ordered;
                    if (inTable && cellOpen && blockIdx >= 0 &&
                        blockIdx < self->m_blockCount) {
                        /* [SP-04 leftover C 2026-12-05 复核] 格内列表项：
                         * 一格一块 ⇒ 不落列表块位（标记/缩进/分级计数无
                         * 格内子块承载），文本并入当前格块、项间以空格
                         * 分隔（不另起块，否则表被拆散、格文本丢失）。 */
                        xtd_htmlCellMergeBlockStart(self, blockIdx, &cur,
                                                    true);
                    } else {
                        if (!(clearFirst &&
                              xtd_claimStartBlock(self, &blockIdx, 0, 0,
                                                  listDepth > 0, liOrdered,
                                                  &startClaimed)))
                            xtd_advanceBlock(self, &blockIdx, 0, 0,
                                             listDepth > 0, liOrdered);
                        if (listDepth > 0 && blockIdx < self->m_capacity) {
                            const XTDListCtx* lc = &listStack[listDepth - 1];
                            self->m_blocks[blockIdx].indentLevel = listDepth;
                            /* 列表格式三属性 + 「本层列表首个 li」序号重起
                             * 位（渲染侧分级计数用）——与 Markdown 导入
                             * 共用同一写层 xtd_blockApplyListFormat（不双
                             * 份）；本路径是 setHtml 批量导入，不逐块压
                             * 快照/发信号（Qt 用单个编辑块收口，末尾统一
                             * xtd_changed 同口径）。 */
                            xtd_blockApplyListFormat(
                                &self->m_blocks[blockIdx], lc->style,
                                lc->start, lc->suffix,
                                freshAtLevel == listDepth ? true : false);
                        }
                    }
                    freshAtLevel = 0;
                    atBlockStart = true; /* 块界：剥离后续行首空白。 */
                } else if (xtd_nameAt(p, "span")) {
                    /* [GAP-03/04] span CSS 子集：color/background-color/
                     * font-size/font-family/font-weight/font-style/
                     * text-decoration（xtd_applyCssDeclarations +
                     * xtd_applyCssFontFamily）。恒入内联栈保持闭合配对
                     * 平衡；不支持的声明静默忽略。
                     * [T2 2026-11-24] 缺省样式表在**压栈后**应用（作用域
                     * 随 </span> 弹栈回收），内联 style 随后覆盖它。 */
                    char sbuf[256];
                    bool hasStyle = xtd_attrValue(content, tagEnd, "style",
                                                  sbuf, sizeof(sbuf));
                    if (xtd_openInline(&stack, &stackCap, &cur, &depth, &overflow, &overflowTotal)) {
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                        if (hasStyle) {
                            xtd_applyCssDeclarations(&cur, NULL, sbuf);
                            xtd_applyCssFontFamily(&cur, stack, depth, sbuf);
                            /* [B9B 2026-12-10] `font` 简写（源序语义）。 */
                            xtd_applyCssFontShorthand(&cur, stack, depth, sbuf);
                        }
                    }
                } else if (xtd_nameAt(p, "title")) {
                    /* <title> 是 head 元信息：Qt 的 QTextHtmlImporter 对
                     * displayMode==DisplayNone 的 Html_title **只**写
                     * DocumentTitle、不产正文（qtextdocumentfragment.cpp:
                     * 519-525）。本机 Qt 6.8.0 offscreen 探针：
                     * setHtml("<html><head><title>OneTitle</title></head>
                     * <body>b</body></html>") ⇒ toPlainText "b"、
                     * characterCount 2（此前本层把 OneTitle 当正文渲染 ⇒
                     * "OneTitleb"/10）。标题文本（含内部子标签）整段不
                     * 渲染；标题值由 xtd_extractHtmlTitle 独立提取。
                     * 无闭合标签时余下整段按 Qt parser 的 title 文本吞掉。 */
                    const char* close = xtd_findCloseTag(p, "title");
                    if (close) {
                        const char* closeEnd = xtd_tagEnd(close + 1);
                        p = closeEnd ? closeEnd + 1 : close + XStrlen(close);
                    } else {
                        p += XStrlen(p);
                    }
                    continue;
                } else if (xtd_nameAt(p, "pre")) {
                    /* pre 为块级元素（对标 Qt：Html_pre 建块）；开标签前
                     * 的待定空白按块界丢弃。
                     * [SP-04 leftover C 2026-12-05 复核] 格内 <pre>：不另
                     * 起块（一格一块）⇒ 文本并入当前格块；等宽字体族仍
                     * 切换（cur.fontFamily），格内换行/缩进由 inPre 的
                     * 空白保真规则负责。 */
                    if (inTable && cellOpen && blockIdx >= 0 &&
                        blockIdx < self->m_blockCount) {
                        xtd_htmlCellMergeBlockStart(self, blockIdx, &cur,
                                                    true);
                    } else if (!(clearFirst &&
                                 xtd_claimStartBlock(self, &blockIdx, 0, 0,
                                                     false, false,
                                                     &startClaimed))) {
                        xtd_advanceBlock(self, &blockIdx, 0, 0,
                                         false, false);
                    }
                    pendingSpace = false;
                    atBlockStart = true;
                    if (!inPre) {
                        /* 字体族切为 monospace（对标 Qt Html_pre；字体层
                         * 解析不到时按默认字体回退）；原字体族留存退出
                         * 恢复。串创建失败则保持原字体（仅失等宽）。 */
                        preSavedFamily = cur.fontFamily;
                        cur.fontFamily = XString_create_utf8("monospace");
                        inPre = true;
                        /* [T2 2026-11-24] 缺省样式表在 `<pre>` 的 UA
                         * monospace 之后应用（Qt：standardDeclarationForNode
                         * 先、样式表声明后，同 origin 后者覆盖）⇒ 样式表
                         * 的 font-family 可覆盖等宽。 */
                        xtd_cssApplyChars(&sheet, &sheetMatch, &cur, stack,
                                          depth);
                    }
                } else if (xtd_nameAt(p, "table")) {
                    /* [GAP-03/04] 表格开始（有界子集）：重置行列计数，
                     * 后续 <tr>/<td>/<th> 逐格开块注册进表格容器。表格前
                     * 的待定空白按块界丢弃。
                     * [SP-04 2026-12-05] 表级基础属性（border/cellspacing/
                     * cellpadding/align）：Qt qtexthtmlparser.cpp:1808-1834
                     * 逐属性落 QTextTableFormat（qtextdocumentfragment.cpp:
                     * 990-1002）；无属性时 Qt 6.8.0 探针缺省为
                     * border=0/cellSpacing=2/cellPadding=0/align=0。
                     * [SP-04 leftover C 2026-12-05] `style` 的
                     * border-collapse 同批解析（Qt QCss 声明 →
                     * node.borderCollapse，qtexthtmlparser.cpp:1246-1248；
                     * 只认 collapse，separate/缺省皆 false）。 */
                    char abuf[64];
                    char sbuf[256];
                    int iv;
                    inTable = true;
                    tableRow = -1;
                    tableCol = 0;
                    cellOpen = false;
                    htmlTableIndex = -1;
                    htmlLastCellBlock = -1;
                    htmlTableManual = false;
                    htmlTableRowCount = 0;
                    htmlTableFirstIndex = self->m_tableCount;
                    htmlRowBgSet = false;
                    XMemset(htmlRowSpanUntil, 0, sizeof(htmlRowSpanUntil));
                    htmlTableBorder = 0;
                    htmlTableCellSpacing = 2;
                    htmlTableCellPadding = 0;
                    htmlTableAlign = 0;
                    htmlTableCollapse = false;
                    /* [B9B 2026-12-10] CSS `border` 简写 / `border-width`
                     * 长手的**宽度分量** → 表格边框槽。级联序与 Qt 一致：
                     * 样式表（UA→author 按权重升序）→ 内联 style →
                     * HTML border 属性仅在前两者未给非零宽时补
                     * （Qt attr 守卫 qtexthtmlparser.cpp:1810-1811
                     * `if (key == "border" && !node->tableBorder)`）。
                     * 色/线型分量 X 无槽（渲染层缺口，登记）。 */
                    xtd_cssApplyTableBorder(&sheet, &sheetMatch,
                                            &htmlTableBorder);
                    if (xtd_attrValue(content, tagEnd, "style", sbuf,
                                      sizeof(sbuf))) {
                        if (xtd_styleValue(sbuf, "border", abuf,
                                           sizeof(abuf)) &&
                            xtd_cssBorderWidthPx(abuf, &iv))
                            htmlTableBorder = iv < 0 ? 0 : iv;
                        if (xtd_styleValue(sbuf, "border-width", abuf,
                                           sizeof(abuf)) &&
                            xtd_cssBorderWidthPx(abuf, &iv))
                            htmlTableBorder = iv < 0 ? 0 : iv;
                        if (xtd_styleValue(sbuf, "border-collapse", abuf,
                                           sizeof(abuf)))
                            htmlTableCollapse = xtd_ieqStr(abuf, "collapse");
                    }
                    if (htmlTableBorder == 0 &&
                        xtd_attrValue(content, tagEnd, "border", abuf,
                                      sizeof(abuf))) {
                        iv = xtd_parseIntAttr(abuf, 0);
                        htmlTableBorder = iv < 0 ? 0 : iv;
                    }
                    if (xtd_attrValue(content, tagEnd, "cellspacing", abuf,
                                      sizeof(abuf))) {
                        iv = xtd_parseIntAttr(abuf, 2);
                        htmlTableCellSpacing = iv < 0 ? 0 : iv;
                    }
                    if (xtd_attrValue(content, tagEnd, "cellpadding", abuf,
                                      sizeof(abuf))) {
                        iv = xtd_parseIntAttr(abuf, 0);
                        htmlTableCellPadding = iv < 0 ? 0 : iv;
                    }
                    if (xtd_attrValue(content, tagEnd, "align", abuf,
                                      sizeof(abuf)))
                        htmlTableAlign = xtd_parseAlign(abuf);
                    pendingSpace = false;
                    atBlockStart = true;
                } else if (xtd_nameAt(p, "tr")) {
                    /* 新行：行号递增（初值 -1 ⇒ 首行 row=0）、列号归零。
                     * [SP-04] 行底色 bgcolor（Qt Html_tr 分支
                     * qtexthtmlparser.cpp:1778-1787：写 tr 节点字符格式
                     * 背景，子格继承——探针 cell.format().background() 同值）；
                     * 手工网格模式下列游标跳过被前序 rowspan 覆盖的列。 */
                    char abuf[64];
                    if (inTable) {
                        tableRow++;
                        ++htmlTableRowCount;
                        tableCol = 0;
                        cellOpen = false;
                        if (htmlTableManual) {
                            while (tableCol < XTD_MAX_TABLE_ROWS &&
                                   htmlRowSpanUntil[tableCol] > tableRow)
                                ++tableCol;
                        }
                    }
                    htmlRowBg = 0;
                    htmlRowBgSet = false;
                    if (xtd_attrValue(content, tagEnd, "bgcolor", abuf,
                                      sizeof(abuf))) {
                        uint32_t c = 0;
                        if (xtd_parseColor(abuf, &c)) {
                            htmlRowBg = c;
                            htmlRowBgSet = true;
                        }
                    }
                    pendingSpace = false;
                    atBlockStart = true;
                } else if (xtd_nameAt(p, "td") || xtd_nameAt(p, "th")) {
                    /* 单元格：开一个块并注册进表格容器（行优先连续）；
                     * <th> 走表头行粗体（对齐 Qt 的 cell 级格式口径）。
                     * style 的 text-align 落到新块对齐。
                     * [SP-04 2026-12-05] 单元格基础属性：bgcolor（Qt
                     * qtexthtmlparser.cpp:1789-1799 → 探针 cell.format()
                     * 背景）、colspan/rowspan（同文件 :1800-1807 → 文档
                     * 网格合并，qtextdocumentfragment.cpp:1046-1049）。 */
                    char sbuf[256];
                    char abuf[64];
                    int cellRowSpan = 1;
                    int cellColSpan = 1;
                    uint32_t cellBg = 0;
                    bool cellBgSet = false;
                    /* [T2] 缺省样式表 text-align 为最低优先级基线。 */
                    int align = xtd_cssApplyAlign(&sheet, &sheetMatch, 0);
                    bool header = xtd_nameAt(p, "th");
                    if (xtd_attrValue(content, tagEnd, "align", sbuf,
                                      sizeof(sbuf)))
                        align = xtd_parseAlign(sbuf);
                    if (xtd_attrValue(content, tagEnd, "style", sbuf,
                                      sizeof(sbuf)))
                        xtd_applyCssDeclarations(NULL, &align, sbuf);
                    if (xtd_attrValue(content, tagEnd, "bgcolor", abuf,
                                      sizeof(abuf))) {
                        uint32_t c = 0;
                        if (xtd_parseColor(abuf, &c)) {
                            cellBg = c;
                            cellBgSet = true;
                        }
                    }
                    if (xtd_attrValue(content, tagEnd, "colspan", abuf,
                                      sizeof(abuf)))
                        cellColSpan = xtd_parseIntAttr(abuf, 1);
                    if (xtd_attrValue(content, tagEnd, "rowspan", abuf,
                                      sizeof(abuf)))
                        cellRowSpan = xtd_parseIntAttr(abuf, 1);
                    if (inTable && (cellColSpan > 1 || cellRowSpan > 1) &&
                        !htmlTableManual) {
                        /* 首次遇到跨度：切手工网格。此前已注册的格都在
                         * 稠密网格里（无跨度），容器下标由最近格块反查。 */
                        htmlTableManual = true;
                        if (htmlTableIndex < 0 && htmlLastCellBlock >= 0)
                            htmlTableIndex = XTextDocument_tableAtBlock(
                                self, htmlLastCellBlock, NULL, NULL);
                    }
                    if (inTable) {
                        int row = tableRow < 0 ? 0 : tableRow;
                        int col = tableCol;
                        int prevIndex = htmlTableIndex;
                        bool opened = false;
                        if (htmlTableManual) {
                            int k;
                            if (row > XTD_MAX_TABLE_ROWS - 1)
                                row = XTD_MAX_TABLE_ROWS - 1;
                            if (col > XTD_MAX_TABLE_ROWS - 1)
                                col = XTD_MAX_TABLE_ROWS - 1;
                            xtd_htmlClampSpan(row, col, &cellRowSpan,
                                              &cellColSpan);
                            /* 列游标再跳一次：同一行前序格也可能立起
                             * rowspan 覆盖列（防御式，正常已在 <tr> 做过）。 */
                            while (col < XTD_MAX_TABLE_ROWS &&
                                   htmlRowSpanUntil[col] > row)
                                ++col;
                            xtd_htmlClampSpan(row, col, &cellRowSpan,
                                              &cellColSpan);
                            xtd_advanceBlock(self, &blockIdx, align, 0, false,
                                             false);
                            if (blockIdx >= 0 &&
                                blockIdx < self->m_blockCount &&
                                blockIdx < self->m_capacity) {
                                xtd_editBeforeChange(self);
                                if (xtd_htmlTablePlaceCell(
                                        self, &htmlTableIndex, blockIdx, row,
                                        col, cellRowSpan, cellColSpan)) {
                                    int effRowSpan = cellRowSpan;
                                    int effColSpan = cellColSpan;
                                    /* 覆盖格标记失败（预算/分配）⇒ 回滚主格
                                     * 跨度：不留「有跨度、无覆盖格」结构。 */
                                    if (!xtd_htmlTableMarkSpan(
                                            self, htmlTableIndex, row, col,
                                            cellRowSpan, cellColSpan)) {
                                        XTDTable* mt = XTextDocument_tableAt(
                                            self, htmlTableIndex);
                                        effRowSpan = 1;
                                        effColSpan = 1;
                                        if (mt && row < mt->rows &&
                                            col < mt->columns) {
                                            mt->cells[row * mt->columns + col]
                                                .rowSpan = 0;
                                            mt->cells[row * mt->columns + col]
                                                .columnSpan = 0;
                                            xtd_tableSyncBits(self, mt);
                                        }
                                    }
                                    for (k = 0; k < effColSpan; ++k) {
                                        if (col + k <= XTD_MAX_TABLE_ROWS &&
                                            row + effRowSpan >
                                                htmlRowSpanUntil[col + k])
                                            htmlRowSpanUntil[col + k] =
                                                row + effRowSpan;
                                    }
                                    tableCol = col + effColSpan;
                                    htmlLastCellBlock = blockIdx;
                                    opened = true;
                                }
                            }
                        } else if (xtd_htmlOpenCell(self, &blockIdx, row, col,
                                                    align) >= 0) {
                            tableCol++;
                            htmlLastCellBlock = blockIdx;
                            opened = true;
                        }
                        if (opened) {
                            /* [返修-B9 2026-12-09] 新格开：上一格若没写
                             * `</td>`（HTML 容错常见），格内未闭合的内联帧
                             * 必须在此收口，否则会串进本格（Qt 开 td 节点
                             * 时 newNode 到表/行节点下，前一格的兄弟子树
                             * 自然结束，qtexthtmlparser.cpp:660-706）。
                             * cellScopeDepth 记本格开格时的栈深，供
                             * `</td>/</th>/</tr>/</table>` 与新格全量收口。 */
                            xtd_closeCellScope(&cur, stack, &depth, &overflow,
                                               cellScopeDepth);
                            cellHeadingCount = 0;
                            cellScopeDepth = depth;
                            cellOpen = true;
                            /* 非手工路径首格后容器才存在：回填下标（手工
                             * 路径已由 place helper 建容器并回填）。 */
                            if (htmlTableIndex < 0)
                                htmlTableIndex = XTextDocument_tableAtBlock(
                                    self, blockIdx, NULL, NULL);
                            if (prevIndex < 0 && htmlTableIndex >= 0) {
                                /* 首格建表：落表级格式（含 Qt 缺省 +
                                 * `<table style>` 的 border-collapse）。 */
                                xtd_htmlTableApplyFormat(
                                    self, htmlTableIndex, htmlTableBorder,
                                    htmlTableCellSpacing,
                                    htmlTableCellPadding, htmlTableAlign,
                                    htmlTableCollapse);
                            }
                            if (htmlTableIndex >= 0) {
                                int cr = row;
                                int cc = col;
                                XTDTable* t;
                                if (!htmlTableManual)
                                    (void)XTextDocument_tableAtBlock(
                                        self, blockIdx, &cr, &cc);
                                t = XTextDocument_tableAt(self,
                                                          htmlTableIndex);
                                if (t && cr >= 0 && cr < t->rows && cc >= 0 &&
                                    cc < t->columns) {
                                    uint32_t bg = 0;
                                    bool hasBg = false;
                                    if (cellBgSet) {
                                        bg = cellBg;
                                        hasBg = true;
                                    } else if (htmlRowBgSet) {
                                        bg = htmlRowBg;
                                        hasBg = true;
                                    }
                                    if (hasBg)
                                        t->cells[cr * t->columns + cc]
                                            .fmt.bgColor = bg;
                                }
                            }
                            if (header &&
                                xtd_openInline(&stack, &stackCap, &cur, &depth,
                                               &overflow, &overflowTotal)) {
                                cur.bold = true;
                            }
                            /* [B9/SP-04 2026-12-08] 单元格块同样接收盒面
                             * 三属性（`<td style="padding:…">` 与样式表
                             * `td{…}` 命中）：样式表基线先、内联 style 后
                             * （CSS 级联序，与 p/div 同款）。 */
                            xtd_cssApplyBox(&sheet, &sheetMatch,
                                            &self->m_blocks[blockIdx]);
                            if (xtd_attrValue(content, tagEnd, "style", sbuf,
                                              sizeof(sbuf)))
                                xtd_applyCssBoxDeclarations(
                                    &self->m_blocks[blockIdx], sbuf);
                        }
                    }
                    pendingSpace = false;
                    atBlockStart = true;
                }
                /* [B6] 任意起始标签的 `id="x"` 命名锚点登记（Qt
                 * qtexthtmlparser.cpp:1907-1910 的通用分支：`id` 属性设
                 * AnchorName，与标签种类无关——`<h2 id>`/`<p id>`/
                 * `<a id>` 同口径）。放在各标签分派**之后**：块级标签
                 * （p/h1-6/li/br/pre）已推进到新块，登记位置即新块起点
                 * （Qt appendBlock 把 namedAnchors 落到块首 charFormat，
                 * qtextdocumentfragment.cpp:1259-1262）。 */
                {
                    char idBuf[512];
                    if (xtd_attrValue(content, tagEnd, "id", idBuf,
                                      sizeof(idBuf)) &&
                        idBuf[0])
                        xtd_anchorRegister(self, idBuf,
                                           xtd_parsePosition(self, blockIdx));
                }
                /* 其余标签（span/img/table/hr 等）整体跳过——子集边界。 */
                p = (*tagEnd) ? tagEnd + 1 : tagEnd;
            }
        } else if (*p == '&') {
            /* 实体产物均为可见字符：先提交待定空格（词间隔语义；
             * 与实体展开、嵌套钳制互不影响）。 */
            const char* entEnd;
            if (tableTailPending) {
                /* [SP-04b] `</table>` 后的首段可见内容：建尾随块（惰性）。 */
                if (!(clearFirst &&
                      xtd_claimStartBlock(self, &blockIdx, 0, 0, false,
                                          false, &startClaimed)))
                    xtd_advanceBlock(self, &blockIdx, 0, 0, false, false);
                tableTailPending = false;
            }
            xtd_flushPendingSpace(self, blockIdx, &cur,
                                  &pendingSpace, &atBlockStart);
            /* [text-document 2026-11-29] 统一走 Qt 6.8.3 实体表
             * （258 条命名实体）+ 任意码点数字引用（`&#NN;`/`&#xHH;`，
             * 多字节/代理对，含 0x80..0x9F 的 windows-1252 映射）。
             * 未命中 ⇒ `&` 字面量透传（Qt 同口径）。 */
            entEnd = xtd_htmlAppendEntity(self, blockIdx, p + 1, &cur);
            if (entEnd != p + 1) {
                p = entEnd;
            } else {
                xtd_appendByte(self, blockIdx, '&', &cur);
                ++p;
            }
        } else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            /* [SP-04b] `</table>` 后的空白：先建尾随块（行首空白随后被
             * atBlockStart 剥离，与 Qt 同——空白不应留在格块里）。 */
            if (tableTailPending) {
                if (!(clearFirst &&
                      xtd_claimStartBlock(self, &blockIdx, 0, 0, false,
                                          false, &startClaimed)))
                    xtd_advanceBlock(self, &blockIdx, 0, 0, false, false);
                tableTailPending = false;
            }
            /* [text-document 2026-11-29] `white-space` 是**可继承**属性
             * （QCss isInheritable，qcssparser.cpp:365-388）：`<pre>` 的
             * WhiteSpacePre 只是它的一个来源；`div{white-space:pre}` 等
             * 祖先声明同样让后代文本保留空白（本机 Qt 6.8.0 探针 probe3
             * WS/INH 段：`div{white-space:pre}` 下 "  a\n  b  " 原样保留）。 */
            if (inPre || xtd_cssCtxWhiteSpace(cssStack, cssDepth) == 1) {
                /* pre 内容区例外（对标 QTextHtmlParser 的 WhiteSpacePre）：
                 * 空白逐字节保真——不折叠、不剥离，缩进/换行原样承载
                 * （空白均为单字节 ASCII，直接整段承载）。 */
                xtd_appendSpan(self, blockIdx, p, 1, &cur);
                ++p;
            } else {
                /* 源空白折叠（对标 QTextHtmlParser 空白处理）：空格/制表/
                 * 回车/换行的连续串延迟合并为单个空格，待下一可见字符
                 * 提交——块界后剥离（atBlockStart）、段尾未提交自然丢弃；
                 * 行内标签两侧的单空格词间隔语义保留（不跨标签丢弃）。 */
                pendingSpace = true;
                ++p;
            }
        } else {
            /* [SP-04b] `</table>` 后的可见文本：建尾随块（惰性）。 */
            if (tableTailPending) {
                if (!(clearFirst &&
                      xtd_claimStartBlock(self, &blockIdx, 0, 0, false,
                                          false, &startClaimed)))
                    xtd_advanceBlock(self, &blockIdx, 0, 0, false, false);
                tableTailPending = false;
            }
            xtd_flushPendingSpace(self, blockIdx, &cur,
                                  &pendingSpace, &atBlockStart);
            if (inPre || xtd_cssCtxWhiteSpace(cssStack, cssDepth) == 1) {
                /* pre 内容区：UTF-8 序列整段保真承载（多字节字符按序列
                 * 推进；等价逐字节不折叠——残序列单字节会被 XString 的
                 * UTF-8 流转换拒收，见 xtd_appendSpan 注）。 */
                int seq = xtd_utf8SeqLen(p);
                xtd_appendSpan(self, blockIdx, p, seq, &cur);
                p += seq;
            } else {
                /* 可见文本与 pre 同口径：UTF-8 序列整段承载。此前逐字节
                 * xtd_appendByte 会把多字节字符拆成残序列，XChar_
                 * fromUtf8Stream 拒收导致 setHtml/appendHtml 静默丢弃
                 * 全部非 ASCII 字符（P0：富文本预览只剩 ASCII 子串）。 */
                int seq = xtd_utf8SeqLen(p);
                xtd_appendSpan(self, blockIdx, p, seq, &cur);
                p += seq;
            }
        }
    }
    /* [SP-04b 2026-12-05] `<style>` 块缓冲收尾释放（规则表已用尽——
     * 后续再无匹配）。来源数溢出时记一条日志（该样式表整块不参与，
     * 与 Qt 无上限的差异登记在 header 注释）。 */
    if (styleOverflow) {
        XPrintf("[XTextDocument] 超出 %d 个 <style> 块上限，后续作者样式表"
                "整块不参与级联（正文不受影响）\n", XTD_CSS_MAX_SOURCES);
    }
    {
        /* 按来源槽遍历 —— sheet[0] 是 UA（规则指向 m_defaultStyleSheet，
         * 无自有缓冲、槽恒 NULL），作者来源槽 [1, sheet.m_count) 各有
         * 一份堆缓冲（空样式表已在解析期即时释放）。 */
        int sbi;
        for (sbi = 0; sbi < sheet.m_count && sbi < XTD_CSS_MAX_SOURCES; ++sbi) {
            if (styleBufs[sbi]) XFree_System(styleBufs[sbi]);
            styleBufs[sbi] = NULL;
        }
        /* [B9/SP-04] 来源表本身（堆数组）随解析收尾释放。 */
        xtd_cssEnvRelease(&sheet);
    }
    /* [SP-04] 文末未闭合的 <table> 同样收口（按已出现的实际 <tr> 数钳
     * 跨度；Qt 无闭合标签时解析器仍按已见 row 节点建表）。 */
    if (inTable) {
        int ti;
        for (ti = htmlTableFirstIndex; ti >= 0 && ti < self->m_tableCount;
             ++ti)
            xtd_htmlTableFinalize(self, ti, htmlTableRowCount);
    }
    /* 文末仍未闭合的 <pre> 按自动闭合处理：恢复进入 pre 前的字体族，
     * 并释放 monospace 串（别名防双释放口径与 </pre> 分支一致：仍被
     * 内联栈条目共享则不释放，宁漏不悬）。 */
    if (inPre) {
        if (cur.fontFamily != preSavedFamily) {
            int si;
            bool aliased = false;
            for (si = 0; si < depth; ++si) {
                if (stack[si].fontFamily == cur.fontFamily) {
                    aliased = true;
                    break;
                }
            }
            if (!aliased && cur.fontFamily)
                XClassDelete(cur.fontFamily);
            cur.fontFamily = preSavedFamily;
        }
        preSavedFamily = NULL;
    }
    /* 收尾：释放解析器仍持有的 href 对象（片段已深拷贝，不受影响）。 */
    if (cur.anchorHref) XClassDelete(cur.anchorHref);
    /* [GAP-03/04] 收尾：未闭合的 span/font CSS font-family 新建串也需
     * 释放（片段已深拷贝）；仍被内联栈条目别名引用则不释放（宁漏不悬，
     * 同 </pre> 口径）。 */
    if (cur.fontFamily) {
        int si;
        bool aliased = false;
        for (si = 0; si < depth; ++si) {
            if (stack[si].fontFamily == cur.fontFamily) {
                aliased = true;
                break;
            }
        }
        if (!aliased) XClassDelete(cur.fontFamily);
    }
    /* 块数钳位：保证 m_blockCount 不越过容量（此前的 <br> 连发路径存在
     * 越界读隐患，见 setPlainText 容量补零修复的同族问题）。 */
    if (self->m_blockCount < 1) self->m_blockCount = 1;
    if (self->m_blockCount > self->m_capacity)
        self->m_blockCount = self->m_capacity;
    /* [text-document 2026-11-29] 文末未闭合元素的字族副本（作用域快照）
     * 必须释放——否则每篇带标签的 HTML 漏一条 XString。 */
    {
        int ci;
        for (ci = 0; ci < cssDepth && ci < XTD_CSS_CTX_MAX; ++ci) {
            if (cssStack[ci].m_savedFamily) {
                XClassDelete(cssStack[ci].m_savedFamily);
                cssStack[ci].m_savedFamily = NULL;
            }
        }
    }
    /* [B9/SP-04] 内联嵌套溢出**打日志**（不再静默——倍增扩容到
     * XTD_INLINE_STACK_MAX=128 层后仍溢出的开启标签按事件计数进
     * overflowTotal；Qt 侧解析栈无上限，本层有界差异显式留痕）。
     * 放在全部栈别名扫描之后（inPre/cur.fontFamily 的防双释放扫描
     * 还要读栈条目）。 */
    if (overflowTotal > 0) {
        XPrintf("[XTextDocument] 内联嵌套超出 %d 层上限（溢出 %d 个标签，"
                "已按平衡闭合丢弃）\n", XTD_INLINE_STACK_MAX, overflowTotal);
    }
    /* [B9/SP-04] 内联格式栈（堆缓冲，可能经倍增搬迁）收尾释放。 */
    if (stack) {
        XFree_System(stack);
        stack = NULL;
        stackCap = 0;
    }
    /* [text-document 2026-11-29] 内部装载路径的**合并信号形状**：
     * setHtml 只发一条 `contentsChange(0, 旧字符数, 新字符数)`
     * （任务书口径；Qt 原生发两条：clear 的 (0,旧,0) + 导入编辑块的
     * (0,0,新)，本机探针 probe1 SETHTML_CC 实测）。
     * **消费端核查**（grep 全树 contentsChange 连接点）：
     * - XTextDocument.c 自身：只发射，不消费；
     * - XTextEdit.c / XPlainTextEdit.c：消费端只做「重排/滚动/脏标记」，
     *   不解释 from/removed/added 的逐步语义（合并后区间更宽但不越界）；
     * - 测试：XTextCursor/XTextCount/XTextDocument* 各自连信号记账，没有
     *   针对 setHtml 的条数断言（grep 确认）。
     * ⇒ 合并安全（不会漏一次「内容变了」的边沿）。 */
    if (replacedChars >= 0)
        xtd_setPreciseChange(self, 0, replacedChars,
                             XTextDocument_characterCountBytes(self));
    xtd_changed(self);
}

/** @brief 解码 title 文本内的 HTML 实体（命名实体 + `&#NN;`/`&#xHH;`
 *         数字引用；正文解析路径另按显示口径折叠空白）。
 *  @details Qt 的 title 取 QTextHtmlParser 文本节点（实体已展开、空白原样
 *           保留）：本机 Qt 6.8.0 探针 `A &amp; B &lt;x&gt;` ⇒
 *           `A & B <x>`；`  One  Title  ` 与含换行的 title 均原样保留。
 *  @param      src/end 源区间 [src,end)。
 *  @param      out 输出缓冲；cap 含终止符。
 *  @return     无返回值（写入 NUL 结尾）。
 */
static void xtd_decodeTitleEntities(const char* src, const char* end,
                                    char* out, size_t cap)
{
    size_t o = 0;
    const char* p = src;
    if (!out || cap == 0) return;
    while (p && p < end && o + 1 < cap) {
        if (*p != '&') {
            out[o++] = *p++;
        } else if (end - p >= 5 && XStrncmp(p, "&amp;", 5) == 0) {
            out[o++] = '&'; p += 5;
        } else if (end - p >= 4 && XStrncmp(p, "&lt;", 4) == 0) {
            out[o++] = '<'; p += 4;
        } else if (end - p >= 4 && XStrncmp(p, "&gt;", 4) == 0) {
            out[o++] = '>'; p += 4;
        } else if (end - p >= 6 && XStrncmp(p, "&quot;", 6) == 0) {
            out[o++] = '"'; p += 6;
        } else if (end - p >= 6 && XStrncmp(p, "&apos;", 6) == 0) {
            out[o++] = '\''; p += 6;
        } else if (end - p >= 5 && XStrncmp(p, "&#39;", 5) == 0) {
            out[o++] = '\''; p += 5;
        } else if (end - p >= 6 && XStrncmp(p, "&nbsp;", 6) == 0) {
            /* Qt 的 title 文本保留 NBSP（本机探针 "A&nbsp;B" ⇒
             * U+0041 U+00A0 U+0042）；正文解析路径折叠为空格是显示口径
             * （xtd_parseHtml），元信息按 Qt 原值承载。 */
            if (o + 2 < cap) { out[o++] = (char)0xC2; out[o++] = (char)0xA0; }
            p += 6;
        } else if (p[1] == '#' && end - p >= 4) {
            /* 数字字符引用 &#NN; / &#xHH;：Qt 的 title 文本按码点展开
             * （探针 "&#20013;" 与 "&#x4E2D;" 均 ⇒ U+4E2D）。编码走框架
             * XChar 流转换（不手搓 UTF-8 合成）。 */
            uint32_t code = 0;
            int digits = 0;
            int hex = (p + 2 < end && (p[2] == 'x' || p[2] == 'X'));
            const char* q = p + 2 + (hex ? 1 : 0);
            while (q < end) {
                int d;
                if (*q >= '0' && *q <= '9') d = *q - '0';
                else if (hex && *q >= 'a' && *q <= 'f') d = *q - 'a' + 10;
                else if (hex && *q >= 'A' && *q <= 'F') d = *q - 'A' + 10;
                else break;
                code = code * (hex ? 16u : 10u) + (uint32_t)d;
                ++digits;
                ++q;
                if (code > 0x10FFFFu) break;
            }
            if (digits > 0 && q < end && *q == ';' && code > 0 &&
                code <= 0x10FFFFu && !(code >= 0xD800u && code <= 0xDFFFu)) {
                XChar units[3];
                int64_t unitCount = XChar_fromUtf32Stream(&code, 1, units, 3);
                if (unitCount > 0) {
                    int64_t wrote = XChar_toUtf8Stream(
                        units, (size_t)unitCount, (uint8_t*)(out + o),
                        cap - o);
                    if (wrote > 0) o += (size_t)wrote;
                }
                p = q + 1;
            } else {
                out[o++] = '&'; ++p;
            }
        } else {
            out[o++] = *p++; /* 未知实体：'&' 字面量透传。 */
        }
    }
    out[o] = '\0';
}

/** @brief 从 HTML 源提取 `<title>` 文本写入 DocumentTitle（对标 Qt）。
 *  @details Qt `QTextDocument::setHtml` = `QTextHtmlImporter(...).import()`
 *           （qtextdocument.cpp:1300-1312），导入时对 `Html_title`
 *           （displayMode == DisplayNone）执行
 *           `doc->setMetaInformation(DocumentTitle, currentNode->text)`
 *           （qtextdocumentfragment.cpp:519-525）。本机 Qt 6.8.0 offscreen
 *           探针：`<title>OneTitle</title>` ⇒ title="OneTitle"；无 title ⇒
 *           ""；大小写标签同效；多个 title ⇒ **最后一个**生效
 *           （"First"/"Second" ⇒ "Second"）；title 内含子标签 ⇒ 只取首个
 *           标签前的文本（`a<b>c</b>` ⇒ "a"）；属性不影响；文本空白原样
 *           保留（不做 trim/折叠）。
 *          `appendHtml` 在 Qt 走 `QTextDocumentFragment::fromHtml`，**不**
 *           改目标文档标题，故本函数只由 setHtml 调用。
 *          子集边界：与正文解析器的朴素标签扫描同源，不识别 script/style
 *           或属性值内的 `<title` 文本（Qt 的 QTextHtmlParser 会跳过这些
 *           节点；本层 HTML 解析子集本身不支持 script/style）。
 *  @param      self 目标文档；html 可为 NULL（无操作）。
 *  @return     无返回值。
 */
static void xtd_extractHtmlTitle(XTextDocument* self, const char* html)
{
    const char* p;
    const char* titleStart = NULL;
    const char* titleEnd = NULL;
    if (!self || !html) return;
    p = html;
    while (*p) {
        const char* lt = XStrchr(p, '<');
        const char* gt;
        const char* q;
        char name[16];
        size_t n = 0;
        if (!lt) break;
        p = lt + 1;
        if (*p == '/' || *p == '!' || *p == '?') {
            /* 闭合标签/注释/处理指令：跳到标签尾继续。 */
            gt = XStrchr(p, '>');
            if (!gt) break;
            p = gt + 1;
            continue;
        }
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) {
            continue;
        }
        q = p;
        while (n + 1 < sizeof(name) &&
               ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z') ||
                (*q >= '0' && *q <= '9'))) {
            name[n++] = *q++;
        }
        name[n] = '\0';
        gt = XStrchr(q, '>');
        if (!gt) break;
        if (XStrcasecmp(name, "title") == 0) {
            if (gt > q && gt[-1] == '/') {
                titleStart = gt + 1; /* 自闭合 <title/> ⇒ 空标题。 */
                titleEnd = gt + 1;
            } else {
                const char* end = XStrchr(gt + 1, '<');
                titleStart = gt + 1;
                titleEnd = end ? end : gt + 1 + XStrlen(gt + 1);
            }
            /* 不提前结束：Qt 多个 <title> 时最后一个生效。 */
        }
        p = gt + 1;
    }
    if (titleStart) {
        size_t rawLen = (size_t)(titleEnd - titleStart);
        char* buf = (char*)XMalloc_System(rawLen + 1);
        if (buf) {
            xtd_decodeTitleEntities(titleStart, titleEnd, buf, rawLen + 1);
            XTextDocument_setMetaInformation(
                self, (int)XTDMetaInformation_DocumentTitle, buf);
            XFree_System(buf);
        }
    }
}

void XTextDocument_setHtml(XTextDocument* self, const char* html)
{
    xtd_parseHtml(self, html, true);
    /* 标题元信息与内容同一次导入（Qt：QTextHtmlImporter::import；
     * 见 xtd_extractHtmlTitle 取证）。clearFirst 的 parseHtml 已把
     * DocumentTitle 清空 ⇒ 无 title 的文档标题保持空串（探针同口径）。 */
    xtd_extractHtmlTitle(self, html);
}

/* ==================== HTML 生成 ==================== */

/** @brief 追加格式化片段到生成缓冲（snprintf 语义；写入越界时钳位，
 *         避免 o 越过容量造成 size_t 下溢）。 */
static void xtd_hPut(char* out, size_t cap, size_t* o, const char* fmt, ...)
{
    va_list ap;
    int n;
    if (!out || !o || cap < 2 || *o + 1 >= cap) return;
    va_start(ap, fmt);
    n = vsnprintf(out + *o, cap - *o, fmt, ap);
    va_end(ap);
    if (n > 0) *o += (size_t)n;
    if (*o >= cap) *o = cap - 1;
}

/** @brief 文本转义写入（& < > 与可选引号；对标 toHtml 实体转义）。
 *  @details [返修-B9 2026-12-09 复核实锅] **U+2028（LINE SEPARATOR，
 *           UTF-8 E2 80 A8）导出为 `<br />`**：Qt 的 QTextHtmlExporter
 *           对片段文本先 toHtmlEscaped 再 `replace(LineSeparator,
 *           "<br />")`（qtextdocument.cpp:3038-3041），否则格内 `<br>`
 *           导入成的 U+2028 在本层导出里是裸 E2 80 A8 字节——任何非本层
 *           消费者（浏览器/其它导入器）看到的是不可见字符而不是换行。
 *           本层同构；E2 80 A8 为三字节定长序列，逐字节扫描时整体跳过
 *           （不依赖 XString 解码，片段文本恒为 UTF-8）。
 *  @note 只处理 U+2028（本层 `<br>` 的承载字符）；U+2029（段落分隔）
 *        不出现在片段文本内（是块边界），字节级不会误配——E2 80 A9 的
 *        第三字节不同。 */
static void xtd_hEscape(char* out, size_t cap, size_t* o, const char* s,
                        bool escapeQuote)
{
    for (; s && *s; ++s) {
        /* 只在**正文**路径转换（属性值 href/src 里出现 U+2028 应当原样
         * 保留，不能变成标签文本）。 */
        if (!escapeQuote && (unsigned char)s[0] == 0xE2u &&
            (unsigned char)s[1] == 0x80u &&
            (unsigned char)s[2] == 0xA8u) {
            xtd_hPut(out, cap, o, "<br />");
            s += 2;
            continue;
        }
        switch (*s) {
        case '<':
            xtd_hPut(out, cap, o, "&lt;");
            break;
        case '>':
            xtd_hPut(out, cap, o, "&gt;");
            break;
        case '&':
            xtd_hPut(out, cap, o, "&amp;");
            break;
        case '"':
            if (escapeQuote) xtd_hPut(out, cap, o, "&quot;");
            else xtd_hPut(out, cap, o, "%c", *s);
            break;
        default:
            xtd_hPut(out, cap, o, "%c", *s);
            break;
        }
    }
}

/** @brief 块级对齐属性（与 xtd_parseAlign 映射互逆；left 为默认不写出）。 */
static void xtd_hAlignAttr(char* out, size_t cap, size_t* o, int alignment)
{
    if (alignment & (int)XTDAlignment_HCenter)
        xtd_hPut(out, cap, o, " align=\"center\"");
    else if (alignment & (int)XTDAlignment_Right)
        xtd_hPut(out, cap, o, " align=\"right\"");
    else if (alignment & (int)XTDAlignment_Justify)
        xtd_hPut(out, cap, o, " align=\"justify\"");
}

/**
 * @brief 颜色值序列化（对齐 Qt QTextHtmlExporter::colorValue，
 *        qtextdocument.cpp:2367-2390）。
 * @details alpha==0xFF ⇒ `#rrggbb`（既有精确串不变，不破坏现有断言）；
 *          alpha<0xFF ⇒ `rgba(r,g,b,a)`：a 为 0..1 小数、最多 6 位小数
 *          且去尾零（同 Qt `QString::number(alphaF,'f',6)` 去尾零口径）。
 *          小数部分用整数运算生成，不依赖 locale 的小数点字符。
 *          [B4A 2026-12-07] 单元格底色此前一律 `%06x` 丢 alpha ⇒
 *          alpha≠0xFF 的底色 setHtml→toHtml→setHtml 不可往返；改由本
 *          助手统一取值格式（**仅单元格底色**；片段级
 *          `<span style="background-color:#...">` 仍按 `%06x`，其 alpha
 *          丢失是已登记的既有 B4A 范围外 leftover）。
 * @note Qt 对 alpha==0 写 `transparent`（qtextdocument.cpp:2377-2378）；
 *       本层写 `rgba(...,0)` 以走同一条 rgba 解析分支往返（`transparent`
 *       在 xtd_parseColor 的具名色表中无槽位）；两者语义都是全透明，
 *       且 `rgba(0,0,0,0)` 解析回 0 ⇒ 与「0=无背景」的既有语义重合。
 */
static void xtd_hColorValue(char* out, size_t cap, uint32_t argb)
{
    unsigned a = (argb >> 24) & 0xFFu;
    unsigned r = (argb >> 16) & 0xFFu;
    unsigned g = (argb >> 8) & 0xFFu;
    unsigned b = argb & 0xFFu;
    if (!out || cap == 0) return;
    if (a == 0xFFu) {
        XSnprintf(out, cap, "#%02x%02x%02x", r, g, b);
        return;
    }
    {
        /* 6 位小数取最近舍入（a*1e6/255 的余数不可能恰为 .5 档，
         * +127 即四舍五入）：导出串再解析回 0..255（最近舍入）时
         * alpha 字节逐位还原；截断会让 254 等档位往返掉 1。
         * alphaF 恒 < 1（a<255）⇒ 整数部恒为 0；**不能**把小数恰为
         * 有限位（如 a=51 ⇒ 0.2、a=102 ⇒ 0.4）当成整数 alpha 直接写
         * 原值（那会写出 `rgba(...,200000)` 这种越界整数，解析侧只认
         * 0..255 整数）⇒ 统一按 0.xxxxxx 承载、去尾零。 */
        unsigned long long scaled =
            ((unsigned long long)a * 1000000ULL + 127ULL) / 255ULL;
        char fb[8];
        int k;
        if (scaled == 0ULL) {
            /* a==0：Qt 去尾零后写 `rgba(...,0)`（qtextdocument.cpp:2370-2376
             * 的 chop 链），本层同形。 */
            XSnprintf(out, cap, "rgba(%u,%u,%u,0)", r, g, b);
            return;
        }
        XSnprintf(fb, sizeof(fb), "%06llu", scaled);
        k = 6;
        while (k > 1 && fb[k - 1] == '0') --k;
        fb[k] = '\0';
        XSnprintf(out, cap, "rgba(%u,%u,%u,0.%s)", r, g, b, fb);
    }
}

/** @brief [B4C 2026-12-07] 浮点 CSS 值导出串：`%g`（最多 6 位有效数字、
 *         去尾零）对齐 Qt `QString::number(qreal)` 缺省口径；并把 locale
 *         小数点归一为 `.`（解析侧 xtd_cssNumber 只认 `.`）。 */
static void xtd_hCssNumber(char* buf, size_t cap, double value)
{
    int i;
    if (!buf || cap == 0) return;
    buf[0] = '\0';
    XSnprintf(buf, cap, "%g", value);
    for (i = 0; buf[i]; ++i) {
        if (buf[i] == ',') {
            buf[i] = '.';
            break;
        }
    }
}

/** @brief 单片段行内序列化（bg/b/i/u/s/sup/sub/font/a/img 子集）。
 * @details 与重构前 toHtml 的片段顺序逐字一致（行为不变），供普通块与
 *          表格单元格共用；图片片段的 `src` 取 XTDFragment.imageName
 *          （对标 QTextHtmlExporter 的 `<img src=...>`，
 *          qtextdocument.cpp:3348-3410 findUrlForImage 的 name 口径）。 */
static void xtd_hFragment(char* out, size_t cap, size_t* o,
                          const XTDFragment* f)
{
    const char* href;
    bool capsSpan = false;
    bool spacingSpan = false;
    if (!f) return;
    href = (f->fmt.anchorHref) ? XString_toUtf8(f->fmt.anchorHref) : NULL;
    if (f->image) {
        /* 图片片段：有资源名写 src（Qt 同），无名图片保留原尺寸降级。 */
        const char* name = f->imageName ? XString_toUtf8(f->imageName) : NULL;
        xtd_hPut(out, cap, o, "<img");
        if (name && name[0]) {
            xtd_hPut(out, cap, o, " src=\"");
            xtd_hEscape(out, cap, o, name, true);
            xtd_hPut(out, cap, o, "\"");
        }
        xtd_hPut(out, cap, o, " width=\"%d\" height=\"%d\">",
                 XImage_width(f->image), XImage_height(f->image));
        return;
    }
    if (f->fmt.bgColor != 0u)
        xtd_hPut(out, cap, o, "<span style=\"background-color:#%06x\">",
                 (unsigned)(f->fmt.bgColor & 0xFFFFFFu));
    /* [SP-05 2026-12-05] 上划线：HTML 无对应标签，用 CSS text-decoration
     * 的 span 包裹（Qt 导出走 style 里的 text-decoration:overline，
     * qtextdocument.cpp:2596-2628）；回读经 xtd_cssTextDecoration 还原。 */
    if (f->fmt.overline)
        xtd_hPut(out, cap, o, "<span style=\"text-decoration:overline\">");
    /* [SP-05b 2026-12-06] capitalization → HTML span（对齐 Qt
       QTextHtmlExporter::emitCharFormatStyle，qtextdocument.cpp:2736-2744：
       AllUppercase→text-transform:uppercase、AllLowercase→lowercase、
       SmallCaps→font-variant:small-caps；Capitalize/MixedCase 原文不写）。
       本层 Capitalize 无 CSS 对应（QCss text-transform 只认 uppercase/
       lowercase/none），如实不写；回读经 xtd_applyCssDeclarations 的
       text-transform/font-variant 还原。 */
    if (f->fmt.capitalizationSet) {
        const char* css = NULL;
        switch (f->fmt.capitalization) {
        case 1: css = "text-transform:uppercase"; break; /* AllUppercase */
        case 2: css = "text-transform:lowercase"; break; /* AllLowercase */
        case 3: css = "font-variant:small-caps"; break;  /* SmallCaps */
        default: break; /* MixedCase/Capitalize：Qt 原文不写 */
        }
        if (css) {
            xtd_hPut(out, cap, o, "<span style=\"");
            xtd_hPut(out, cap, o, css);
            xtd_hPut(out, cap, o, "\">");
            capsSpan = true;
        }
    }
    /* [B4C 2026-12-07] 字距/词距：仅「显式设置过」的片段输出（Qt 属性面
       hasProperty 语义；未设不写 ⇒ 既有精确串逐字节不变）。导出是解析侧
       :2229-2231 的逆映射：
       - letter-spacing 绝对档 `<v>px`；百分比档 `(v/100-1)em`
         （Qt 文档缺省字体 style 的取值映射，qtextdocument.cpp:2456-2465）；
       - word-spacing `<v>px`（Qt emitCharFormatStyle，:2747-2752）。
       本层无「文档缺省字符格式 style」出口，故两属性随片段 span 输出
       （回读经 xtd_applyCssDeclarations 还原；Qt 把 letter-spacing 写在
       body style 的形态登记为 leftover）。 */
    if (f->fmt.letterSpacingSet || f->fmt.wordSpacingSet) {
        char nbuf[32];
        xtd_hPut(out, cap, o, "<span style=\"");
        if (f->fmt.letterSpacingSet) {
            if (f->fmt.letterSpacingAbsolute) {
                xtd_hCssNumber(nbuf, sizeof(nbuf),
                               (double)f->fmt.letterSpacingValue);
                xtd_hPut(out, cap, o, "letter-spacing:%spx;", nbuf);
            } else {
                xtd_hCssNumber(nbuf, sizeof(nbuf),
                               (double)f->fmt.letterSpacingValue / 100.0 -
                                   1.0);
                xtd_hPut(out, cap, o, "letter-spacing:%sem;", nbuf);
            }
        }
        if (f->fmt.wordSpacingSet) {
            xtd_hCssNumber(nbuf, sizeof(nbuf),
                           (double)f->fmt.wordSpacingValue);
            xtd_hPut(out, cap, o, "word-spacing:%spx;", nbuf);
        }
        xtd_hPut(out, cap, o, "\">");
        spacingSpan = true;
    }
    if (f->fmt.bold) xtd_hPut(out, cap, o, "<b>");
    if (f->fmt.italic) xtd_hPut(out, cap, o, "<i>");
    if (f->fmt.underline) xtd_hPut(out, cap, o, "<u>");
    if (f->fmt.strikeOut) xtd_hPut(out, cap, o, "<s>");
    if (f->fmt.superScript) xtd_hPut(out, cap, o, "<sup>");
    if (f->fmt.subScript) xtd_hPut(out, cap, o, "<sub>");
    if (f->fmt.fgColor != 0u && f->fmt.fgColor != 0xFF000000u)
        xtd_hPut(out, cap, o, "<font color=\"#%06x\"",
                 (unsigned)(f->fmt.fgColor & 0xFFFFFFu));
    if (f->fmt.fontPointSize > 0) {
        /* 字号以磅直写（解析侧 1-7 之外按磅承载，互逆）。 */
        if (f->fmt.fgColor != 0u && f->fmt.fgColor != 0xFF000000u)
            xtd_hPut(out, cap, o, " size=\"%d\"", f->fmt.fontPointSize);
        else
            xtd_hPut(out, cap, o, "<font size=\"%d\">", f->fmt.fontPointSize);
    }
    if (f->fmt.fgColor != 0u && f->fmt.fgColor != 0xFF000000u)
        xtd_hPut(out, cap, o, ">");
    if (href && href[0]) {
        xtd_hPut(out, cap, o, "<a href=\"");
        xtd_hEscape(out, cap, o, href, true);
        xtd_hPut(out, cap, o, "\">");
    }
    xtd_hEscape(out, cap, o, xtd_fragText(f), false);
    if (href && href[0]) xtd_hPut(out, cap, o, "</a>");
    if ((f->fmt.fgColor != 0u && f->fmt.fgColor != 0xFF000000u) ||
        f->fmt.fontPointSize > 0)
        xtd_hPut(out, cap, o, "</font>");
    if (f->fmt.strikeOut) xtd_hPut(out, cap, o, "</s>");
    if (f->fmt.subScript) xtd_hPut(out, cap, o, "</sub>");
    if (f->fmt.superScript) xtd_hPut(out, cap, o, "</sup>");
    if (f->fmt.underline) xtd_hPut(out, cap, o, "</u>");
    if (f->fmt.italic) xtd_hPut(out, cap, o, "</i>");
    if (f->fmt.bold) xtd_hPut(out, cap, o, "</b>");
    if (spacingSpan) xtd_hPut(out, cap, o, "</span>"); /* [B4C] 字距/词距 */
    if (capsSpan) xtd_hPut(out, cap, o, "</span>"); /* [SP-05b] 大小写 span */
    if (f->fmt.overline) xtd_hPut(out, cap, o, "</span>");
    if (f->fmt.bgColor != 0u) xtd_hPut(out, cap, o, "</span>");
}

static void xtd_hBlockFragments(char* out, size_t cap, size_t* o,
                                const XTDBlock* blk)
{
    int j;
    for (j = 0; blk && j < blk->fragmentCount; ++j)
        xtd_hFragment(out, cap, o, &blk->fragments[j]);
}

/** @brief 列表开标签的类型属性（对标 Qt QTextHtmlExporter::emitBlock 的
 *         style switch，qtextdocument.cpp:3165-3178）：ul 的 Disc 不写、
 *         Circle/Square 写 type；ol 的 Decimal 不写、Alpha/Roman 四档写。
 * @return 静态字符串（""=不写 type）。 */
static const char* xtd_hListTypeAttr(bool ordered, int style)
{
    if (!ordered) {
        if (style == (int)XTDListStyle_Circle) return " type=\"circle\"";
        if (style == (int)XTDListStyle_Square) return " type=\"square\"";
        return "";
    }
    switch (style) {
    case (int)XTDListStyle_LowerAlpha: return " type=\"a\"";
    case (int)XTDListStyle_UpperAlpha: return " type=\"A\"";
    case (int)XTDListStyle_LowerRoman: return " type=\"i\"";
    case (int)XTDListStyle_UpperRoman: return " type=\"I\"";
    default: return "";
    }
}

/** @brief 列表开标签（对标 Qt 导出文本，探针逐字节）：
 *         `<ul[ type=...] style="margin-top: 0px; ... -qt-list-indent: N;
 *         [-qt-list-number-suffix: ')';]">\n`；ol 的 start!=1 时插
 *         ` start="N"`（qtextdocument.cpp:3165-3220）。 */
static void xtd_hOpenList(char* out, size_t cap, size_t* o, bool ordered,
                          int style, int start, char suffix, int indent)
{
    xtd_hPut(out, cap, o, "<%s%s", ordered ? "ol" : "ul",
             xtd_hListTypeAttr(ordered, style));
    if (ordered && start != 1)
        xtd_hPut(out, cap, o, " start=\"%d\"", start);
    xtd_hPut(out, cap, o,
             " style=\"margin-top: 0px; margin-bottom: 0px; margin-left: 0px;"
             " margin-right: 0px; -qt-list-indent: %d;",
             indent);
    if (ordered && suffix == ')')
        xtd_hPut(out, cap, o, " -qt-list-number-suffix: ')';");
    xtd_hPut(out, cap, o, "\">\n");
}

static void xtd_hCloseList(char* out, size_t cap, size_t* o, bool ordered)
{
    xtd_hPut(out, cap, o, "</%s>", ordered ? "ol" : "ul");
}

/** @brief 列表项开标签（Qt 导出静态样式串，探针逐字节一致）。 */
#define XTD_H_LI_OPEN                                                      \
    "<li style=\" margin-top:6px; margin-bottom:6px; margin-left:0px;"      \
    " margin-right:0px; -qt-block-indent:0; text-indent:0px;\">"

/** @brief [B12] 由单元格块下标反查所属表格索引（toHtml 导出跨度用）。
 *  @details 镜像位 tableRow/tableCol 只记行列、不记表格归属；文档可含多表，
 *           故遍历 m_tables 找承载该块的 cell（continued 格 blockIndex=-1
 *           天然跳过）。返回 -1=非表格块/未找到。O(表数×格数)，toHtml 导出
 *           非热路径，可接受。 */
static int xtd_blockTableIndex(const XTextDocument* self, int blockIndex)
{
    int ti;
    int r;
    int c;
    if (!self || blockIndex < 0) return -1;
    for (ti = 0; ti < self->m_tableCount; ++ti) {
        const XTDTable* t = &self->m_tables[ti];
        if (!t->cells) continue;
        for (r = 0; r < t->rows; ++r)
            for (c = 0; c < t->columns; ++c)
                if (t->cells[r * t->columns + c].blockIndex == blockIndex)
                    return ti;
    }
    return -1;
}

char* XTextDocument_toHtml(const XTextDocument* self)
{
    int i;
    size_t cap = 512, o = 0;
    char* out;
    /* 列表分组状态（按 indentLevel 1..8 分层）：开着的层数 + 每层是否
       有序 + 当前项是否尚未闭合（Qt 把子列表开在父 <li> 内，
       qtextdocument.cpp:3290-3330）。 */
    int openLevel = 0;
    bool lvOrdered[8];
    bool lvItemOpen[8];
    if (!self) return NULL;
    for (i = 0; i < self->m_blockCount; ++i) {
        int j;
        cap += 320; /* 块级标签（列表开/闭 + li 样式串）余量。 */
        cap += (size_t)self->m_blocks[i].fragmentCount * 256;
        for (j = 0; j < self->m_blocks[i].fragmentCount; ++j)
            cap += XStrlen(xtd_fragText(&self->m_blocks[i].fragments[j])) * 6;
    }
    out = (char*)XMalloc_System(cap);
    if (!out) return NULL;
    /* [textdoc 2026-11-26] Qt toHtml 的根帧分支按「根帧格式 == 缺省帧格式
     * （margin = documentMargin）」抉择（qtextdocument.cpp:2506-2513）：
     * 相等 ⇒ emitFrame（无根帧包裹），否则 emitTextFrame（根帧 <table>
     * style="-qt-table-type: root; margin-*:…px"）。**缺省块边距参与**的
     * 正是后者的 defaultFmt.setMargin(doc->documentMargin())——而
     * setDocumentMargin 把同一值同步写进根帧（:783-786）⇒ 两者恒相等
     * ⇒ Qt 恒走 emitFrame，**documentMargin 不改变 toHtml 输出**
     * （本机 Qt 6.8.0 offscreen 探针：margin 4 与 7.5 的 toHtml 字节相同、
     * 无 -qt-table-type；只有绕过 setDocumentMargin 直接改根帧格式才会出现
     * 包裹，本框架无该入口）。故本子集只实现 emitFrame 形态，与 Qt 的
     * 可达输出逐字节同形。 */
    o = (size_t)XSnprintf(out, cap, "<html><body>");
    XMemset(lvOrdered, 0, sizeof(lvOrdered));
    XMemset(lvItemOpen, 0, sizeof(lvItemOpen));
    for (i = 0; i < self->m_blockCount; ++i) {
        const XTDBlock* blk = &self->m_blocks[i];
        /* ---- 表格单元格块：连续同组序列化成 <table><tr><td> ---- */
        if (blk->isTable) {
            int ti = xtd_blockTableIndex(self, i);
            bool groupStart = (i == 0) || !self->m_blocks[i - 1].isTable;
            bool rowStart = groupStart ||
                            self->m_blocks[i - 1].tableRow != blk->tableRow;
            bool groupEnd = (i + 1 >= self->m_blockCount) ||
                            !self->m_blocks[i + 1].isTable;
            if (groupStart) {
                /* [SP-04 leftover C 2026-12-05 / B4D 2026-12-07 收口]
                 * 表级属性读**容器真实字段**导出（Qt QTextHtmlExporter::
                 * emitTable，qtextdocument.cpp:3410-3431：`border=` →
                 * emitFrameStyle 的 `border-collapse:collapse;`
                 * （:3649）→ **emitAlignment（:3421）** →
                 * `cellspacing=`（:3424-3425）→ `cellpadding=`
                 * （:3426-3427），属性顺序同 Qt）。
                 * [B4D 用户拍板「按容器真实值」] **不再按缺省族分流**
                 * （旧实现把 1/0/4/collapse 的容器硬编码成
                 * `<table border="1" style=" border-collapse:collapse;"
                 * cellpadding="4">`，等于不读容器真实值）：border/
                 * cellspacing/cellpadding 一律写容器值，**缺省值也如实
                 * 输出**——尤其 `cellspacing="0"` 不能省：本层导入缺省
                 * cellSpacing=2（qtexthtmlparser.cpp:458 node 缺省），
                 * 省略 0 会让 setHtml->toHtml->setHtml 把 0 洗成 2。
                 * 本模型无 QTextFormat 的 hasProperty 位 ⇒ 以容器值本身
                 * 表达（Qt 对 API 表因 cellSpacing 属性未设而不写
                 * cellspacing；本层统一写出真值，多于 Qt 的只是显式的
                 * 缺省属性，回读语义等价）。
                 * collapse 恒按容器真值写（false 不写 style——否则回读经
                 * xtd_parseHtml 的 border-collapse 解析会把 false 洗成
                 * true）。 */
                const XTDTable* tbl =
                    (ti >= 0 && ti < self->m_tableCount) ? &self->m_tables[ti]
                                                         : NULL;
                /* [B4B 2026-12-07] 表级对齐导出：Qt emitTable 在 frame
                 * style 之后、width/cellspacing 之前调 emitAlignment
                 * （qtextdocument.cpp:3421 -> :2830-2840：AlignLeft/未设
                 * 直接 return，Right/HCenter/Justify 写 align）。此前
                 * 容器 alignment 只进不出 ⇒ align="center" 的 HTML 经
                 * toHtml 再 setHtml 被洗掉。**B4D 保留该取舍**：align
                 * 只在非 Left/0 时输出（Left 不写）。 */
                {
                    /* 容器反查失败时按新建表的 API 缺省（xtd_tableAdd：
                     * 1/0/4/collapse/Left）防御回退，不产出垃圾属性。 */
                    int tblBorder = tbl ? tbl->border : 1;
                    int tblSpacing = tbl ? tbl->cellSpacing : 0;
                    int tblPadding = tbl ? tbl->cellPadding : 4;
                    bool tblCollapse = tbl ? tbl->borderCollapse : true;
                    int tblAlign = tbl ? tbl->alignment : 0;
                    xtd_hPut(out, cap, &o, "<table border=\"%d\"", tblBorder);
                    if (tblCollapse)
                        xtd_hPut(out, cap, &o,
                                 " style=\" border-collapse:collapse;\"");
                    /* 对齐属性落在 Qt 同序位置；与块级导出同源，
                     * Left/未设不写。 */
                    xtd_hAlignAttr(out, cap, &o, tblAlign);
                    xtd_hPut(out, cap, &o,
                             " cellspacing=\"%d\" cellpadding=\"%d\">",
                             tblSpacing, tblPadding);
                }
            }
            if (rowStart) {
                if (!groupStart) xtd_hPut(out, cap, &o, "</tr>\n");
                xtd_hPut(out, cap, &o, "<tr>\n");
            }
            /* [B12] 合并态导出跨度属性（对齐 Qt QTextDocument 的
               toHtml 表格）：主格按 rowSpan/colSpan 写 rowspan/colspan，
               continued 格无承载块、本循环本就不发射 <td>（与主格同语义）。
               反查表格索引走 xtd_blockTableIndex（零结构改动）。
               [SP-04 leftover C] 单元格底色 `bgcolor="#rrggbb"`
               （Qt emitTable 对我格 emitBackgroundAttribute，
               qtextdocument.cpp:3477-3478；值格式同片段的 `%06x`）。 */
            {
                int rs = ti >= 0 ? XTextDocument_tableCellRowSpan(
                                       self, ti, (int)blk->tableRow,
                                       (int)blk->tableCol)
                                 : 0;
                int cs = ti >= 0 ? XTextDocument_tableCellColumnSpan(
                                       self, ti, (int)blk->tableRow,
                                       (int)blk->tableCol)
                                 : 0;
                uint32_t bg = 0;
                if (ti >= 0) {
                    const XTDTableCell* cell = XTextDocument_tableCellAt(
                        self, ti, (int)blk->tableRow, (int)blk->tableCol);
                    if (cell) bg = cell->fmt.bgColor;
                }
                if (rs > 1 && cs > 1)
                    xtd_hPut(out, cap, &o,
                             "<td rowspan=\"%d\" colspan=\"%d\"", rs, cs);
                else if (rs > 1)
                    xtd_hPut(out, cap, &o, "<td rowspan=\"%d\"", rs);
                else if (cs > 1)
                    xtd_hPut(out, cap, &o, "<td colspan=\"%d\"", cs);
                else
                    xtd_hPut(out, cap, &o, "<td");
                if (bg != 0u) {
                    /* [B4A 2026-12-07] 底色按 xtd_hColorValue 取值格式：
                       alpha==0xFF 保持 `#rrggbb`（既有精确串不变），
                       alpha≠0xFF 写 `rgba(r,g,b,a)`（Qt colorValue
                       qtextdocument.cpp:2367-2390）；此前一律 `%06x` 丢
                       alpha ⇒ 带 alpha 的底色不可往返。 */
                    char cbuf[48];
                    xtd_hColorValue(cbuf, sizeof(cbuf), bg);
                    xtd_hPut(out, cap, &o, " bgcolor=\"%s\"", cbuf);
                }
                xtd_hPut(out, cap, &o, ">\n<p");
            }
            xtd_hAlignAttr(out, cap, &o, blk->alignment);
            xtd_hPut(out, cap, &o, ">");
            xtd_hBlockFragments(out, cap, &o, blk);
            xtd_hPut(out, cap, &o, "</p></td>\n");
            if (groupEnd) xtd_hPut(out, cap, &o, "</tr>\n</table>");
            continue;
        }
        if (blk->isListItem) {
            int lvl = blk->indentLevel;
            bool ordered = blk->isOrdered != 0;
            int style = XTextDocument_blockListStyle(self, i);
            int start = XTextDocument_blockListStart(self, i);
            char suffix = XTextDocument_blockListSuffix(self, i);
            if (lvl < 1) lvl = 1;
            if (lvl > 8) lvl = 8;
            /* 退出更深层：闭合该层项与列表（子列表在父 <li> 内）。 */
            while (openLevel > lvl) {
                if (lvItemOpen[openLevel - 1]) {
                    xtd_hPut(out, cap, &o, "</li>");
                    lvItemOpen[openLevel - 1] = false;
                }
                xtd_hCloseList(out, cap, &o, lvOrdered[openLevel - 1]);
                openLevel--;
            }
            /* 进入更深层：先换行再开列表（Qt：父项文本后 `\n<ul...>`）。 */
            while (openLevel < lvl) {
                xtd_hPut(out, cap, &o, "\n");
                xtd_hOpenList(out, cap, &o, ordered, style, start, suffix,
                              openLevel + 1);
                lvOrdered[openLevel] = ordered;
                lvItemOpen[openLevel] = false;
                openLevel++;
            }
            /* 同层：关闭前一项；listFresh=新列表（标记/类型变化）则连列表
               一起闭合重开（Qt 对应新的 QTextList 对象）。 */
            if (lvItemOpen[lvl - 1]) {
                xtd_hPut(out, cap, &o, "</li>");
                lvItemOpen[lvl - 1] = false;
                if (blk->listFresh) {
                    xtd_hCloseList(out, cap, &o, lvOrdered[lvl - 1]);
                    xtd_hPut(out, cap, &o, "\n");
                    xtd_hOpenList(out, cap, &o, ordered, style, start,
                                  suffix, lvl);
                    lvOrdered[lvl - 1] = ordered;
                } else {
                    xtd_hPut(out, cap, &o, "\n");
                }
            }
            xtd_hPut(out, cap, &o, XTD_H_LI_OPEN);
            lvItemOpen[lvl - 1] = true;
            xtd_hBlockFragments(out, cap, &o, blk);
            continue;
        }
        /* ---- 非列表块：先收掉所有开着的列表层 ---- */
        if (openLevel > 0) {
            while (openLevel > 0) {
                if (lvItemOpen[openLevel - 1]) {
                    xtd_hPut(out, cap, &o, "</li>");
                    lvItemOpen[openLevel - 1] = false;
                }
                xtd_hCloseList(out, cap, &o, lvOrdered[openLevel - 1]);
                openLevel--;
            }
            xtd_hPut(out, cap, &o, "\n");
        }
        /* 块级开标签(先写名称与属性,末尾统一补 '>'): */
        if (blk->headingLevel >= 1 && blk->headingLevel <= 6)
            xtd_hPut(out, cap, &o, "<h%d", blk->headingLevel);
        else
            xtd_hPut(out, cap, &o, "<p");
        xtd_hAlignAttr(out, cap, &o, blk->alignment);
        xtd_hPut(out, cap, &o, ">");
        xtd_hBlockFragments(out, cap, &o, blk);
        if (blk->headingLevel >= 1 && blk->headingLevel <= 6)
            xtd_hPut(out, cap, &o, "</h%d>", blk->headingLevel);
        else
            xtd_hPut(out, cap, &o, "</p>");
    }
    /* 文档尾：收掉所有开着的列表层。 */
    while (openLevel > 0) {
        if (lvItemOpen[openLevel - 1]) {
            xtd_hPut(out, cap, &o, "</li>");
            lvItemOpen[openLevel - 1] = false;
        }
        xtd_hCloseList(out, cap, &o, lvOrdered[openLevel - 1]);
        openLevel--;
    }
    xtd_hPut(out, cap, &o, "</body></html>");
    out[o < cap ? o : cap - 1] = '\0';
    return out;
}

/* ==================== 块级格式 ==================== */

void XTextDocument_setBlockAlignment(XTextDocument* self, int blockIndex, int alignment)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    xtd_editBeforeChange(self); /* 编辑块内只压一次栈（导入路径同源）。 */
    self->m_blocks[blockIndex].alignment = alignment;
    xtd_changed(self);
}

int XTextDocument_blockAlignment(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return 0;
    return self->m_blocks[blockIndex].alignment;
}

/* ---- [B9/SP-04 2026-12-08] CSS 盒面三属性读取（margin/padding/
 * line-height）---- HTML/CSS 导入落值（xtd_applyCssBoxDeclarations），
 * 本组只读；越界块/未设边按「未设」口径返回（0/false）。 */

bool XTextDocument_blockMarginSet(const XTextDocument* self, int blockIndex,
                                  int side)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount ||
        side < 0 || side > 3)
        return false;
    return (self->m_blocks[blockIndex].marginSetMask & (1u << side)) != 0;
}

double XTextDocument_blockMargin(const XTextDocument* self, int blockIndex,
                                 int side)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount ||
        side < 0 || side > 3)
        return 0.0;
    return self->m_blocks[blockIndex].margin[side];
}

bool XTextDocument_blockPaddingSet(const XTextDocument* self, int blockIndex,
                                   int side)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount ||
        side < 0 || side > 3)
        return false;
    return (self->m_blocks[blockIndex].paddingSetMask & (1u << side)) != 0;
}

double XTextDocument_blockPadding(const XTextDocument* self, int blockIndex,
                                  int side)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount ||
        side < 0 || side > 3)
        return 0.0;
    return self->m_blocks[blockIndex].padding[side];
}

int XTextDocument_blockLineHeightType(const XTextDocument* self,
                                      int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount)
        return (int)XTDLineHeightType_Unset;
    return (int)self->m_blocks[blockIndex].lineHeightType;
}

double XTextDocument_blockLineHeight(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount)
        return 0.0;
    return self->m_blocks[blockIndex].lineHeightValue;
}

void XTextDocument_setBlockHeadingLevel(XTextDocument* self, int blockIndex, int level)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[blockIndex].headingLevel = level;
    xtd_changed(self);
}

/* ==================== 片段操作 ==================== */

/** @brief 块 bi 的文本起点（文档字符位置；每块各占 1 个块分隔符）。
 *  @details = Σ_{i<bi}(块文本字节 + 1)，与 characterCountBytes 的「每块 +1」
 *           口径同源（本库光标/区间位置空间为 UTF-8 字节，见
 *           XTextDocument_characterCountBytes 注）。越界块（bi ≥ 块数）
 *           返回文档尾 = Σ 全部块 = characterCountBytes（调用方均先校验范围）。
 */
static int xtd_blockTextStart(const XTextDocument* self, int blockIndex)
{
    int i;
    int pos = 0;
    if (!self || !self->m_blocks || blockIndex <= 0) return 0;
    for (i = 0; i < blockIndex && i < self->m_blockCount; ++i)
        pos += xtd_blockCharCount(&self->m_blocks[i]) + 1;
    return pos;
}

int XTextDocument_addFragment(XTextDocument* self, int blockIndex,
                              const char* text, const XTDCharFormat* fmt)
{
    XTDBlock* blk;
    int fi;
    int insertAt;
    int addedLen;
    if (!self || !text || blockIndex < 0 || blockIndex >= self->m_blockCount) return -1;
    blk = &self->m_blocks[blockIndex];
    fi = blk->fragmentCount;
    if (fi >= XTD_MAX_FRAGMENTS_PER_BLOCK) return -1;
    /* 精确区间先取样：插入点是该块**文本尾**（不含块分隔符），
     * added 为插入文本的字节长（Qt 探针："ab|" 尾部 insertText("cd")
     * ⇒ contentsChange(3,0,2)）。 */
    insertAt = xtd_blockTextStart(self, blockIndex) + xtd_blockCharCount(blk);
    addedLen = (int)XStrlen(text);
    /* [text-document 2026-11-29] 走**编辑块感知**入口：块内首编辑只压一次
     * 快照（endEditBlock 回填合并元数据/补齐 undoCommandAdded），块外等价
     * 于直接压栈（既有行为不变）。此前直接 saveSnapshot ⇒ 块内 N 次追加
     * 压 N 步撤销，与 Qt 的 block_part 归步相反。 */
    xtd_editBeforeChange(self);
    XMemset(&blk->fragments[fi], 0, sizeof(XTDFragment));
    blk->fragments[fi].m_fmtPoolIndex = -1; /* 未入池哨兵（池索引 0 起） */
    blk->fragments[fi].text = XString_create_utf8(text);
    if (fmt) xtd_formatAssign(&blk->fragments[fi].fmt, fmt);
    blk->fragmentCount = fi + 1;
    xtd_fragPoolSync(self, blockIndex, fi); /* 影子池登记（等价去重） */
    /* [text-document 2026-11-29] 编辑登记走**编辑块感知**出口：块外等价
     * 于原来的 precise+xtd_changed；块内挂起合并、endEditBlock 统一发射
     * （并让 m_editBlockEdits 计数，避免 endEditBlock 把本块快照当「空块」
     * 弹掉——实测 undo 后文本不退）。
     * 光标口径保持**旧行为**（None ⇒ undo/redo 不动光标，与本入口此前
     * 直接 precise+changed 的既有语义一致）。 */
    xtd_editAfterChange(self, insertAt, 0, addedLen, (int)XTDUndoOp_None,
                        (int)XTDUndoOp_None);
    return fi;
}

int XTextDocument_fragmentCount(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return 0;
    return self->m_blocks[blockIndex].fragmentCount;
}

const XTDFragment* XTextDocument_fragment(const XTextDocument* self, int blockIndex, int fragIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return NULL;
    if (fragIndex < 0 || fragIndex >= self->m_blocks[blockIndex].fragmentCount) return NULL;
    return &self->m_blocks[blockIndex].fragments[fragIndex];
}

/* ==================== 文本插入 ==================== */

/* 【冗余 API 清理 2026-11-11】insertText 已删除（仅转调 addFragment，
 * fragIndex/charOffset 从未生效；Qt 6.8 QTextDocument 无此入口）。 */

void XTextDocument_appendBlock(XTextDocument* self, const XTDCharFormat* fmt)
{
    int fromPos;
    bool appended = false;
    if (!self) return;
    /* 精确区间：在文档尾插入一个块分隔符 ⇒ (旧 characterCountBytes - 1, 0, 1)
     * （Qt 探针："ab" 后 insertBlock ⇒ contentsChange(2,0,1)）。 */
    fromPos = XTextDocument_characterCountBytes(self) - 1;
    /* [text-document 2026-11-29] 编辑块感知入口（块内归一步，见 addFragment
     * 同注）。 */
    xtd_editBeforeChange(self);
    xtd_ensureCapacity(self, self->m_blockCount + 1);
    if (self->m_blockCount < XTD_MAX_BLOCKS) {
        XMemset(&self->m_blocks[self->m_blockCount], 0, sizeof(XTDBlock));
        self->m_blockCount++;
        appended = true;
    }
    (void)fmt;
    /* 块数变化经统一出口发射 blockCountChanged（Qt 信号语义）；编辑登记
     * 走编辑块感知出口（块内挂起合并 ⇒ 一次 endEditBlock 一条 contentsChange）。
     * 未追加（块预算耗尽）时保持既有 xtd_changed 口径，不造零长变更。 */
    if (appended)
        xtd_editAfterChange(self, fromPos, 0, 1, (int)XTDUndoOp_None,
                            (int)XTDUndoOp_None);
    else
        xtd_changed(self);
}

int XTextDocument_insertBlockAtEnd(XTextDocument* self)
{
    int fromPos;
    if (!self || !self->m_blocks) return 0;
    if (self->m_blockCount >= XTD_MAX_BLOCKS) return 0;
    xtd_ensureCapacity(self, self->m_blockCount + 1);
    if (self->m_blockCount >= self->m_capacity) return 0;
    /* 精确区间：文档尾插入一个块分隔符 ⇒ (旧 characterCountBytes - 1, 0, 1)；
     * 新块块首 = 旧 characterCountBytes。 */
    fromPos = XTextDocument_characterCountBytes(self) - 1;
    xtd_editBeforeChange(self); /* 编辑块内只压一次栈（表格导入单步撤销）。 */
    XMemset(&self->m_blocks[self->m_blockCount], 0, sizeof(XTDBlock));
    self->m_blockCount++;
    xtd_editAfterChange(self, fromPos, 0, 1, (int)XTDUndoOp_MoveCursor,
                        (int)XTDUndoOp_KeepCursor);
    return 1;
}

void XTextDocument_appendText(XTextDocument* self, const char* text,
                              const XTDCharFormat* fmt)
{
    XTextDocument_addFragment(self, self->m_blockCount - 1, text, fmt);
}

void XTextDocument_appendHtml(XTextDocument* self, const char* html)
{
    /* 对标 QTextDocument::appendHtml：以既有解析器在文档尾部追加，
     * 不清空既有块（末块非空时另起新段）；子集口径与 setHtml 一致。 */
    if (!self) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈（快照制撤销接线）。 */
    xtd_parseHtml(self, html, false);
}

/* ==================== 图片片段（最小子集） ==================== */

int XTextDocument_insertImage(XTextDocument* self, const XImage* image)
{
    return XTextDocument_insertImageName(self, NULL, image);
}

int XTextDocument_insertImageName(XTextDocument* self, const char* name,
                                  const XImage* image)
{
    XTDBlock* blk;
    XTDFragment* frag;
    int bi;
    int fi;
    if (!self || !self->m_blocks || !image) return -1;
    if (XImage_width(image) <= 0 || XImage_height(image) <= 0) return -1;
    bi = self->m_blockCount - 1;
    if (bi < 0) bi = 0;
    xtd_ensureCapacity(self, bi + 1);
    if (bi >= self->m_capacity) return -1; /* 扩容失败：截断。 */
    if (bi >= self->m_blockCount) self->m_blockCount = bi + 1;
    blk = &self->m_blocks[bi];
    fi = blk->fragmentCount;
    if (fi >= XTD_MAX_FRAGMENTS_PER_BLOCK) return -1;
    xtd_editBeforeChange(self); /* 编辑块内只压一次栈（Markdown 导入单步撤销）。 */
    frag = &blk->fragments[fi];
    XMemset(frag, 0, sizeof(*frag));
    frag->m_fmtPoolIndex = -1; /* 未入池哨兵（池索引 0 起） */
    /* 图片片段：text 恒为空串，公开导出（toPlainText/toRawText）按
     * U+FFFC 占一位（Qt QChar::ObjectReplacementCharacter 同口径，
     * qtextcursor.cpp:2301-2310）；内部字节定位入口不占字节（保住
     * characterCountBytes 的既有位置空间）。image 为文档持有的深拷贝
     * （调用方保留原对象所有权）；imageName 记资源名（Markdown 落盘
     * 元数据）。 */
    frag->text = XString_create_utf8("");
    frag->image = xtd_imageDeepCopy(image);
    if (!frag->text || !frag->image) {
        xtd_fragClear(frag);
        return -1;
    }
    if (name && name[0]) {
        frag->imageName = XString_create_utf8(name);
        if (!frag->imageName) {
            xtd_fragClear(frag);
            return -1;
        }
    }
    blk->fragmentCount = fi + 1;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记（图片片段=零内联格式） */
    xtd_changed(self);
    return fi;
}

/** @brief 在指定文档位置的片段边界插入一个图片片段（insertHtml 片段
 *         合并用；对标 QTextCursor::insertImage 于显式 position）。
 *  @details 与 XTextDocument_insertImageName 的差异只在**落点**：本入口
 *           定位 pos 所在块与块内字节偏移，先把该偏移劈成片段边界
 *           （xtd_blockEnsureFragBoundary，与 insertTextAtFmt 同款前置），
 *           再把图片片段插入该片段槽。Qt 语义：`cursor.insertImage(fmt)`
 *           在光标处写 QChar::ObjectReplacementCharacter
 *           （qtextcursor.cpp:2301-2310）——本层图片片段 text 恒空串、
 *           公开导出按 U+FFFC 占一位（既有图片口径），位置语义一致。
 *           **须在编辑块内调用**（beginEditBlock/endEditBlock 归一步撤销；
 *           块外单独调用即一步）。
 *  @param self 目标文档；NULL/无块/空图返回 false。
 *  @param pos 文档字符位置（越界按 xtd_posLocate 钳位口径 = 末块块尾）。
 *  @param name 资源名（UTF-8；NULL/空串 = 无名图片）。
 *  @param image 源图片（深拷贝持有；NULL/空图返回 false）。
 *  @param alt alt 文本（NULL/空串 = 未设）。
 *  @param title title 文本（NULL/空串 = 未设）。
 *  @return true=已插入；false=参数非法/片段槽满/分配失败（文档不变）。
 */
bool XTextDocument_insertImageAt(XTextDocument* self, int pos,
                                 const char* name, const XImage* image,
                                 const char* alt, const char* title)
{
    XTDBlock* blk;
    XTDFragment* frag;
    int bi = 0;
    int off = 0;
    int insertIdx;
    int i;
    if (!self || !self->m_blocks || !image) return false;
    if (XImage_width(image) <= 0 || XImage_height(image) <= 0) return false;
    if (self->m_blockCount <= 0) return false;
    xtd_posLocate(self, pos, &bi, &off);
    blk = &self->m_blocks[bi];
    if (off > xtd_blockCharCount(blk)) off = xtd_blockCharCount(blk);
    xtd_editBeforeChange(self); /* 编辑块内只压一次栈（调用方已成账）。 */
    /* 偏移先落成片段边界：图片是原子片段，插在文本片段中缝时必须先劈开
     * 该片段（与 xtd_blockInsertRun 同款前置）。 */
    xtd_blockEnsureFragBoundary(self, bi, off);
    blk = &self->m_blocks[bi]; /* 劈分可能重排片段槽 ⇒ 重新取块指针。 */
    insertIdx = xtd_fragAtOffset(blk, off);
    if (blk->fragmentCount >= XTD_MAX_FRAGMENTS_PER_BLOCK) return false;
    /* 片段数组腾位（值语义结构，memmove 安全；尾部腾出的空槽本就无载荷）。 */
    for (i = blk->fragmentCount; i > insertIdx; --i)
        blk->fragments[i] = blk->fragments[i - 1];
    frag = &blk->fragments[insertIdx];
    XMemset(frag, 0, sizeof(*frag));
    frag->m_fmtPoolIndex = -1; /* 未入池哨兵（池索引 0 起） */
    frag->text = XString_create_utf8("");
    frag->image = xtd_imageDeepCopy(image);
    if (!frag->text || !frag->image) {
        xtd_fragClear(frag);
        return false;
    }
    if (name && name[0] && !xtd_fragAssignText(&frag->imageName, name)) {
        xtd_fragClear(frag);
        return false;
    }
    if (!xtd_fragAssignText(&frag->imageAltText, alt) ||
        !xtd_fragAssignText(&frag->imageTitle, title)) {
        xtd_fragClear(frag);
        return false;
    }
    blk->fragmentCount = (uint8_t)(blk->fragmentCount + 1);
    xtd_fragPoolSync(self, bi, insertIdx);
    /* 精确区间登记：图片在 characterCountBytes 空间**不占字节**（既有
     * 图片口径），内容变更边沿由调用方的收尾（endEditBlock）补齐。 */
    xtd_editAfterChange(self, xtd_blockTextStart(self, bi) + off, 0, 0,
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    return true;
}

const char* XTextDocument_fragmentImageName(const XTextDocument* self,
                                            int blockIndex, int fragIndex)
{
    const XTDFragment* f = XTextDocument_fragment(self, blockIndex, fragIndex);
    const char* name;
    if (!f || !f->image || !f->imageName) return "";
    name = XString_toUtf8(f->imageName);
    return name ? name : "";
}

const char* XTextDocument_fragmentImageAltText(const XTextDocument* self,
                                               int blockIndex, int fragIndex)
{
    const XTDFragment* f = XTextDocument_fragment(self, blockIndex, fragIndex);
    const char* alt;
    if (!f || !f->image || !f->imageAltText) return "";
    alt = XString_toUtf8(f->imageAltText);
    return alt ? alt : "";
}

const char* XTextDocument_fragmentImageTitle(const XTextDocument* self,
                                             int blockIndex, int fragIndex)
{
    const XTDFragment* f = XTextDocument_fragment(self, blockIndex, fragIndex);
    const char* title;
    if (!f || !f->image || !f->imageTitle) return "";
    title = XString_toUtf8(f->imageTitle);
    return title ? title : "";
}

/** @brief 把 UTF-8 文本写进片段的槽位（NULL/空串 ⇒ 释放槽位）。
 *  @details 只做「文档拥有字符串」的建立/更新/清除；槽位是 XString*
 *            （对象拥有），与 imageName 同款所有权口径。 */
static bool xtd_fragAssignText(XString** slot, const char* text)
{
    if (!slot) return false;
    if (!text || !text[0]) {
        if (*slot) {
            XClassDelete((XClass*)*slot);
            *slot = NULL;
        }
        return true;
    }
    if (!*slot) {
        *slot = XString_create_utf8(text);
        return *slot != NULL;
    }
    XString_assign_utf8(*slot, text);
    return true;
}

bool XTextDocument_setFragmentImageText(XTextDocument* self, int blockIndex,
                                        int fragIndex, const char* alt,
                                        const char* title)
{
    XTDFragment* f;
    bool ok = true;
    if (!self || !self->m_blocks) return false;
    if (blockIndex < 0 || blockIndex >= self->m_blockCount) return false;
    if (fragIndex < 0 ||
        fragIndex >= (int)self->m_blocks[blockIndex].fragmentCount)
        return false;
    f = &self->m_blocks[blockIndex].fragments[fragIndex];
    if (!f->image) return false; /* 只接受图片片段。 */
    ok = xtd_fragAssignText(&f->imageAltText, alt) && ok;
    ok = xtd_fragAssignText(&f->imageTitle, title) && ok;
    if (ok) {
        /* 元数据变更 ⇒ contentsChanged（Qt：setProperty 走
           QTextDocumentPrivate::setCharFormat 的 documentChange 径；本子集
           不改文本、只置脏）。 */
        xtd_changed(self);
        return true;
    }
    return false;
}

/* ==================== 元信息 ==================== */

void XTextDocument_setMetaInformation(XTextDocument* self, int info, const char* value)
{
    XString** slot = NULL;
    if (!self || !value) return;
    /* 类别数值对标 QTextDocument::MetaInformation（0-3）。 */
    if (info == (int)XTDMetaInformation_DocumentTitle) slot = &self->m_title;
    else if (info == (int)XTDMetaInformation_DocumentUrl) slot = &self->m_url;
    else if (info == (int)XTDMetaInformation_CssMedia) slot = &self->m_cssMedia;
    else if (info == (int)XTDMetaInformation_FrontMatter) slot = &self->m_frontMatter;
    if (slot) {
        if (!*slot) *slot = XString_create();
        if (*slot) XString_assign_utf8(*slot, value);
    }
}

const char* XTextDocument_metaInformation(const XTextDocument* self, int info)
{
    XString* field = NULL;
    const char* text;
    if (!self) return "";
    if (info == (int)XTDMetaInformation_DocumentTitle) field = self->m_title;
    else if (info == (int)XTDMetaInformation_DocumentUrl) field = self->m_url;
    else if (info == (int)XTDMetaInformation_CssMedia) field = self->m_cssMedia;
    else if (info == (int)XTDMetaInformation_FrontMatter) field = self->m_frontMatter;
    if (!field) return "";
    text = XString_toUtf8(field);
    return text ? text : "";
}

/* ==================== 撤销/重做 ==================== */

void XTextDocument_setUndoRedoEnabled(XTextDocument* self, bool enable)
{
    if (!self) return;
    /* 对标 QTextDocumentPrivate::enableUndoRedo：块数上限生效期间禁止
     * 重新启用；禁用时清空撤销栈与重做栈并发射不可用信号。 */
    if (enable && self->m_maximumBlockCount > 0) return;
    self->m_undoRedoEnabled = enable;
    if (!enable) xtd_clearUndoRedoArrays(self);
    xtd_notifyUndoRedo(self);
}
bool XTextDocument_isUndoRedoEnabled(const XTextDocument* self)
{ return self ? self->m_undoRedoEnabled : false; }
bool XTextDocument_isUndoAvailable(const XTextDocument* self)
{
    /* 对标 Qt：undoEnabled 且撤销栈非空（此前误用修改计数）。
     * 单栈（2026-11-29 收口）：命令条目与文本快照同数组 ⇒ 槽数即
     * undoState（Custom 命令入栈即令 undoState>0 ⇒
     * isUndoAvailable()==true，qtextdocument_p.h:182）。 */
    return self ? (self->m_undoRedoEnabled && self->m_undoTop > 0) : false;
}
bool XTextDocument_isRedoAvailable(const XTextDocument* self)
{
    /* 对标 Qt：undoEnabled 且重做栈非空（此前恒 false）。 */
    return self ? (self->m_undoRedoEnabled && self->m_redoTop > 0) : false;
}

/** @brief 清空一侧的栈槽（按 kind 分派释放；[text-document 2026-11-29] 单栈）。
 *  @param redo true=清重做侧、false=清撤销侧。 */
static void xtd_clearStackSide(XTextDocument* self, bool redo)
{
    int i;
    int top;
    if (!self) return;
    top = redo ? self->m_redoTop : self->m_undoTop;
    for (i = 0; i < top; ++i) {
        if (redo) {
            if (self->m_redoKind[i] == (uint8_t)XTDUndoKind_Custom) {
                if (self->m_redoItem[i])
                    XClassDelete((XClass*)self->m_redoItem[i]);
                self->m_redoItem[i] = NULL;
            } else {
                /* 〔AC29〕字节预算：释放前扣减（Custom 条目不可测算 0）。
                 * 释放后指针为 NULL，必须先算后放。 */
                xtd_budgetSub(self, self->m_redoStack[i],
                              self->m_redoTables[i]);
                XFree_System(self->m_redoStack[i]);
                if (self->m_redoTables[i]) XFree_System(self->m_redoTables[i]);
                self->m_redoStack[i] = NULL;
                self->m_redoTables[i] = NULL;
            }
            self->m_redoKind[i] = (uint8_t)XTDUndoKind_Snapshot;
            self->m_redoGroup[i] = 0;
        } else {
            if (self->m_undoKind[i] == (uint8_t)XTDUndoKind_Custom) {
                if (self->m_undoItem[i])
                    XClassDelete((XClass*)self->m_undoItem[i]);
                self->m_undoItem[i] = NULL;
            } else {
                xtd_budgetSub(self, self->m_undoStack[i],
                              self->m_undoTables[i]);
                XFree_System(self->m_undoStack[i]);
                if (self->m_undoTables[i]) XFree_System(self->m_undoTables[i]);
                self->m_undoStack[i] = NULL;
                self->m_undoTables[i] = NULL;
            }
            self->m_undoKind[i] = (uint8_t)XTDUndoKind_Snapshot;
            self->m_undoGroup[i] = 0;
        }
    }
    if (redo) self->m_redoTop = 0;
    else self->m_undoTop = 0;
}

void XTextDocument_clearUndoRedoStacks(XTextDocument* self, int stacks)
{
    bool changed = false;
    if (!self) return;
    /* 对标 QTextDocument::clearUndoRedoStacks：按 Stacks 位组合清栈；
     * 清空导致可用性变化时发射不可用信号（Qt 同语义）。
     * [text-document 2026-11-29] 单栈：两侧都按 kind 分派释放——
     * Custom 槽 XClassDelete 条目（qtextdocument_p.cpp:1077-1097），
     * Snapshot 槽释放快照串 + 表格载荷。 */
    if (stacks & (int)XTDStacks_UndoStack) {
        xtd_clearStackSide(self, false);
        changed = true;
    }
    if (stacks & (int)XTDStacks_RedoStack) {
        xtd_clearStackSide(self, true);
        changed = true;
    }
    if (changed) xtd_notifyUndoRedo(self);
}

int XTextDocument_availableUndoSteps(const XTextDocument* self)
{
    /* 对标 QTextDocumentPrivate::availableUndoSteps（qtextdocument_p.h:185）：
     * 禁用时 0；启用为 undoState。单栈下槽数即 undoState（文本命令压成
     * 一个快照槽、Custom 各占一槽，两边都与 Qt 的命令数对齐）。 */
    return (self && self->m_undoRedoEnabled) ? self->m_undoTop : 0;
}

int XTextDocument_availableRedoSteps(const XTextDocument* self)
{
    /* 复刻 availableRedoSteps（qtextdocument_p.h:186）：undoEnabled ?
     * qMax(undoStack.size()-undoState-1, 0)。单栈映射 size ↔ m_undoTop +
     * m_redoTop、undoState ↔ m_undoTop（搬运守恒）⇒ ≡ m_redoTop-1（夹 0）；
     * 含 Qt 保守 off-by-one（6.8.0 探针 undo 一步后 isRedo==true 而 0 步）。 */
    return (self && self->m_undoRedoEnabled) ? (self->m_redoTop > 1 ? self->m_redoTop - 1 : 0) : 0;
}

/* ==================== 〔2026-12-02 AC30〕撤销栈字节预算（X 独有扩展） ==================== */

void XTextDocument_setUndoBudgetBytes(XTextDocument* self, int64_t budgetBytes)
{
    if (!self) return;
    /* 负值按 0（不限）钳制——预算是「阈值」，没有负语义。 */
    if (budgetBytes < 0) budgetBytes = 0;
    self->m_undoBudgetBytes = budgetBytes;
    /* 收紧预算即时生效：超阈值即淘汰，预算涵盖 undo+redo 两侧、至少保 1 步、0=不限直通。
     * 〔独立覆盖登记〕本即时收紧分支无专属锁直钉；AC27 独立探针 S4 实测 6 步后 set budget 8 ⇒ steps 6→1；仅作覆盖面登记，逻辑未改。 */
    xtd_undoEnforceBudget(self);
}

int64_t XTextDocument_undoBudgetBytes(const XTextDocument* self)
{
    return self ? self->m_undoBudgetBytes : 0;
}

/* ==================== 默认格式 ==================== */

void XTextDocument_setDefaultFormat(XTextDocument* self, const XTDCharFormat* fmt)
{
    /* 每文档独立存储（对标 Qt defaultFont 属性）；此前为全局静态，
     * 多文档互相污染（与撤销栈同族问题）。 */
    if (self && fmt) xtd_formatAssign(&self->m_defaultFormat, fmt);
}
const XTDCharFormat* XTextDocument_defaultFormat(const XTextDocument* self)
{ return self ? &self->m_defaultFormat : NULL; }

/* ==================== §B16 文本格式池公共 API ==================== */

int XTextDocument_allFormats(const XTextDocument* self,
                             const XTextFormat** out, int cap)
{
    int i;
    int n;
    if (!self || !self->m_formatPool) return 0;
    n = xtd_poolCount(self->m_formatPool);
    if (out) {
        int m = n < cap ? n : cap;
        for (i = 0; i < m; ++i) {
            out[i] = (const XTextFormat*)
                XVector_at_base(self->m_formatPool, i);
        }
    }
    return n;
}

int XTextDocument_formatPoolCount(const XTextDocument* self)
{
    return XTextDocument_allFormats(self, NULL, 0);
}

int XTextDocument_fragmentPoolIndex(const XTextDocument* self,
                                    int blockIndex, int fragIndex)
{
    const XTDFragment* f;
    if (!self || !self->m_blocks) return -1;
    if (blockIndex < 0 || blockIndex >= self->m_blockCount) return -1;
    if (fragIndex < 0 || fragIndex >= self->m_blocks[blockIndex].fragmentCount)
        return -1;
    f = &self->m_blocks[blockIndex].fragments[fragIndex];
    return (int)f->m_fmtPoolIndex;
}

/* ==================== §B16 内联格式 ⇄ 属性格式转换桥 ==================== */

void XTextDocument_charFormatToTextFormat(XTextFormat* dst,
                                          const XTDCharFormat* src)
{
    if (!dst) return;
    /* CharFormat 起步、全量重落（确定性映射：同一内联格式恒同属性格式） */
    XTextFormat_init(dst, XTextFormatType_CharFormat);
    if (!src) return;
    if (src->fontFamily) {
        const char* fam = XString_toUtf8(src->fontFamily);
        if (fam && fam[0])
            XTextFormat_setProperty_string(
                dst, XTextFormatProperty_FontFamilies, fam);
    }
    if (src->anchorHref) {
        const char* href = XString_toUtf8(src->anchorHref);
        if (href && href[0])
            XTextFormat_setProperty_string(
                dst, XTextFormatProperty_AnchorHref, href);
    }
    /* bool 组恒落表（false 也落）：内联格式的「显式普通」是确定值。
     * bold→FontWeight：QFont::Normal=400 / QFont::Bold=700。 */
    XTextFormat_setProperty_int(dst, XTextFormatProperty_FontWeight,
                                src->bold ? 700 : 400);
    XTextFormat_setProperty_bool(dst, XTextFormatProperty_FontItalic,
                                 src->italic != 0u);
    /* 下划线落兼容键 FontUnderline（0x2005）——QTextCharFormat::
     * fontUnderline（qtextformat.cpp:1638-1643）的读路径回落分支消费它。 */
    XTextFormat_setProperty_bool(dst, XTextFormatProperty_FontUnderline,
                                 src->underline != 0u);
    XTextFormat_setProperty_bool(dst, XTextFormatProperty_FontStrikeOut,
                                 src->strikeOut != 0u);
    /* [SP-05b 2026-12-06] capitalization/stretch：**未设位不落表**
       （Qt hasProperty 语义：未设 ⇒ 回落文档缺省/字体缺省；与显式设值可辨）。
       键 FontCapitalization=0x1FE0（int，0..4）、FontStretch=0x1FEA（int，
       百分比，100=原样），qtextformat.h:138/:148；值随已设位成对落表。 */
    if (src->capitalizationSet)
        XTextFormat_setProperty_int(
            dst, XTextFormatProperty_FontCapitalization,
            (int)src->capitalization);
    if (src->stretchSet)
        XTextFormat_setProperty_int(
            dst, XTextFormatProperty_FontStretch, src->stretchValue);
    /* [SP-05 2026-12-05] 上划线（Qt FontOverline=0x2006，qtextformat.h:135）。
     * **仅 true 落表**：与色 0=未落同口径——false 不落键，反向桥的
     * boolProperty 缺省 false ⇒ 行为等价，且不改变既有格式池的 bool 组
     * 四属性计数（显式 false 的清除语义由 modifier 属性表自身携带）。 */
    if (src->overline)
        XTextFormat_setProperty_bool(dst, XTextFormatProperty_FontOverline,
                                     true);
    /* [SP-05 2026-12-05] 字距/词距：**未设位不落表**（Qt hasProperty 语义：
       未设 → 回落到字体缺省，与显式 0 可辨）；字距值+类型成对落表
       （FontLetterSpacing=0x1FE1 / FontLetterSpacingType=0x1FE9）。 */
    if (src->letterSpacingSet) {
        XTextFormat_setProperty_double(dst,
                                       XTextFormatProperty_FontLetterSpacing,
                                       (double)src->letterSpacingValue);
        XTextFormat_setProperty_int(dst,
                                    XTextFormatProperty_FontLetterSpacingType,
                                    src->letterSpacingAbsolute ? 1 : 0);
    }
    if (src->wordSpacingSet)
        XTextFormat_setProperty_double(dst,
                                       XTextFormatProperty_FontWordSpacing,
                                       (double)src->wordSpacingValue);
    if (src->superScript) {
        XTextFormat_setProperty_int(
            dst, XTextFormatProperty_TextVerticalAlignment,
            XTextFormatVerticalAlign_SuperScript);
    } else if (src->subScript) {
        XTextFormat_setProperty_int(
            dst, XTextFormatProperty_TextVerticalAlignment,
            XTextFormatVerticalAlign_SubScript);
    }
    /* [基线六行簇 2026-11-30] 已设位的三基线落属性表（键同 Qt
     * qtextformat.h:169-171）；未设位不落表 =「属性未设」语义
     * （hasProperty false ⇒ 消费端回落文档级缺省/内建回落）。 */
    if (src->superScriptBaselineSet)
        XTextFormat_setProperty_double(
            dst, XTextFormatProperty_TextSuperScriptBaseline,
            src->superScriptBaseline);
    if (src->subScriptBaselineSet)
        XTextFormat_setProperty_double(
            dst, XTextFormatProperty_TextSubScriptBaseline,
            src->subScriptBaseline);
    if (src->baselineOffsetSet)
        XTextFormat_setProperty_double(
            dst, XTextFormatProperty_TextBaselineOffset,
            src->baselineOffset);
    /* 色 0=未落（渲染口径：fgColor!=0 才用，同 XTDFragment.fmt 语义） */
    if (src->fgColor != 0u)
        XTextFormat_setProperty_color(dst, XTextFormatProperty_ForegroundBrush,
                                      src->fgColor);
    if (src->bgColor != 0u)
        XTextFormat_setProperty_color(dst, XTextFormatProperty_BackgroundBrush,
                                      src->bgColor);
    if (src->fontPointSize > 0)
        XTextFormat_setProperty_double(dst, XTextFormatProperty_FontPointSize,
                                       src->fontPointSize);
}

void XTextDocument_textFormatToCharFormat(XTDCharFormat* dst,
                                          const XTextFormat* src)
{
    if (!dst) return;
    xtd_formatClear(dst); /* 旧字符串字段先释放（fontFamily/anchorHref 所有者） */
    XMemset(dst, 0, sizeof(*dst));
    if (!src) return;
    {
        const char* fam = XTextCharFormat_fontFamily(src);
        if (fam && fam[0]) dst->fontFamily = XString_create_utf8(fam);
    }
    {
        const char* href =
            XTextFormat_stringProperty(src, XTextFormatProperty_AnchorHref);
        if (href && href[0]) dst->anchorHref = XString_create_utf8(href);
    }
    /* 字重→bold：≥500 视为粗体（QFont::setBold 口径：weight>QFont::Normal） */
    dst->bold = (XTextCharFormat_fontWeight(src) >= 500) ? 1u : 0u;
    dst->italic = XTextCharFormat_fontItalic(src) ? 1u : 0u;
    /* 下划线：TextUnderlineStyle 优先、FontUnderline 兼容键回落——逐字对齐
     * QTextCharFormat::fontUnderline 读序（qtextformat.cpp:1638-1643）。 */
    dst->underline = XTextCharFormat_fontUnderline(src) ? 1u : 0u;
    dst->strikeOut = XTextCharFormat_fontStrikeOut(src) ? 1u : 0u;
    /* [SP-05b 2026-12-06] capitalization/stretch：键存在即已设（hasProperty
       语义，同字距/词距；未设位保持 0 = 回落文档缺省）。 */
    if (XTextFormat_hasProperty(src, XTextFormatProperty_FontCapitalization)) {
        dst->capitalizationSet = 1;
        dst->capitalization = (uint32_t)XTextFormat_intProperty(
            src, XTextFormatProperty_FontCapitalization);
    }
    if (XTextFormat_hasProperty(src, XTextFormatProperty_FontStretch)) {
        dst->stretchSet = 1;
        dst->stretchValue = XTextFormat_intProperty(
            src, XTextFormatProperty_FontStretch);
    }
    /* [SP-05 2026-12-05] 上划线（FontOverline=0x2006）。 */
    dst->overline = XTextFormat_boolProperty(
                        src, XTextFormatProperty_FontOverline) ? 1u : 0u;
    /* [SP-05 2026-12-05] 字距/词距：键存在即已设（hasProperty 语义）；
     * 类型缺省 PercentageSpacing=0（Qt intProperty 缺省；QFont::SpacingType
     * 同值，qfont.h:107-110）。 */
    if (XTextFormat_hasProperty(src, XTextFormatProperty_FontLetterSpacing)) {
        dst->letterSpacingSet = 1;
        dst->letterSpacingValue = (float)XTextFormat_doubleProperty(
            src, XTextFormatProperty_FontLetterSpacing);
        dst->letterSpacingAbsolute =
            XTextFormat_intProperty(src,
                                    XTextFormatProperty_FontLetterSpacingType)
                    == 1
                ? 1
                : 0;
    }
    if (XTextFormat_hasProperty(src, XTextFormatProperty_FontWordSpacing)) {
        dst->wordSpacingSet = 1;
        dst->wordSpacingValue = (float)XTextFormat_doubleProperty(
            src, XTextFormatProperty_FontWordSpacing);
    }
    {
        int va = XTextCharFormat_verticalAlignment(src);
        dst->superScript =
            (va == XTextFormatVerticalAlign_SuperScript) ? 1u : 0u;
        dst->subScript =
            (va == XTextFormatVerticalAlign_SubScript) ? 1u : 0u;
    }
    /* [基线六行簇 2026-11-30] 属性表三基线 → 已设位+值（键在线性表即
     * 已设，对标 hasProperty；键缺省位保持 0 =「属性未设」）。 */
    if (XTextFormat_hasProperty(
            src, XTextFormatProperty_TextSuperScriptBaseline))
        XTDCharFormat_setSuperScriptBaseline(
            dst, XTextCharFormat_superScriptBaseline(src));
    if (XTextFormat_hasProperty(
            src, XTextFormatProperty_TextSubScriptBaseline))
        XTDCharFormat_setSubScriptBaseline(
            dst, XTextCharFormat_subScriptBaseline(src));
    if (XTextFormat_hasProperty(src, XTextFormatProperty_TextBaselineOffset))
        XTDCharFormat_setBaselineOffset(
            dst, XTextCharFormat_baselineOffset(src));
    dst->fgColor = XTextCharFormat_foreground(src);
    dst->bgColor = XTextCharFormat_background(src);
    {
        double ps = XTextCharFormat_fontPointSize(src);
        if (ps > 0.0) {
            int v = (int)(ps + 0.5);
            if (v < 1) v = 1;
            if (v > 96) v = 96; /* xtd_parseFontSize 同款钳制口径 */
            dst->fontPointSize = (uint16_t)v;
        }
    }
}

/* ==================== §B16 内容脏标记（markContentsDirty 族） ==================== */

void XTextDocument_markContentsDirty(XTextDocument* self, int from,
                                     int length)
{
    if (!self) return;
    if (self->m_dirtyFrom < 0) {
        /* 首次登记（qtextdocument_p.cpp:1232-1237） */
        self->m_dirtyFrom = from;
        self->m_dirtyOldLength = length;
        self->m_dirtyLength = length;
    } else {
        /* 区间合并（qtextdocument_p.cpp:1238-1243 逐字移植） */
        int start = (from < self->m_dirtyFrom) ? from : self->m_dirtyFrom;
        int endOld = self->m_dirtyFrom + self->m_dirtyLength;
        int endNew = from + length;
        int end = (endNew > endOld) ? endNew : endOld;
        int diff = end - start - self->m_dirtyLength;
        if (diff < 0) diff = 0;
        self->m_dirtyFrom = start;
        self->m_dirtyOldLength += diff;
        self->m_dirtyLength += diff;
    }
    /* 对标 Qt QTextDocument::markContentsDirty（qtextdocument.cpp:615-625）：
     * documentChange 登记/合并后，**有布局器**时以合并后的三元组通知
     * 布局器 `documentChanged(docChangeFrom, docChangeOldLength,
     * docChangeLength)` 并复位 `docChangeFrom = -1`（布局器已消费脏区）；
     * 无布局器（setDocumentLayout*_ref(NULL)）时保留脏区供查询/后续收口
     * ——Qt 的 `if (d->lout)` 同款。 */
    if (self->m_layout) {
        XTextDocumentLayout_documentChanged(self->m_layout, self->m_dirtyFrom,
                                            self->m_dirtyOldLength,
                                            self->m_dirtyLength);
        XTextDocument_resetContentsDirty(self);
    }
}

bool XTextDocument_isContentsDirty(const XTextDocument* self)
{
    return self && self->m_dirtyFrom >= 0;
}

int XTextDocument_contentsDirtyFrom(const XTextDocument* self)
{
    return self ? self->m_dirtyFrom : -1;
}

int XTextDocument_contentsDirtyLength(const XTextDocument* self)
{
    return self ? self->m_dirtyLength : 0;
}

void XTextDocument_resetContentsDirty(XTextDocument* self)
{
    if (!self) return;
    /* 对齐 Qt 布局器 documentChanged 回调后的复位（qtextdocument.cpp:623） */
    self->m_dirtyFrom = -1;
    self->m_dirtyOldLength = 0;
    self->m_dirtyLength = 0;
}

/* ==================== W2-a 文档级编辑（对标 QTextCursor 的文档侧承载） === */

/** @brief 撤销/重做元数据槽位清成「无元数据」（既有入口的纯文本快照口径）。 */
static void xtd_metaClear(int* from, int* removed, int* added, uint8_t* op)
{
    if (from) *from = 0;
    if (removed) *removed = 0;
    if (added) *added = 0;
    if (op) *op = (uint8_t)XTDUndoOp_None;
}

/** @brief 向指定撤销槽补写元数据（快照与元数据平行数组；插入/删除两侧口径
 *         分挂——一步替换在 Qt 是两条命令各带口径，undo/redo 按命令序两次
 *         调整光标，见结构体注。撤销禁用/无快照时静默——undo 对 None 槽
 *         不动光标，旧行为不变）。
 *  @param slot 目标槽下标（0 起）。块外编辑 = m_undoTop-1；**编辑块内必须
 *         传本块快照的真实槽位**（m_editBlockSnapshotSlot）——块内
 *         appendUndoItem 会在快照之上再压条目槽，栈顶不再属于文本快照
 *         （[text-document 2026-11-29] 单栈收口）。 */
static void xtd_metaFillSlot(XTextDocument* self, int slot, int from,
                             int removed, int added, int opIns, int opRem)
{
    if (!self || !self->m_undoRedoEnabled) return;
    if (slot < 0 || slot >= self->m_undoCapacity) return;
    if (self->m_undoKind[slot] != (uint8_t)XTDUndoKind_Snapshot) return;
    self->m_undoMetaFrom[slot] = from;
    self->m_undoMetaRemoved[slot] = removed;
    self->m_undoMetaAdded[slot] = added;
    self->m_undoMetaOpIns[slot] = (uint8_t)opIns;
    self->m_undoMetaOpRem[slot] = (uint8_t)opRem;
}

/** @brief 向撤销栈顶快照补写元数据（块外编辑路径的便捷入口）。 */
static void xtd_metaFillUndo(XTextDocument* self, int from, int removed,
                             int added, int opIns, int opRem)
{
    if (!self) return;
    xtd_metaFillSlot(self, self->m_undoTop - 1, from, removed, added, opIns,
                     opRem);
}

/** @brief 活动光标映射（Qt QTextCursorPrivate::adjustPosition 的
 *         qtextcursor.cpp:57-94 逐条移植，单光标版）：
 *         pos < from 不动；pos == from 且 KeepCursor 不动；删除方向
 *         (delta<0) 时 pos < from+|delta| 夹到 from，否则随 delta 平移；
 *         插入方向随 delta 平移。映射后钳位并按既有 setCursorPosition
 *         口径（同值早退 + cursorPositionChanged）落盘。 */
static void xtd_adjustActiveCursor(XTextDocument* self, int from, int delta,
                                   int op)
{
    int pos;
    int maxPos;
    if (!self || delta == 0) return;
    pos = self->m_cursorPosition;
    if (pos < from) return;
    if (pos == from && op == (int)XTDUndoOp_KeepCursor) return;
    if (delta < 0 && pos < from - delta)
        pos = from;
    else
        pos += delta;
    maxPos = XTextDocument_characterCountBytes(self) - 1;
    if (maxPos < 0) maxPos = 0;
    if (pos > maxPos) pos = maxPos;
    if (pos < 0) pos = 0;
    XTextDocument_setCursorPosition(self, pos);
}

/**
 * @brief  文档位置 → (块号, 块内字节偏移)。
 * @details 偏移可达「块文本字节长」（= 落在本块分隔符上的块尾光标位，
 *          Qt positionInBlock == length()-1 同口径）；末块分隔符位
 *          = 文档尾（characterCountBytes-1）。越界钳末块块尾。
 */
static void xtd_posLocate(const XTextDocument* self, int pos, int* bi,
                          int* offset)
{
    int i;
    int acc = 0;
    if (bi) *bi = 0;
    if (offset) *offset = 0;
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return;
    if (pos < 0) pos = 0;
    for (i = 0; i < self->m_blockCount; ++i) {
        int n = xtd_blockCharCount(&self->m_blocks[i]);
        if (pos < acc + n + 1) {
            if (bi) *bi = i;
            if (offset) *offset = pos - acc;
            return;
        }
        acc += n + 1;
    }
    /* 越过末块分隔符位：钳末块块尾。 */
    i = self->m_blockCount - 1;
    if (bi) *bi = i;
    if (offset) *offset = xtd_blockCharCount(&self->m_blocks[i]);
}

/** @brief 块内字节偏移 → 片段下标（偏移恰在片段边界 = 后一片段下标；
 *         偏移 == 块长返回 fragmentCount；空块恒 0）。 */
static int xtd_fragAtOffset(const XTDBlock* blk, int offset)
{
    int fi;
    int acc = 0;
    if (!blk || blk->fragmentCount <= 0) return 0;
    for (fi = 0; fi < blk->fragmentCount; ++fi) {
        acc += (int)XStrlen(xtd_fragText(&blk->fragments[fi]));
        if (offset < acc) return fi;
        if (offset == acc) return fi + 1;
    }
    return blk->fragmentCount;
}

/** @brief 相邻同格式文本片段合并（图片片段与空串片段不合——图片是原子
 *         承载；对标 Qt unite 的同格式合并）。池条目不回收（Qt 空洞口径），
 *         合并后末片段重新入池。 */
static void xtd_blockCoalesce(XTextDocument* self, int bi)
{
    XTDBlock* blk;
    int fi;
    int w = 0;
    if (!self || !self->m_blocks) return;
    if (bi < 0 || bi >= self->m_blockCount) return;
    blk = &self->m_blocks[bi];
    for (fi = 0; fi < blk->fragmentCount; ++fi) {
        XTDFragment* cur = &blk->fragments[fi];
        if (w > 0) {
            XTDFragment* prev = &blk->fragments[w - 1];
            if (!prev->image && !cur->image && cur->text &&
                xtd_formatEqual(&prev->fmt, &cur->fmt)) {
                const char* t = xtd_fragText(cur);
                if (!prev->text) prev->text = XString_create();
                if (prev->text) {
                    XString_append_with_length_utf8(prev->text, t,
                                                    (size_t)XStrlen(t));
                    xtd_fragClear(cur);
                    XMemset(cur, 0, sizeof(XTDFragment));
                    continue; /* cur 已并入 prev，不前移写口 */
                }
            }
        }
        if (w != fi) blk->fragments[w] = blk->fragments[fi];
        ++w;
    }
    if (w != blk->fragmentCount) {
        /* 尾部残留槽清零（防析构/清块读到重复指针——裁剪槽位清零同口径）。 */
        XMemset(&blk->fragments[w], 0,
                sizeof(XTDFragment) * (size_t)(blk->fragmentCount - w));
        blk->fragmentCount = (uint8_t)w;
        if (w > 0) xtd_fragPoolSync(self, bi, w - 1);
    }
}

/**
 * @brief  保证块内偏移是片段边界（字节级插删的公共前置：片段横跨 offset
 *         时劈成两段）。旧的「整片段粒度」插删会把新文本插到片段头、把
 *         偏移区间内的片段整段放过——实测 "abcdef" 中缝插 "XY" 得
 *         "XYabcdef"（P0，本轮根修）。
 * @details 劈分走「先建尾、再建头、后换指针」三步，全程只读原缓冲、
 *          不原地改写（XString_assign 同缓冲读写有 realloc 悬挂风险）。
 *          片段槽满时先合并同格式邻段腾位；仍满则保持原边界（格式边界
 *          粗化保文本——有界子集，64 个互异格式片段的单块才触发）。
 */
static void xtd_blockEnsureFragBoundary(XTextDocument* self, int bi,
                                        int offset)
{
    XTDBlock* blk;
    int fi;
    int acc = 0;
    if (!self || !self->m_blocks) return;
    if (bi < 0 || bi >= self->m_blockCount) return;
    blk = &self->m_blocks[bi];
    if (offset < 0) offset = 0;
    if (offset > xtd_blockCharCount(blk)) offset = xtd_blockCharCount(blk);
    if (offset == 0) return; /* 块首恒为边界。 */
    for (fi = 0; fi < blk->fragmentCount; ++fi) {
        int flen = (int)XStrlen(xtd_fragText(&blk->fragments[fi]));
        if (offset > acc && offset < acc + flen) {
            int left = offset - acc;
            int i;
            XTDFragment* tail;
            const char* t;
            XString* head;
            if (blk->fragmentCount >= XTD_MAX_FRAGMENTS_PER_BLOCK) {
                /* 槽满：先合并同格式邻段腾位，再重扫。 */
                int before = blk->fragmentCount;
                xtd_blockCoalesce(self, bi);
                if (blk->fragmentCount == before) return; /* 仍满：粗化。 */
                fi = -1;
                acc = 0;
                continue; /* 重扫（continue 后 for 的 ++fi 回 0）。 */
            }
            /* 劈开片段 fi：[0,left) 留 fi、[left,flen) 移 fi+1。 */
            for (i = blk->fragmentCount; i > fi + 1; --i)
                blk->fragments[i] = blk->fragments[i - 1];
            tail = &blk->fragments[fi + 1];
            XMemset(tail, 0, sizeof(XTDFragment));
            tail->m_fmtPoolIndex = -1;
            xtd_formatAssign(&tail->fmt, &blk->fragments[fi].fmt);
            t = xtd_fragText(&blk->fragments[fi]);
            tail->text = XString_create_with_length_utf8(t + left,
                                                         (size_t)(flen - left));
            head = XString_create_with_length_utf8(t, (size_t)left);
            if (blk->fragments[fi].text)
                XClassDelete(blk->fragments[fi].text); /* 旧缓冲整体退役。 */
            blk->fragments[fi].text = head;
            blk->fragmentCount = (uint8_t)(blk->fragmentCount + 1);
            xtd_fragPoolSync(self, bi, fi);
            xtd_fragPoolSync(self, bi, fi + 1);
            return;
        }
        acc += flen;
        if (offset == acc) return; /* 已是边界。 */
    }
}

/**
 * @brief  块内偏移处插入一段同格式文本。
 * @details 先保证 offset 是片段边界（片段内拆分），再按格式择路：
 *          前邻同格式文本片段 → 直接并入（Qt unite 的插入合并，探针 P2
 *          「AxB 单片段」口径）；否则新建片段插入并触发一次合并扫描。
 *          片段槽满（XTD_MAX_FRAGMENTS_PER_BLOCK）时并入前邻片段保文本
 *          （格式边界丢弃，与解析器池满钳位同口径）。
 * @return 实际写入的字节数；参数非法返回 0。
 */
static int xtd_blockInsertRun(XTextDocument* self, int bi, int offset,
                              const char* utf8, int len,
                              const XTDCharFormat* fmt)
{
    XTDBlock* blk;
    int insertIdx;
    if (!self || !self->m_blocks || !utf8 || len <= 0) return 0;
    if (bi < 0 || bi >= self->m_blockCount) return 0;
    blk = &self->m_blocks[bi];
    if (offset < 0) offset = 0;
    if (offset > xtd_blockCharCount(blk)) offset = xtd_blockCharCount(blk);
    xtd_blockEnsureFragBoundary(self, bi, offset); /* 字节偏移→片段边界。 */
    insertIdx = xtd_fragAtOffset(blk, offset);
    if (insertIdx > 0) {
        XTDFragment* prev = &blk->fragments[insertIdx - 1];
        if (!prev->image && fmt && xtd_formatEqual(&prev->fmt, fmt)) {
            /* 前邻同格式：直接并入（不经新片段）。 */
            if (!prev->text) prev->text = XString_create();
            if (prev->text) {
                XString_append_with_length_utf8(prev->text, utf8, (size_t)len);
                xtd_fragPoolSync(self, bi, insertIdx - 1);
                xtd_blockCoalesce(self, bi); /* 后邻同格式段合拢（Qt unite）。 */
                return len;
            }
        }
    }
    if (blk->fragmentCount >= XTD_MAX_FRAGMENTS_PER_BLOCK) {
        /* 槽满：并入前邻（保文本，格式边界丢弃——池满钳位同口径）。 */
        XTDFragment* pf;
        int pi = (insertIdx > 0) ? insertIdx - 1 : 0;
        if (blk->fragmentCount <= 0) return 0;
        pf = &blk->fragments[pi];
        if (!pf->text) pf->text = XString_create();
        if (pf->text) {
            XString_append_with_length_utf8(pf->text, utf8, (size_t)len);
            xtd_fragPoolSync(self, bi, pi);
            return len;
        }
        return 0;
    }
    {
        int i;
        /* 片段数组腾位（值语义结构，memmove 安全；尾部腾出的空槽本就无载荷）。 */
        for (i = blk->fragmentCount; i > insertIdx; --i)
            blk->fragments[i] = blk->fragments[i - 1];
        XMemset(&blk->fragments[insertIdx], 0, sizeof(XTDFragment));
        blk->fragments[insertIdx].m_fmtPoolIndex = -1;
        blk->fragments[insertIdx].text = XString_create();
        if (blk->fragments[insertIdx].text)
            XString_append_with_length_utf8(blk->fragments[insertIdx].text,
                                            utf8, (size_t)len);
        if (fmt) xtd_formatAssign(&blk->fragments[insertIdx].fmt, fmt);
        blk->fragmentCount = (uint8_t)(blk->fragmentCount + 1);
        xtd_fragPoolSync(self, bi, insertIdx);
        xtd_blockCoalesce(self, bi);
    }
    return len;
}

/**
 * @brief  在块内偏移处插入块分隔符（原块拆成两块，新块=bi+1）。
 * @details 尾部片段 [xtd_fragAtOffset(bi, offset)..) 整体移入新块（指针
 *          所有权随结构拷贝转移，源槽清零防双释放）；新块段属性继承原块
 *          （Qt 探针 N3b：中缝 insertBlock 两块对齐一致）；CSS 类串深拷贝。
 *          块数达上限（XTD_MAX_BLOCKS / 容量）时拒绝拆分（返回 false，
 *          调用方按「分隔符丢弃」口径继续——有界子集）。
 */
static bool xtd_blockSplitAt(XTextDocument* self, int bi, int offset)
{
    XTDBlock* blk;
    XTDBlock* nb;
    int insertIdx;
    int moved;
    if (!self || !self->m_blocks) return false;
    if (bi < 0 || bi >= self->m_blockCount) return false;
    if (self->m_blockCount >= XTD_MAX_BLOCKS) return false;
    xtd_ensureCapacity(self, self->m_blockCount + 1);
    if (self->m_blockCount >= self->m_capacity) return false;
    blk = &self->m_blocks[bi];
    /* [B3] 表格单元格块**一律拒绝拆块**（不区分是否在编辑块内）：本层一格
     * 只承载一个块，新块不属于任何格 ⇒ 表内出现游离块（渲染被整表消费跳过
     * ⇒ 不可见文本）。Markdown 导入改用文档尾追加建格（XMarkdownParser.c
     * xmd_openTableBlock），不再依赖拆格；XTextCursor_insertBlock 有选区时
     * 会先 beginEditBlock（旧放行条件因此挡不住，复习 ③ 实测）。 */
    if (blk->isTable) return false;
    if (offset < 0) offset = 0;
    if (offset > xtd_blockCharCount(blk)) offset = xtd_blockCharCount(blk);
    xtd_blockEnsureFragBoundary(self, bi, offset); /* 偏移落成片段边界。 */
    insertIdx = xtd_fragAtOffset(blk, offset);
    /* 1. 先把老块 [bi+1, blockCount) 整体后移到 [bi+2, blockCount+1)
     *    （腾出新块槽；必须在填新块**之前**——否则新块会被当作源一起挪走、
     *    老块既丢载荷又泄漏，实测 P9 段）。 */
    if (bi + 1 < self->m_blockCount) {
        XMemmove(&self->m_blocks[bi + 2], &self->m_blocks[bi + 1],
                 sizeof(XTDBlock) * (size_t)(self->m_blockCount - bi - 1));
    }
    /* 2. 新块槽（此时 [bi+1, capacity) 的旧内容已让位——清零后填）。 */
    nb = &self->m_blocks[bi + 1];
    XMemset(nb, 0, sizeof(XTDBlock));
    nb->alignment = blk->alignment;
    nb->indentLevel = blk->indentLevel;
    nb->headingLevel = blk->headingLevel;
    nb->isListItem = blk->isListItem;
    nb->isOrdered = blk->isOrdered;
    nb->listFresh = blk->listFresh;
    /* 列表格式三属性随块继承（拆块后的后半段仍属同一列表项：start/suffix/
       style 必须一致，否则渲染层序号/标记跳变）。 */
    nb->listStyleCode = blk->listStyleCode;
    nb->listStartSet = blk->listStartSet;
    nb->listSuffixParen = blk->listSuffixParen;
    nb->listStart = blk->listStart;
    /* [B9/SP-04 2026-12-08] 拆出的后半段同属一段 ⇒ 盒面三属性随块继承
     * （Qt 拆块两半共享同一 blockFormat，margin/line-height 同值）。 */
    nb->marginSetMask = blk->marginSetMask;
    nb->paddingSetMask = blk->paddingSetMask;
    nb->lineHeightType = blk->lineHeightType;
    nb->lineHeightValue = blk->lineHeightValue;
    XMemcpy(nb->margin, blk->margin, sizeof(nb->margin));
    XMemcpy(nb->padding, blk->padding, sizeof(nb->padding));
    if (blk->blockFormat)
        nb->blockFormat = XString_create_copy(blk->blockFormat);
    moved = blk->fragmentCount - insertIdx;
    if (moved > 0) {
        XMemcpy(nb->fragments, &blk->fragments[insertIdx],
                sizeof(XTDFragment) * (size_t)moved);
        XMemset(&blk->fragments[insertIdx], 0,
                sizeof(XTDFragment) * (size_t)moved);
    }
    nb->fragmentCount = (uint8_t)moved;
    blk->fragmentCount = (uint8_t)insertIdx;
    self->m_blockCount++;
    /* [B3] 新块插在 bi+1：既有表格里下标 > bi 的单元格整体后移一格。 */
    xtd_tablesRemapInsert(self, bi + 1, 1);
    /* 新块片段 m_fmtPoolIndex 随结构拷贝仍有效（池条目不复回收）；原块
     * 尾片段若被拆分（insertIdx 处于片段内），前半段格式未变、池索引不变。 */
    return true;
}

/** @brief 块内删除 [off1, off2)（片段边界先拆后删；池条目不回收）。 */
static void xtd_blockDeleteSpan(XTextDocument* self, int bi, int off1, int off2)
{
    XTDBlock* blk;
    int i1;
    int i2;
    int del;
    int i;
    if (!self || !self->m_blocks) return;
    if (bi < 0 || bi >= self->m_blockCount) return;
    blk = &self->m_blocks[bi];
    if (off1 < 0) off1 = 0;
    if (off2 > xtd_blockCharCount(blk)) off2 = xtd_blockCharCount(blk);
    if (off1 >= off2) return;
    /* 字节偏移先落成片段边界（同插入口径——否则区间落在片段内时会整段
     * 放过，实测 "abcd" 删 [1,2) 无效）。 */
    xtd_blockEnsureFragBoundary(self, bi, off1);
    xtd_blockEnsureFragBoundary(self, bi, off2);
    i1 = xtd_fragAtOffset(blk, off1);
    i2 = xtd_fragAtOffset(blk, off2);
    for (i = i1; i < i2; ++i)
        xtd_fragClear(&blk->fragments[i]);
    del = i2 - i1;
    if (del > 0) {
        for (i = i2; i < blk->fragmentCount; ++i)
            blk->fragments[i - del] = blk->fragments[i];
        XMemset(&blk->fragments[blk->fragmentCount - del], 0,
                sizeof(XTDFragment) * (size_t)del);
        blk->fragmentCount = (uint8_t)(blk->fragmentCount - del);
    }
    xtd_blockCoalesce(self, bi);
}

/** @brief 块尾截断到 off（[off, 块长) 删除）。 */
static void xtd_blockTruncateTail(XTextDocument* self, int bi, int off)
{
    if (!self || !self->m_blocks) return;
    if (bi < 0 || bi >= self->m_blockCount) return;
    xtd_blockDeleteSpan(self, bi, off, xtd_blockCharCount(&self->m_blocks[bi]));
}

/** @brief 块头截断到 off（[0, off) 删除）。 */
static void xtd_blockTruncateHead(XTextDocument* self, int bi, int off)
{
    if (!self || !self->m_blocks) return;
    if (bi < 0 || bi >= self->m_blockCount) return;
    xtd_blockDeleteSpan(self, bi, 0, off);
}

/**
 * @brief  编辑前压快照（统一入口）。
 * @details 块外：压一步快照（元数据在编辑登记时回填——钳位后的实际区间
 *          才是 undo 映射需要的）；块内：本块首编辑压一次（占位 None，
 *          endEditBlock 回填），后续编辑不再压——「块内只压一次栈」。
 */
static void xtd_editBeforeChange(XTextDocument* self)
{
    int topBefore;
    if (!self) return;
    /* [T1 2026-12-03] 编辑入口即失效对象索引缓存（对齐 Qt 文档变更即让
     * 对象注册表重算）：本函数是所有 xtd_editBeforeChange 类入口的汇聚点，
     * 与 xtd_changedCore / xtd_clearContentEx 三道合围保证缓存不在变更后
     * 陈旧（重复失效在已失效态是幂等 no-op，见 xtd_invalidateObjectCache）。 */
    xtd_invalidateObjectCache(self);
    if (self->m_editBlockDepth > 0) {
        if (self->m_editBlockSnapshot) return;
        topBefore = self->m_undoTop;
        xtd_saveSnapshot(self);
        self->m_editBlockSnapshot = (self->m_undoTop > topBefore) ? 1 : 0;
        if (self->m_editBlockSnapshot) {
            /* 记**真实槽位**（栈顶）：块内 appendUndoItem 之后会在其上加槽，
             * endEditBlock 必须回到这里回填元数据。 */
            self->m_editBlockSnapshotSlot = self->m_undoTop - 1;
            xtd_metaFillSlot(self, self->m_editBlockSnapshotSlot, 0, 0, 0,
                             (int)XTDUndoOp_None, (int)XTDUndoOp_None);
        }
        return;
    }
    xtd_saveSnapshot(self);
}

/**
 * @brief  编辑登记（统一出口）：块外=补元数据+精确区间发射；块内=挂起合并
 *         （Qt adjustDocumentChangesAndCursors 的 documentChange 合并公式
 *         qtextdocument_p.cpp:1268-1291 逐条移植），endEditBlock 统一发射。
 * @param  opIns 插入侧光标口径（added>0 时生效）；opRem 删除侧口径
 *         （removed>0 时生效）。
 */
static void xtd_editAfterChange(XTextDocument* self, int from, int removed,
                                int added, int opIns, int opRem)
{
    if (!self) return;
    if (self->m_editBlockDepth > 0) {
        int delta = added - removed;
        if (!self->m_editBlockPending) {
            self->m_editBlockFrom = from;
            self->m_editBlockOldLen = removed;
            self->m_editBlockLen = added;
            self->m_editBlockPending = 1;
        } else {
            int addedN = (delta > 0) ? delta : 0;
            int removedN = (delta < 0) ? -delta : 0;
            int diff = 0;
            if (from + removedN < self->m_editBlockFrom)
                diff = self->m_editBlockFrom - from - removedN;
            else if (from > self->m_editBlockFrom + self->m_editBlockLen)
                diff = from - (self->m_editBlockFrom + self->m_editBlockLen);
            {
                int overlapStart = (from > self->m_editBlockFrom)
                                       ? from : self->m_editBlockFrom;
                int overlapEnd = (from + removedN <
                                  self->m_editBlockFrom + self->m_editBlockLen)
                                     ? from + removedN
                                     : self->m_editBlockFrom + self->m_editBlockLen;
                int removedInside = overlapEnd - overlapStart;
                if (removedInside < 0) removedInside = 0;
                removedN -= removedInside;
                self->m_editBlockFrom = (self->m_editBlockFrom < from)
                                            ? self->m_editBlockFrom : from;
                self->m_editBlockOldLen += removedN + diff;
                self->m_editBlockLen += addedN - removedInside + diff;
            }
        }
        self->m_editBlockEdits++;
        if (removed > 0 && self->m_editBlockOpRem == (int)XTDUndoOp_None)
            self->m_editBlockOpRem = opRem;
        if (added > 0 && self->m_editBlockOpIns == (int)XTDUndoOp_None)
            self->m_editBlockOpIns = opIns;
        XTextDocument_markContentsDirty(self, from,
                                        removed > 0 ? removed : added);
        return;
    }
    /* 块外分支同款标脏（[复核 2026-11-16 P2] 与块内分支统一——Qt 的
     * insert/remove 无条件 documentChange（qtextdocument_p.cpp
     * adjustDocumentChanges→documentChanged 路径），「是否标脏」不得取决于
     * 是否包在编辑块里；W3 布局引擎消费脏区时两条路径等价）。
     * 口径即契约：本函数覆盖的新式编辑入口（insertTextAt 族、removeRange
     * 族、insertBlockAt、setCharFormatRange、setBlockFormatRange）
     * 无条件标脏；既有编辑入口（setPlainText、setFragment 系、appendHtml
     * 等）维持既有不标脏口径，两类入口不混用同一断言。 */
    xtd_metaFillUndo(self, from, removed, added, opIns, opRem);
    /* 〔2026-12-02 AC30〕快照制等价 tryMerge（对标 Qt appendUndoItem 的
     * 合并门 qtextdocument_p.cpp:1050-1061）：本步 meta 刚回填完，与前槽
     * 同质续接时弹掉本步槽、前槽 meta 扩到合并区间外沿——合并对信号
     * 无痕（Qt :1059 提前 return 同构）。必须在 markContentsDirty 之前
     * 无副作用耦合：合并只动撤销栈槽位与 meta，不动文档内容。 */
    xtd_undoTryMerge(self);
    XTextDocument_markContentsDirty(self, from,
                                    removed > 0 ? removed : added);
    xtd_setPreciseChange(self, from, removed, added);
    xtd_changed(self);
}

/** @brief 含字节偏移的片段下标（严格包含；偏移在片段边界时=前一片段——
 *         「前一个字符所在片段」语义；空块回 0）。与 xtd_fragAtOffset 的
 *         「边界取后」语义不同，勿混用。 */
static int xtd_fragContaining(const XTDBlock* blk, int byteOffset)
{
    int fi;
    int acc = 0;
    if (!blk || blk->fragmentCount <= 0) return 0;
    for (fi = 0; fi < blk->fragmentCount; ++fi) {
        int flen = (int)XStrlen(xtd_fragText(&blk->fragments[fi]));
        if (byteOffset < acc + flen) return fi;
        acc += flen;
    }
    return blk->fragmentCount - 1;
}

/** @brief 插入格式继承（Qt charFormat() 派生规则，qtextcursor.cpp:1857-1889；
 *         空块的前块末字符口径 = Qt 分隔符片段格式的等价承载）。 */
static void xtd_inheritInsertFormat(const XTextDocument* self, int pos,
                                    XTDCharFormat* out)
{
    int bi = 0;
    int off = 0;
    int len;
    const XTDBlock* blk;
    int fi;
    XMemset(out, 0, sizeof(*out));
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return;
    xtd_posLocate(self, pos, &bi, &off);
    blk = &self->m_blocks[bi];
    len = xtd_blockCharCount(blk);
    if (off == 0 && len > 0) {
        /* 块首且块非空：继承块首字符（= 片段 0）。 */
        if (blk->fragmentCount > 0)
            xtd_formatAssign(out, &blk->fragments[0].fmt);
        return;
    }
    if (off > 0) {
        /* 块中/块尾：继承前一个字符所在片段（含其片段边界情形）。 */
        int want = xtd_fragContaining(blk, off - 1);
        if (want >= 0 && want < blk->fragmentCount)
            xtd_formatAssign(out, &blk->fragments[want].fmt);
        return;
    }
    /* 空块：继承前一块最后字符的格式（Qt 分隔符片段格式）；前块也无字符
     * （或已是首块）→ 文档缺省格式。 */
    if (bi > 0) {
        const XTDBlock* prev = &self->m_blocks[bi - 1];
        int pfi = prev->fragmentCount;
        for (fi = pfi - 1; fi >= 0; --fi) {
            if (XStrlen(xtd_fragText(&prev->fragments[fi])) > 0 ||
                prev->fragments[fi].image) {
                xtd_formatAssign(out, &prev->fragments[fi].fmt);
                return;
            }
        }
    }
    xtd_formatAssign(out, &self->m_defaultFormat);
}

/** @brief 文档位置处一个 UTF-8 序列的字节长（码点步进口径；分隔符位与
 *         残序列按 1 处理——xtd_utf8SeqLen 的文档位置版）。 */
static int xtd_seqLenAt(const XTextDocument* self, int pos)
{
    int bi = 0;
    int off = 0;
    const XTDBlock* blk;
    int fi;
    int acc = 0;
    int blockLen;
    const char* text;
    int flen;
    unsigned char c;
    int seq = 1;
    if (!self || !self->m_blocks || self->m_blockCount <= 0 || pos < 0)
        return 1;
    xtd_posLocate(self, pos, &bi, &off);
    blk = &self->m_blocks[bi];
    blockLen = xtd_blockCharCount(blk);
    if (off >= blockLen) return 1; /* 分隔符位 = 单字节口径。 */
    for (fi = 0; fi < blk->fragmentCount; ++fi) {
        text = xtd_fragText(&blk->fragments[fi]);
        flen = (int)XStrlen(text);
        if (off < acc + flen) {
            c = (unsigned char)text[off - acc];
            if (c >= 0xC2 && c < 0xE0) seq = 2;
            else if (c >= 0xE0 && c < 0xF0) seq = 3;
            else if (c >= 0xF0 && c < 0xF5) seq = 4;
            /* 序列越过块尾截断为 1（残序列口径）。 */
            if (off + seq > blockLen) seq = 1;
            return seq;
        }
        acc += flen;
    }
    return 1;
}

int XTextDocument_insertTextAtFmt(XTextDocument* self, int pos,
                                  const char* utf8, const XTDCharFormat* fmt)
{
    XTDCharFormat inherited;
    const XTDCharFormat* useFmt;
    int bi;
    int off;
    int added = 0;
    const char* p;
    if (!self || !self->m_blocks || !utf8) return 0;
    if (self->m_blockCount <= 0) return 0;
    if (!utf8[0]) return 0;
    xtd_posLocate(self, pos, &bi, &off);
    if (fmt) {
        useFmt = fmt;
    } else {
        xtd_inheritInsertFormat(self, pos, &inherited);
        useFmt = &inherited;
    }
    xtd_editBeforeChange(self);
    p = utf8;
    while (*p) {
        if (*p == '\n' || *p == '\r' ||
            (*p == '\xE2' && p[1] == '\x80' && p[2] == '\xA9')) {
            /* 块分隔符（'\n' / '\r\n' 合并 / U+2029；孤立 '\r' 同 Qt
             * qtextcursor.cpp:1434-1445 口径）；run 已在文本分支即时提交，
             * 此处仅拆块推进。 */
            int seq = (*p == '\xE2') ? 3
                                     : ((*p == '\r' && p[1] == '\n') ? 2 : 1);
            if (xtd_blockSplitAt(self, bi, off)) {
                bi += 1;
                off = 0;
                added += 1;
            }
            /* 拆分失败（块数上限）：分隔符丢弃，文本并入当前块（解析器
             * advanceBlock 拒绝推进的同口径）。 */
            p += seq;
            continue;
        }
        {
            /* UTF-8 序列整段累积到本 run（多字节不拆散）。 */
            int start = (int)(p - utf8);
            int runLen;
            while (*p && *p != '\n' && *p != '\r' &&
                   !(*p == '\xE2' && p[1] == '\x80' && p[2] == '\xA9')) {
                p += xtd_utf8SeqLen(p);
            }
            runLen = (int)(p - utf8) - start;
            if (runLen > 0) {
                xtd_blockInsertRun(self, bi, off, utf8 + start, runLen, useFmt);
                off += runLen;
                added += runLen;
            }
        }
    }
    /* 清理：继承槽是本栈帧资产（xtd_inheritInsertFormat → xtd_formatAssign
     * 对 fontFamily/anchorHref 深拷贝建串）——片段虽已深拷贝，栈槽自身的
     * 字符串必须在此释放（[复核 2026-11-16 P1 实测 200 轮带 fontFamily 插入
     * 泄漏 ≈106B/轮]）；显式 fmt 是调用方借用，不在本函数清理范围。 */
    if (!fmt) xtd_formatClear(&inherited);
    if (added > 0) {
        /* 插入全部发生在同一增长沿：终点位 - added = 起点（编辑登记 from）。 */
        xtd_editAfterChange(self, xtd_blockTextStart(self, bi) + off - added,
                            0, added, (int)XTDUndoOp_MoveCursor,
                            (int)XTDUndoOp_KeepCursor);
    }
    /* added == 0（纯分隔符被块数上限吞掉）：占位快照弹回，不占撤销步。 */
    else if (self->m_editBlockDepth == 0 && self->m_undoTop > 0) {
        xtd_dropTopSnapshot(self);
    }
    return added;
}

int XTextDocument_insertTextAt(XTextDocument* self, int pos, const char* utf8)
{
    return XTextDocument_insertTextAtFmt(self, pos, utf8, NULL);
}

/** @brief removeRange 的光标口径版（op 决定 undo 后活动光标落点：
 *         KeepCursor=原位（deleteChar）；MoveCursor=落删除起点（选区删除
 *         时 position 在选区尾 / 回格）。 */
static int xtd_removeRangeOp(XTextDocument* self, int from, int len, int op)
{
    int bi1;
    int off1;
    int end;
    int bi2;
    int off2;
    int charCount;
    int mid;
    int removed;
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return 0;
    if (len <= 0) return 0;
    charCount = XTextDocument_characterCountBytes(self);
    if (from < 0) from = 0;
    if (from > charCount - 1) from = charCount - 1;
    end = from + len;
    if (end > charCount) end = charCount;
    if (end <= from) return 0;
    removed = end - from;
    xtd_posLocate(self, from, &bi1, &off1);
    if (end >= charCount) {
        /* 越过末尾：终点块=末块、块尾（含末分隔符）。 */
        bi2 = self->m_blockCount - 1;
        off2 = xtd_blockCharCount(&self->m_blocks[bi2]);
    } else {
        xtd_posLocate(self, end, &bi2, &off2);
    }
    xtd_editBeforeChange(self);
    if (bi2 == bi1) {
        /* 同块删除。 */
        xtd_blockDeleteSpan(self, bi1, off1, off2);
    } else {
        /* 跨块：起点块截尾 → 中间整块删除 → 终点块截头并入起点块 →
         * 终点块槽删除（探针 N1/N1c：起点块保留、文本拼接、后续前移）。 */
        int mergedInto;
        xtd_blockTruncateTail(self, bi1, off1);
        mid = bi2 - bi1 - 1;
        if (mid > 0) {
            int i;
            int j;
            for (i = bi1 + 1; i < bi1 + 1 + mid; ++i) {
                for (j = 0; j < self->m_blocks[i].fragmentCount; ++j)
                    xtd_fragClear(&self->m_blocks[i].fragments[j]);
                if (self->m_blocks[i].blockFormat) {
                    XClassDelete(self->m_blocks[i].blockFormat);
                    self->m_blocks[i].blockFormat = NULL;
                }
            }
            XMemmove(&self->m_blocks[bi1 + 1], &self->m_blocks[bi1 + 1 + mid],
                     sizeof(XTDBlock) * (size_t)(self->m_blockCount - bi1 - 1 - mid));
            XMemset(&self->m_blocks[self->m_blockCount - mid], 0,
                    sizeof(XTDBlock) * (size_t)mid);
            self->m_blockCount -= mid;
            /* [B3] 中间整块删除 ⇒ 表格单元格→块下标同步（删到的格置空槽）。 */
            xtd_tablesRemapRemove(self, bi1 + 1, mid);
            bi2 -= mid;
        }
        xtd_blockTruncateHead(self, bi2, off2);
        /* 终点块剩余片段并入起点块（片段指针转移；槽满时并入末片段保文本）。 */
        mergedInto = bi1;
        {
            XTDBlock* dst = &self->m_blocks[mergedInto];
            XTDBlock* src = &self->m_blocks[bi2];
            int k;
            for (k = 0; k < src->fragmentCount; ++k) {
                if (dst->fragmentCount >= XTD_MAX_FRAGMENTS_PER_BLOCK) {
                    /* 槽满：文本并入末片段（格式边界丢弃——池满钳位同口径）。 */
                    XTDFragment* pf =
                        &dst->fragments[XTD_MAX_FRAGMENTS_PER_BLOCK - 1];
                    const char* t = xtd_fragText(&src->fragments[k]);
                    if (!pf->text) pf->text = XString_create();
                    if (pf->text)
                        XString_append_with_length_utf8(
                            pf->text, t, (size_t)XStrlen(t));
                    xtd_fragClear(&src->fragments[k]);
                    XMemset(&src->fragments[k], 0, sizeof(XTDFragment));
                } else {
                    dst->fragments[dst->fragmentCount] = src->fragments[k];
                    XMemset(&src->fragments[k], 0, sizeof(XTDFragment));
                    dst->fragmentCount = (uint8_t)(dst->fragmentCount + 1);
                }
            }
            src->fragmentCount = 0;
        }
        /* 删除终点块槽（载荷已清，块结构整体前移；尾部槽清零防重复指针）。 */
        {
            int i;
            if (self->m_blocks[bi2].blockFormat) {
                XClassDelete(self->m_blocks[bi2].blockFormat);
                self->m_blocks[bi2].blockFormat = NULL;
            }
            for (i = bi2 + 1; i < self->m_blockCount; ++i)
                self->m_blocks[i - 1] = self->m_blocks[i];
            XMemset(&self->m_blocks[self->m_blockCount - 1], 0,
                    sizeof(XTDBlock));
            self->m_blockCount--;
            /* [B3] 终点块槽删除 ⇒ 单元格→块下标同步。 */
            xtd_tablesRemapRemove(self, bi2, 1);
        }
        if (self->m_blockCount < 1) self->m_blockCount = 1;
        xtd_blockCoalesce(self, mergedInto);
    }
    /* [B3] 跨块删除可能把某张表的单元格全删光：空表随裁剪消失。 */
    xtd_tablesPruneEmpty(self);
    xtd_editAfterChange(self, from, removed, 0,
                        (int)XTDUndoOp_KeepCursor, op);
    return removed;
}

int XTextDocument_removeRange(XTextDocument* self, int from, int len)
{
    /* 文档级缺省口径 = KeepCursor（deleteChar 族：undo 后光标原位，
     * Qt 探针 N2c）；选区删除的 MoveCursor 口径走 xtd_removeRangeOp。 */
    return xtd_removeRangeOp(self, from, len, (int)XTDUndoOp_KeepCursor);
}

int XTextDocument_removeRangeOp(XTextDocument* self, int from, int len, int op)
{
    return xtd_removeRangeOp(self, from, len, op);
}

int XTextDocument_setCharFormatRange(XTextDocument* self, int from, int len,
                                     const XTextCharFormat* fmt, bool merge)
{
    int bi1;
    int off1;
    int end;
    int bi2;
    int off2;
    int charCount;
    int bi;
    int applied = 0;
    XTDCharFormat converted;
    if (!self || !self->m_blocks || self->m_blockCount <= 0 || !fmt) return 0;
    if (len <= 0) return 0;
    charCount = XTextDocument_characterCountBytes(self);
    if (from < 0) from = 0;
    if (from > charCount - 1) from = charCount - 1;
    end = from + len;
    if (end > charCount - 1) end = charCount - 1;
    if (end <= from) return 0;
    xtd_posLocate(self, from, &bi1, &off1);
    xtd_posLocate(self, end, &bi2, &off2);
    /* [SP-05 复核修复 2026-12-05] 端点劈片段必须**先于**区间预扫与
     * endFi 取值：旧序把首块 endFi 记成劈分前的 fragmentCount，bi1<bi2
     * 时劈分新生成的尾片段落在 [startFi, endFi) 之外 -> 多块选区漏刷
     * 首块尾段（"ab\ncd" 选 [1,4) 只刷 c 不刷 b）。劈分只改片段边界、
     * 不改文本，放在撤销快照之前不影响快照内容。 */
    xtd_blockEnsureFragBoundary(self, bi1, off1);
    xtd_blockEnsureFragBoundary(self, bi2, off2);
    /* [SP-05 复核修复] 空操作区间（只覆盖块分隔符/空块）不推撤销步、
     * 不置 modified、不发 contentsChange：旧序无条件 editBefore/After，
     * 纯分隔符选区会留下一步空撤销并把文档标脏。先按劈分后的片段边界
     * 统计将被格式化的片段数，0 直接返回。 */
    {
        int affected = 0;
        for (bi = bi1; bi <= bi2; ++bi) {
            const XTDBlock* blk = &self->m_blocks[bi];
            int startFi = (bi == bi1) ? xtd_fragAtOffset(blk, off1) : 0;
            int endFi = (bi == bi2) ? xtd_fragAtOffset(blk, off2)
                                    : (int)blk->fragmentCount;
            if (startFi < 0) startFi = 0;
            if (endFi > (int)blk->fragmentCount)
                endFi = (int)blk->fragmentCount;
            if (endFi > startFi) affected += endFi - startFi;
        }
        if (affected <= 0) return 0;
    }
    xtd_editBeforeChange(self);
    /* 属性格式先转内联（SetFormat 整段替换载荷；栈值先清零——转换入口
     * 会清旧字符串字段，垃圾指针必炸）。 */
    XMemset(&converted, 0, sizeof(converted));
    XTextDocument_textFormatToCharFormat(&converted, fmt);
    for (bi = bi1; bi <= bi2; ++bi) {
        XTDBlock* blk = &self->m_blocks[bi];
        int fi;
        int startFi = (bi == bi1) ? xtd_fragAtOffset(blk, off1) : 0;
        int endFi = (bi == bi2) ? xtd_fragAtOffset(blk, off2)
                                : (int)blk->fragmentCount;
        if (startFi < 0) startFi = 0;
        if (endFi > (int)blk->fragmentCount) endFi = (int)blk->fragmentCount;
        if (endFi < startFi) endFi = startFi;
        for (fi = startFi; fi < endFi; ++fi) {
            XTDFragment* frag = &blk->fragments[fi];
            if (merge) {
                /* 属性空间合并（Qt MergeFormat）：内联→属性表→merge→回。
                 * 栈值先清零（转换入口的未初始化防呆是启发式，见
                 * xtd_poolUpsert 同款注释）。 */
                XTextFormat asFmt;
                XMemset(&asFmt, 0, sizeof(asFmt));
                XTextDocument_charFormatToTextFormat(&asFmt, &frag->fmt);
                XTextFormat_merge(&asFmt, fmt);
                xtd_formatClear(&frag->fmt);
                XMemset(&frag->fmt, 0, sizeof(XTDCharFormat));
                XTextDocument_textFormatToCharFormat(&frag->fmt, &asFmt);
                XTextFormat_deinit(&asFmt);
            } else {
                xtd_formatClear(&frag->fmt);
                XMemset(&frag->fmt, 0, sizeof(XTDCharFormat));
                xtd_formatAssign(&frag->fmt, &converted);
            }
            frag->m_fmtPoolIndex = -1;
            xtd_fragPoolSync(self, bi, fi);
            applied++;
        }
    }
    xtd_formatClear(&converted);
    xtd_editAfterChange(self, from, end - from, end - from,
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    return applied;
}

void XTextDocument_charFormatAt(const XTextDocument* self, int pos,
                                XTDCharFormat* out)
{
    if (!out) return;
    xtd_inheritInsertFormat(self, pos, out);
}

int XTextDocument_setBlockFormatRange(XTextDocument* self, int from,
                                      int len, int alignment, int indent,
                                      int heading)
{
    int bi1;
    int off1;
    int end;
    int bi2;
    int off2;
    int bi;
    int changed = 0;
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return 0;
    if (len <= 0) len = 1;
    {
        int charCount = XTextDocument_characterCountBytes(self);
        if (from < 0) from = 0;
        if (from > charCount - 1) from = charCount - 1;
        end = from + len;
        if (end > charCount) end = charCount;
    }
    xtd_posLocate(self, from, &bi1, &off1);
    xtd_posLocate(self, end, &bi2, &off2);
    if (indent < -32768) indent = -32768;
    if (indent > 32767) indent = 32767;
    if (heading < 0 || heading > 6) heading = 0;
    /* 先查变化（无变化不压快照不发信号——Qt 同值不动不进撤销栈口径）。 */
    for (bi = bi1; bi <= bi2; ++bi) {
        XTDBlock* blk = &self->m_blocks[bi];
        if (blk->alignment != alignment || blk->indentLevel != (int16_t)indent ||
            blk->headingLevel != (uint8_t)heading)
            changed++;
    }
    if (changed <= 0) return 0;
    xtd_editBeforeChange(self);
    for (bi = bi1; bi <= bi2; ++bi) {
        XTDBlock* blk = &self->m_blocks[bi];
        blk->alignment = alignment;
        blk->indentLevel = (int16_t)indent;
        blk->headingLevel = (uint8_t)heading;
    }
    /* Qt BlockFormatChanged：documentChange(块位置, 块长度) →
       contentsChange(from, 长, 长)（qtextdocument_p.cpp:922-944）。 */
    xtd_editAfterChange(self, xtd_blockTextStart(self, bi1),
                        xtd_blockTextStart(self, bi2) +
                            xtd_blockCharCount(&self->m_blocks[bi2]) -
                            xtd_blockTextStart(self, bi1),
                        xtd_blockTextStart(self, bi2) +
                            xtd_blockCharCount(&self->m_blocks[bi2]) -
                            xtd_blockTextStart(self, bi1),
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    return changed;
}

bool XTextDocument_blockIsHorizontalRule(const XTextDocument* self,
                                         int blockIndex)
{
    if (!self || !self->m_blocks) return false;
    if (blockIndex < 0 || blockIndex >= self->m_blockCount) return false;
    return self->m_blocks[blockIndex].isHorizontalRule != 0;
}

void XTextDocument_setBlockHorizontalRule(XTextDocument* self,
                                          int blockIndex, bool on)
{
    XTDBlock* blk;
    int from;
    int len;
    if (!self || !self->m_blocks) return;
    if (blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    blk = &self->m_blocks[blockIndex];
    if ((blk->isHorizontalRule != 0) == (on != false)) return; /* 同值早退。 */
    xtd_editBeforeChange(self);
    blk->isHorizontalRule = on ? 1u : 0u;
    /* Qt BlockFormatChanged：documentChange(块位置, 块长度) →
       contentsChange(from, 长, 长)（同 setBlockFormatRange 的区间口径，
       qtextdocument_p.cpp:922-944）。 */
    from = xtd_blockTextStart(self, blockIndex);
    len = xtd_blockCharCount(blk);
    xtd_editAfterChange(self, from, len, len, (int)XTDUndoOp_KeepCursor,
                        (int)XTDUndoOp_KeepCursor);
}

int XTextDocument_insertBlockAt(XTextDocument* self, int pos)
{
    int bi;
    int off;
    int at;
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return 0;
    xtd_posLocate(self, pos, &bi, &off);
    at = xtd_blockTextStart(self, bi) + off;
    xtd_editBeforeChange(self);
    if (!xtd_blockSplitAt(self, bi, off)) {
        /* 块数上限/表格格内禁拆：占位快照弹回（同 insertTextAt 的
         * added==0 口径——快照含文本 + 表格载荷，必须成对弹）。 */
        if (self->m_editBlockDepth == 0 && self->m_undoTop > 0) {
            xtd_dropTopSnapshot(self);
        }
        return 0;
    }
    xtd_editAfterChange(self, at, 0, 1, (int)XTDUndoOp_MoveCursor,
                        (int)XTDUndoOp_KeepCursor);
    return 1;
}

/** @brief 在「已建好行优先单元格块」的表位上登记一个表格容器条目
 *         （insertHtml 片段表格合并的落盘入口）。
 *  @details 对标 Qt QTextCopyHelper::copy 在目标文档建 QTextTable
 *           （qtextdocumentfragment.cpp:129-186：`createObjectIndex` 建表
 *           → 逐格格式 → 跨度 `setTableCellRowSpan/ColumnSpan` 收窄），
 *           本层把「建块」交给调用方（片段合并层按目标位置产块），本入口
 *           只落**容器事实**：行列 / 表级格式 / 单元格格式 / 主格跨度 /
 *           continued 重建。契约：`targetBlocks[r*cols+c]` 给出该格在**目标
 *           文档**里的承载块下标（连续/非连续均可，由调用方按源表行优先
 *           顺序写入）；continued 格与空槽传 -1。
 *  @param self 目标文档；NULL 返回 -1。
 *  @param src 源表格容器（片段文档的 XTDTable；借用，只读；NULL 返回 -1）。
 *  @param targetBlocks 逐格目标块下标（长度 src->rows*src->columns；
 *         -1 = 该格无块（continued/空槽））。
 *  @return 新表格下标；失败 -1（调用方按「不登记」降级，文档不变）。
 */
int XTextDocument_insertTableCellGrid(XTextDocument* self,
                                      const XTDTable* src,
                                      const int* targetBlocks)
{
    XTDTable* t;
    int n;
    int c;
    int r;
    int firstCellBlock = -1;
    if (!self || !self->m_blocks || !src || !src->cells || !targetBlocks)
        return -1;
    if (src->rows <= 0 || src->columns <= 0) return -1;
    if (src->rows > XTD_MAX_TABLE_ROWS || src->columns > XTD_MAX_TABLE_ROWS)
        return -1;
    n = src->rows * src->columns;
    if (n > XTD_MAX_BLOCKS) return -1;
    for (c = 0; c < n; ++c) {
        int bi = targetBlocks[c];
        if (bi < 0) continue;
        if (bi >= self->m_blockCount) return -1;
        if (firstCellBlock < 0 || bi < firstCellBlock) firstCellBlock = bi;
    }
    if (firstCellBlock < 0) return -1;
    if (xtd_tableFindCellBlock(self, firstCellBlock, NULL, NULL, NULL) >= 0)
        return -1; /* 首格已在别的表里：拒绝重复登记。 */
    if (!xtd_tableEnsureCapacity(self, self->m_tableCount + 1)) return -1;
    t = &self->m_tables[self->m_tableCount];
    XMemset(t, 0, sizeof(*t));
    t->cells = (XTDTableCell*)XMalloc_System(sizeof(XTDTableCell) * (size_t)n);
    if (!t->cells) return -1;
    XMemset(t->cells, 0, sizeof(XTDTableCell) * (size_t)n);
    t->rows = src->rows;
    t->columns = src->columns;
    t->border = src->border;
    t->cellSpacing = src->cellSpacing;
    t->cellPadding = src->cellPadding;
    t->alignment = src->alignment;
    t->headerRowCount = src->headerRowCount;
    t->borderCollapse = src->borderCollapse;
    for (c = 0; c < n; ++c) {
        /* 单元格格式纯值照抄（fmt 的 XString* 恒 NULL：片段容器的格格式
         * 本就只承载纯值字段，见 XTDTableCell.fmt 契约）。 */
        xtd_cellFmtAssign(&t->cells[c].fmt, &src->cells[c].fmt);
        if (targetBlocks[c] >= 0 && !src->cells[c].continued) {
            t->cells[c].blockIndex = targetBlocks[c];
            t->cells[c].rowSpan = src->cells[c].rowSpan;
            t->cells[c].columnSpan = src->cells[c].columnSpan;
        } else {
            t->cells[c].blockIndex = -1;
            t->cells[c].continued = 1;
            t->cells[c].rowSpan = 0;
            t->cells[c].columnSpan = 0;
        }
    }
    /* 跨度钳到网格边界（Qt mergeCells 目标侧同样钳；qtextdocumentfragment
     * .cpp:1046-1049）；continued 按主格跨度**重建**（事实源统一为主格
     * 跨度，与 xtd_htmlTableFinalize 同口径）。 */
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < t->columns; ++c) {
            XTDTableCell* cell = &t->cells[r * t->columns + c];
            int rs;
            int cs;
            if (cell->blockIndex < 0) continue;
            rs = cell->rowSpan > 0 ? cell->rowSpan : 1;
            cs = cell->columnSpan > 0 ? cell->columnSpan : 1;
            if (r + rs > t->rows) rs = t->rows - r;
            if (c + cs > t->columns) cs = t->columns - c;
            if (rs < 1) rs = 1;
            if (cs < 1) cs = 1;
            cell->rowSpan = rs > 1 ? rs : 0;
            cell->columnSpan = cs > 1 ? cs : 0;
        }
    }
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < t->columns; ++c) {
            const XTDTableCell* master = &t->cells[r * t->columns + c];
            int rs;
            int cs;
            int rr;
            int c2;
            if (master->blockIndex < 0) continue;
            rs = master->rowSpan > 0 ? master->rowSpan : 1;
            cs = master->columnSpan > 0 ? master->columnSpan : 1;
            for (rr = r; rr < r + rs; ++rr) {
                for (c2 = c; c2 < c + cs; ++c2) {
                    XTDTableCell* covered;
                    if (rr == r && c2 == c) continue;
                    covered = &t->cells[rr * t->columns + c2];
                    if (covered->blockIndex >= 0) continue;
                    covered->blockIndex = -1;
                    covered->rowSpan = 0;
                    covered->columnSpan = 0;
                    covered->continued = 1;
                }
            }
        }
    }
    self->m_tableCount++;
    xtd_tableSyncBits(self, t);
    return self->m_tableCount - 1;
}

void XTextDocument_beginEditBlock(XTextDocument* self)
{
    if (!self) return;
    if (self->m_editBlockDepth == 0) {
        /* 顶层块开始：首编辑时压占位快照（空块不占撤销步——Qt 无命令
         * 不入栈口径），区间挂起清零；两侧光标口径以 None 为「未定」哨兵，
         * 首个对应方向的编辑回填。
         * [text-document 2026-11-29] 同时发一个**新的编辑块组号**
         * （Qt：`appendUndoItem` 里 `c.block_part = editBlock != 0`，
         * qtextdocument_p.cpp:1018）：本块内压的槽（文本快照 + 追加的
         * 命令条目）共享该组号 ⇒ undo/redo 一次消费整组。 */
        self->m_editBlockPending = 0;
        self->m_editBlockFrom = 0;
        self->m_editBlockOldLen = 0;
        self->m_editBlockLen = 0;
        self->m_editBlockEdits = 0;
        self->m_editBlockOpIns = (int)XTDUndoOp_None;
        self->m_editBlockOpRem = (int)XTDUndoOp_None;
        self->m_editBlockSnapshot = 0;
        self->m_editBlockSnapshotSlot = -1;
        self->m_editBlockCustom = 0;
        self->m_editBlockGroup = ++self->m_undoGroupSeq;
        if (self->m_undoGroupSeq <= 0) { /* 溢出兜底：单调性由复位保证。 */
            self->m_undoGroupSeq = 1;
            self->m_editBlockGroup = 1;
        }
    }
    self->m_editBlockDepth++;
}

void XTextDocument_endEditBlock(XTextDocument* self)
{
    bool blockHadCommand = false;
    if (!self) return;
    if (self->m_editBlockDepth <= 0) return;
    self->m_editBlockDepth--;
    if (self->m_editBlockDepth > 0) return; /* 嵌套层：不关块。 */
    if (self->m_editBlockEdits <= 0) {
        /* 空块：占位快照弹回（Qt：无命令不占撤销步），不发信号。
         * 用**记录的槽位**而非栈顶——块内 appendUndoItem 会在快照之上
         * 追加条目槽。 */
        if (self->m_editBlockSnapshot) {
            xtd_dropSnapshotSlot(self, self->m_editBlockSnapshotSlot);
            self->m_editBlockSnapshot = 0;
        }
    } else {
        blockHadCommand = true;
    }
    if (self->m_editBlockCustom > 0) blockHadCommand = true;
    /* undoCommandAdded 的**块级补发**（Qt qtextdocument_p.cpp:1164-1168：
     * endEditBlock 里 `wasBlocking && block_part` 才发，且**先于**
     * finishEdit 的 contentsChange）。块内 appendUndoItem 追加时**不发**
     * （本函数统一补一次），因此一块内的 N 条命令只产生一次信号。 */
    if (blockHadCommand)
        xtd_emitVoid(self, (size_t)XTextDocument_undoCommandAdded_signal(self));
    if (self->m_editBlockEdits > 0) {
        /* 非空块：本块**快照槽**回填合并元数据（未定侧回
         * KeepCursor——纯插入块无删除口径、反之亦然），按合并区间发射一次
         * （Qt finishEdit 的编辑块口径；探针 N8 一次 contentsChange）。 */
        if (self->m_editBlockOpIns == (int)XTDUndoOp_None)
            self->m_editBlockOpIns = (int)XTDUndoOp_KeepCursor;
        if (self->m_editBlockOpRem == (int)XTDUndoOp_None)
            self->m_editBlockOpRem = (int)XTDUndoOp_KeepCursor;
        xtd_metaFillSlot(self, self->m_editBlockSnapshotSlot,
                         self->m_editBlockFrom, self->m_editBlockOldLen,
                         self->m_editBlockLen, self->m_editBlockOpIns,
                         self->m_editBlockOpRem);
        xtd_setPreciseChange(self, self->m_editBlockFrom,
                             self->m_editBlockOldLen, self->m_editBlockLen);
        xtd_changed(self);
    }
    self->m_editBlockPending = 0;
    self->m_editBlockEdits = 0;
    self->m_editBlockSnapshot = 0;
    self->m_editBlockSnapshotSlot = -1;
    self->m_editBlockCustom = 0;
    self->m_editBlockGroup = 0;
}

bool XTextDocument_isInEditBlock(const XTextDocument* self)
{
    return self ? self->m_editBlockDepth > 0 : false;
}


/* ==================== 信号 ==================== */

void* XTextDocument_contentsChanged_signal(XTextDocument* self)
{ (void)self; return (void*)(size_t)XTextDocument_contentsChanged_signal; }
void* XTextDocument_contentsChange_signal(XTextDocument* self, int from,
                                          int charsRemoved, int charsAdded)
{
    (void)self; (void)from; (void)charsRemoved; (void)charsAdded;
    return (void*)(size_t)XTextDocument_contentsChange_signal;
}
void* XTextDocument_blockCountChanged_signal(XTextDocument* self, int newCount)
{ (void)self; (void)newCount; return (void*)(size_t)XTextDocument_blockCountChanged_signal; }
void* XTextDocument_modificationChanged_signal(XTextDocument* self, bool modified)
{ (void)self; (void)modified; return (void*)(size_t)XTextDocument_modificationChanged_signal; }
void* XTextDocument_baseUrlChanged_signal(XTextDocument* self)
{ (void)self; return (void*)(size_t)XTextDocument_baseUrlChanged_signal; }
void* XTextDocument_cursorPositionChanged_signal(XTextDocument* self)
{ (void)self; return (void*)(size_t)XTextDocument_cursorPositionChanged_signal; }
void* XTextDocument_documentLayoutChanged_signal(XTextDocument* self)
{ (void)self; return (void*)(size_t)XTextDocument_documentLayoutChanged_signal; }
void* XTextDocument_redoAvailable_signal(XTextDocument* self, bool available)
{ (void)self; (void)available; return (void*)(size_t)XTextDocument_redoAvailable_signal; }
void* XTextDocument_undoAvailable_signal(XTextDocument* self, bool available)
{ (void)self; (void)available; return (void*)(size_t)XTextDocument_undoAvailable_signal; }
void* XTextDocument_undoCommandAdded_signal(XTextDocument* self)
{ (void)self; return (void*)(size_t)XTextDocument_undoCommandAdded_signal; }


/* ==================== 撤销/重做栈 ====================
 * 〔2026-12-01 AC27〕栈深无上限：槽表为堆上动态列（每侧 10 列平行、
 * m_undoCapacity/m_redoCapacity 个槽），随压栈**倍增扩容**——对标 Qt 6.8
 * undoStack 的无界 QList（qtextdocument_p.h:313 `QList<QTextUndoCommand>
 * undoStack` 只增；appendUndoItem 无深度闸；AC27 批曾误写 QVector，
 * 2026-12-02 措辞订正）。旧 XTD_MAX_UNDO_STEPS=50 定长表已拆除；
 * 扩容失败（OOM）是唯一降级路径（丢最老槽，见 xtd_dropOldestUndoSlot）。
 * 〔2026-12-02 AC30〕**字节维度**另有可选预算（缺省 0=不限=Qt 无界逐位
 * 等价）：非 0 时压栈后超预算丢最老步（历史淘汰，至少保 1 步）——
 * 见 xtd_undoEnforceBudget 与 xtd_undoTryMerge。 */

/* 槽表初始容量（首槽压入时建立；与块表 XTEXTDOCUMENT_INIT_CAPACITY 同档）。
 * 每槽两侧合计 ~86B（10 列：8+8+8 指针 + 3×4 int + 2+1 uint8 + 4 int，
 * 对齐后 ~48B/槽/侧），16 槽起步 ≈ 1.4KB，远小于旧定长表的常驻 4.3KB。 */
#define XTD_UNDO_CAP_INIT 16

/** @brief 撤销/重做槽表扩容（倍增至 ≥need；新槽区间清零）。
 *  @param redo false=撤销侧 10 列 / true=重做侧 10 列。
 *  @return true=容量就绪（need ≤ 现容量时直接 true）；false=realloc 失败
 *          （容量与列指针不变——调用方走 OOM 兜底，不得写槽）。
 *  @details 20 列分两侧各 10 列（快照/表格/条目/kind/组号 + 5 元数据），
 *           一次扩容逐列 realloc；新槽区间 [旧容量, 新容量) 整块清零——
 *           kind 清零即 Snapshot、指针清零即空、组号清零即独立步（合法
 *           初态，与 init 的 XMemset 同口径）。倍增溢出护栏：cap ≥ 2^30
 *           后改按 need 直取（天文数字由 realloc 失败自然收口）。 */
static bool xtd_undoGrowSide(XTextDocument* self, bool redo, int need)
{
    int oldCap;
    int cap;
    if (!self || need <= 0) return self != NULL;
    oldCap = redo ? self->m_redoCapacity : self->m_undoCapacity;
    if (need <= oldCap) return true;
    cap = oldCap > 0 ? oldCap : XTD_UNDO_CAP_INIT;
    while (cap < need) {
        if (cap >= (int)(((unsigned int)-1) >> 2)) { cap = need; break; }
        cap *= 2;
    }
    /* 倍增溢出护栏触发时 cap 可能回退——确保最终 ≥ need。 */
    if (cap < need) cap = need;
#define XTD_GROW_COL(field, type, elemSz)                                    \
    do {                                                                     \
        type np = (type)XRealloc_System(redo ? self->m_redo##field           \
                                             : self->m_undo##field,          \
                                        (size_t)cap * (elemSz));             \
        if (!np) return false;                                               \
        if (redo) self->m_redo##field = np;                                  \
        else self->m_undo##field = np;                                       \
        if (cap > oldCap) {                                                  \
            XMemset((void*)(np + oldCap), 0,                                 \
                    (size_t)(cap - oldCap) * (elemSz));                      \
        }                                                                    \
    } while (0)
    XTD_GROW_COL(Stack, char**, sizeof(char*));
    XTD_GROW_COL(Tables, char**, sizeof(char*));
    XTD_GROW_COL(Item, XAbstractUndoItem**, sizeof(XAbstractUndoItem*));
    XTD_GROW_COL(Kind, uint8_t*, sizeof(uint8_t));
    XTD_GROW_COL(Group, int*, sizeof(int));
    XTD_GROW_COL(MetaFrom, int*, sizeof(int));
    XTD_GROW_COL(MetaRemoved, int*, sizeof(int));
    XTD_GROW_COL(MetaAdded, int*, sizeof(int));
    XTD_GROW_COL(MetaOpIns, uint8_t*, sizeof(uint8_t));
    XTD_GROW_COL(MetaOpRem, uint8_t*, sizeof(uint8_t));
#undef XTD_GROW_COL
    if (redo) self->m_redoCapacity = cap;
    else self->m_undoCapacity = cap;
    return true;
}

/** @brief 撤销侧槽表扩容便捷口（见 xtd_undoGrowSide）。 */
static bool xtd_undoEnsureCapacity(XTextDocument* self, int need)
{ return xtd_undoGrowSide(self, false, need); }

/** @brief 重做侧槽表扩容便捷口（见 xtd_undoGrowSide）。 */
static bool xtd_redoEnsureCapacity(XTextDocument* self, int need)
{ return xtd_undoGrowSide(self, true, need); }

/** @brief 清空重做侧两通道并复位指针（新命令使既有重做历史失效）。
 *  @details 对标 Qt appendUndoItem(c) 的
 *           `if (undoState < undoStack.size()) clearUndoRedoStacks(RedoStack)`
 *           （qtextdocument_p.cpp:1034-1035）：快照槽释放串 + 表格载荷，
 *           条目槽 XClassDelete 条目；逐个槽按 kind 分派，随后整段清零。 */
static void xtd_clearRedoStacks(XTextDocument* self)
{
    int i;
    if (!self) return;
    for (i = 0; i < self->m_redoTop; ++i) {
        if (self->m_redoKind[i] == (uint8_t)XTDUndoKind_Custom) {
            if (self->m_redoItem[i]) {
                XClassDelete((XClass*)self->m_redoItem[i]);
                self->m_redoItem[i] = NULL;
            }
        } else {
            /* 〔AC29〕字节预算：释放前扣减。 */
            xtd_budgetSub(self, self->m_redoStack[i], self->m_redoTables[i]);
            XFree_System(self->m_redoStack[i]);
            self->m_redoStack[i] = NULL;
            if (self->m_redoTables[i]) {
                XFree_System(self->m_redoTables[i]);
                self->m_redoTables[i] = NULL;
            }
        }
        self->m_redoKind[i] = (uint8_t)XTDUndoKind_Snapshot;
        self->m_redoGroup[i] = 0;
    }
    self->m_redoTop = 0;
}

/** @brief 丢弃撤销侧最老槽（kind 分派释放），并把 [1, top) 整体前移一格。
 *  @details 〔2026-12-01 AC27〕原**只作扩容失败（OOM）的降级兜底**——栈深
 *           已无上限（Qt undoStack 无界同款），正常压栈路径永远先扩容成功；
 *           〔2026-12-02 AC30〕第二个调用点：**字节预算淘汰**（缺省 0=不限
 *           时本路径不可达，与 Qt 无界逐位等价；非 0 时超预算丢最老步——
 *           历史淘汰语义，与 OOM 兜底共用同一实现保证「单侧持有守恒」：
 *           Custom 条目此刻必在撤销侧（appendUndoItem 入栈时 redo 侧刚清空；
 *           undo 后条目移 redo 侧且撤销侧槽置空）⇒ XClassDelete **恰一次**）。
 *           **易错点（悬垂/重复释放）**：快照、表格载荷、元数据、kind、
 *           条目指针、组号六路必须一起搬——漏搬任何一路都会让槽位与载荷
 *           错配（老实现只搬快照/表格/元数据，2026-11-29 单栈收口补齐）。
 *           移位范围按**当前容量**（调用点保证 m_undoTop ≥ 容量 ≥ 1）。 */
static void xtd_dropOldestUndoSlot(XTextDocument* self)
{
    int i;
    int cap;
    if (!self) return;
    cap = self->m_undoCapacity;
    if (cap <= 0) return; /* 槽表未建立（首次扩容即失败）——无槽可移。 */
    if (self->m_undoKind[0] == (uint8_t)XTDUndoKind_Custom) {
        /* Custom 条目大小不可测 ⇒ 预算计 0（xtd_budgetSub 同口径）。 */
        if (self->m_undoItem[0]) {
            XClassDelete((XClass*)self->m_undoItem[0]);
            self->m_undoItem[0] = NULL;
        }
    } else {
        /* 〔AC29〕释放前扣减字节（释放后指针为 NULL 算不出长度）。 */
        xtd_budgetSub(self, self->m_undoStack[0], self->m_undoTables[0]);
        XFree_System(self->m_undoStack[0]);
        self->m_undoStack[0] = NULL;
        if (self->m_undoTables[0]) {
            XFree_System(self->m_undoTables[0]);
            self->m_undoTables[0] = NULL;
        }
    }
    for (i = 0; i < cap - 1; ++i) {
        self->m_undoStack[i] = self->m_undoStack[i + 1];
        self->m_undoTables[i] = self->m_undoTables[i + 1];
        self->m_undoKind[i] = self->m_undoKind[i + 1];
        self->m_undoItem[i] = self->m_undoItem[i + 1];
        self->m_undoGroup[i] = self->m_undoGroup[i + 1];
        /* 元数据平行数组随栈整体移位（槽位与快照一一对应）。 */
        self->m_undoMetaFrom[i] = self->m_undoMetaFrom[i + 1];
        self->m_undoMetaRemoved[i] = self->m_undoMetaRemoved[i + 1];
        self->m_undoMetaAdded[i] = self->m_undoMetaAdded[i + 1];
        self->m_undoMetaOpIns[i] = self->m_undoMetaOpIns[i + 1];
        self->m_undoMetaOpRem[i] = self->m_undoMetaOpRem[i + 1];
    }
    self->m_undoStack[cap - 1] = NULL;
    self->m_undoTables[cap - 1] = NULL;
    self->m_undoKind[cap - 1] = (uint8_t)XTDUndoKind_Snapshot;
    self->m_undoItem[cap - 1] = NULL;
    self->m_undoGroup[cap - 1] = 0;
    /* 移位后槽数减一（最老槽已被丢弃）——漏这一步会让 m_undoTop 永远
     * 撞上限、后续压栈反复移位且**永不增长到新槽**（实测 steps=61）。 */
    if (self->m_undoTop > 0) self->m_undoTop -= 1;
    /* 槽位下标整体左移 ⇒ 本编辑块记下的快照槽位也要跟着减一。 */
    if (self->m_editBlockSnapshotSlot > 0) self->m_editBlockSnapshotSlot -= 1;
}

/** @brief 压入一个文本快照槽（新槽默认 kind=Snapshot、item=NULL、
 *         组号取当前编辑块组号）。
 *  @return 压入的槽下标；撤销禁用/内存不足返回 -1。
 *  @details 〔2026-12-01 AC27〕先扩容（无界栈深）：扩容成功必写槽；
 *           扩容失败（OOM）降级——丢最老槽腾一位，仍腾不出（槽表未建立）
 *           则释放传入载荷返回 -1（所有权在本函数，调用方 xtd_saveSnapshot
 *           交出后不再释放）。 */
static int xtd_pushSnapshotSlot(XTextDocument* self, char* snap,
                                char* tableSnap)
{
    int slot;
    if (!self || !self->m_undoRedoEnabled) return -1;
    if (!xtd_undoEnsureCapacity(self, self->m_undoTop + 1)) {
        xtd_dropOldestUndoSlot(self); /* OOM 兜底：丢最老槽腾一位。 */
        if (self->m_undoTop >= self->m_undoCapacity) {
            /* 仍腾不出（槽表容量 0）：不接管载荷，释放防泄漏。 */
            XFree_System(snap);
            XFree_System(tableSnap);
            return -1;
        }
    }
    slot = self->m_undoTop;
    self->m_undoStack[slot] = snap;
    self->m_undoTables[slot] = tableSnap;
    self->m_undoKind[slot] = (uint8_t)XTDUndoKind_Snapshot;
    self->m_undoItem[slot] = NULL;
    self->m_undoGroup[slot] = self->m_editBlockGroup;
    /* 元数据先清成「无元数据」（编辑登记随后回填——若调用方
     * 是既有入口则保持 None，undo 不动光标）。 */
    self->m_undoMetaFrom[slot] = 0;
    self->m_undoMetaRemoved[slot] = 0;
    self->m_undoMetaAdded[slot] = 0;
    self->m_undoMetaOpIns[slot] = (uint8_t)XTDUndoOp_None;
    self->m_undoMetaOpRem[slot] = (uint8_t)XTDUndoOp_None;
    self->m_undoTop = slot + 1;
    /* 〔AC29〕字节预算计量：压栈成功即入账（释放点旁配对扣减）。
     * 淘汰不在本函数做——由 xtd_saveSnapshot 在 push+clearRedo 之后统一
     * 收口（此时新步已成立，淘汰的是「历史」不是「本步」）。 */
    xtd_budgetAdd(self, snap, tableSnap);
    return slot;
}

static void xtd_saveSnapshot(XTextDocument* self)
{
    char* snap;
    char* tableSnap;
    if (!self || !self->m_undoRedoEnabled) return;
    /* 快照必须保留原内容字节（NBSP/U+2028/U+2029 不归一），且块间用
     * '\n'（恢复端 xtd_fillPlainTextBlocks 按 '\n' 拆块）——不能走公开
     * toPlainText（其归一会让 undo 篡改 NBSP、并把字面 U+2028 变成换行）。
     * 图片不占字节（快照恢复只回放文本，图片格式不回放——既有口径）。 */
    snap = xtd_exportJoinedText(self, "\n", 1, false);
    if (!snap) return;
    /* [B3] 表格结构随文本快照一起压栈（无表时 NULL=快照无表格状态）。 */
    tableSnap = xtd_tablesSerialize(self);
    xtd_pushSnapshotSlot(self, snap, tableSnap);
    /* 新变更使既有重做历史失效（Qt 同语义）。 */
    xtd_clearRedoStacks(self);
    /* 〔AC29〕字节预算淘汰：压栈成功后超预算丢最老步（历史淘汰，不是
     * 拒绝本步——本步已成立）；缺省 0=不限时零开销直通（Qt 无界等价）。
     * 至少保 1 步；淘汰至多到本步的前一步为止。 */
    xtd_undoEnforceBudget(self);
    xtd_notifyUndoRedo(self);
}

/** @brief 弹回本编辑块的占位快照槽（文本 + 表格载荷成对释放；空编辑块不占
 *         撤销步）。
 *  @param slot 目标槽下标（<0 = 无；必须是 kind==Snapshot）。
 *  @details [text-document 2026-11-29] 用**记录槽位**而非栈顶：块内
 *           appendUndoItem 会在快照之上再压条目槽，栈顶已不属于文本快照；
 *           删中间槽时把其上各槽整体下移一格（六路一起搬）。
 *           〔AC29〕结尾 xtd_notifyUndoRedo——合并路径用**静默变体**
 *           （xtd_dropSnapshotSlotSilent）：Qt 合并命中对信号无痕
 *           （qtextdocument_p.cpp:1059 提前 return，不发任何信号），
 *           合并的「压槽再弹槽」不得产生 undoAvailable 边沿抖动。 */
static void xtd_dropSnapshotSlotBody(XTextDocument* self, int slot, bool notify)
{
    int i;
    if (!self || slot < 0 || slot >= self->m_undoTop) return;
    if (self->m_undoKind[slot] != (uint8_t)XTDUndoKind_Snapshot) return;
    /* 〔AC29〕字节预算：释放前扣减。 */
    xtd_budgetSub(self, self->m_undoStack[slot], self->m_undoTables[slot]);
    XFree_System(self->m_undoStack[slot]);
    if (self->m_undoTables[slot]) XFree_System(self->m_undoTables[slot]);
    for (i = slot; i < self->m_undoTop - 1; ++i) {
        self->m_undoStack[i] = self->m_undoStack[i + 1];
        self->m_undoTables[i] = self->m_undoTables[i + 1];
        self->m_undoKind[i] = self->m_undoKind[i + 1];
        self->m_undoItem[i] = self->m_undoItem[i + 1];
        self->m_undoGroup[i] = self->m_undoGroup[i + 1];
        self->m_undoMetaFrom[i] = self->m_undoMetaFrom[i + 1];
        self->m_undoMetaRemoved[i] = self->m_undoMetaRemoved[i + 1];
        self->m_undoMetaAdded[i] = self->m_undoMetaAdded[i + 1];
        self->m_undoMetaOpIns[i] = self->m_undoMetaOpIns[i + 1];
        self->m_undoMetaOpRem[i] = self->m_undoMetaOpRem[i + 1];
    }
    self->m_undoTop -= 1;
    self->m_undoStack[self->m_undoTop] = NULL;
    self->m_undoTables[self->m_undoTop] = NULL;
    self->m_undoKind[self->m_undoTop] = (uint8_t)XTDUndoKind_Snapshot;
    self->m_undoItem[self->m_undoTop] = NULL;
    self->m_undoGroup[self->m_undoTop] = 0;
    if (self->m_editBlockSnapshotSlot == slot)
        self->m_editBlockSnapshotSlot = -1;
    if (notify) xtd_notifyUndoRedo(self);
}

/** @brief 弹回占位快照槽（发射可用性边沿信号的既有口径；空编辑块/失败
 *         编辑路径用）。 */
static void xtd_dropSnapshotSlot(XTextDocument* self, int slot)
{
    xtd_dropSnapshotSlotBody(self, slot, true);
}

/** @brief 弹回占位快照槽的**静默变体**（不发可用性信号；快照合并路径
 *         专用——Qt 合并对信号无痕，qtextdocument_p.cpp:1058-1059）。 */
static void xtd_dropSnapshotSlotSilent(XTextDocument* self, int slot)
{
    xtd_dropSnapshotSlotBody(self, slot, false);
}

/** @brief 弹回栈顶快照槽（块外失败编辑的便捷入口；栈顶不是快照槽则不动作
 *         ——绝不误删命令条目）。 */
static void xtd_dropTopSnapshot(XTextDocument* self)
{
    if (!self || self->m_undoTop <= 0) return;
    xtd_dropSnapshotSlot(self, self->m_undoTop - 1);
}

/** @brief 把栈顶快照槽标成「独立归步」（Qt 表格结构操作 block_end 的 X
 *         等价标记；表格结构操作族在 editAfterChange 之后调用）。
 *  @details Qt 6.8.3 把表格结构操作整体包进 beginEditBlock/endEditBlock
 *           （qtexttable.cpp:296/328 mergeCells 系、:653/694 insertRows、
 *           :719/796 insertColumns、:844/850 removeRows、removeColumns
 *           同款）⇒ 块末命令带 block_end，tryMerge 合并门
 *           （qtextdocument_p.cpp:1054 `last.block_part && c.block_part
 *           && !last.block_end`）永远拒绝后续命令与其合并——表格步从不
 *           并入相邻步。X 的表格结构操作不进编辑块（块外单快照、组号
 *           0），若无等价标记，「同形 meta 的两个结构步」（如连续两次
 *           删行：都是纯删、From 数值上还可能恰好相等/续接）会被快照制
 *           tryMerge 误并——中间快照（含表格载荷）被丢 ⇒ undo 恢复到
 *           更老的结构态（tableB11RowColRemapWithSpans 实测红：删两行
 *           后 undo 应恢复跨度 2，误并后恢复成 1）。
 *           等价实现：给结构步的槽发**独立组号**（组号通道即 X 侧
 *           block_part 的载体，见结构体 m_undoGroup 注）——组号非 0 槽
 *           不参与 tryMerge（xtd_undoTryMerge 门2）；独立发号保证相邻
 *           两个结构步不因同组号被 undo 一次消费（独立组号单槽步 =
 *           组号 0 单槽步的 undo/redo 行为）。块内（m_editBlockDepth>0）
 *           不标记：块内槽已归当前编辑块组号，天然挡合并。 */
static void xtd_markTopSlotOwnStep(XTextDocument* self)
{
    int slot;
    if (!self || self->m_editBlockDepth > 0) return;
    if (self->m_undoTop <= 0) return;
    slot = self->m_undoTop - 1;
    if (self->m_undoKind[slot] != (uint8_t)XTDUndoKind_Snapshot) return;
    if (self->m_undoGroup[slot] != 0) return; /* 已归步（防御：不覆盖）。 */
    ++self->m_undoGroupSeq;
    if (self->m_undoGroupSeq <= 0) self->m_undoGroupSeq = 1; /* 溢出兜底。 */
    self->m_undoGroup[slot] = self->m_undoGroupSeq;
}

/* ==================== 〔2026-12-02 AC30〕撤销栈字节预算与快照合并 ====================
 *
 * 【通道差异定性（与 Qt 6.8.3 对标，qtextdocument_p.cpp 实读）】
 * Qt 是**增量命令制**：tryMerge 把栈顶 QTextUndoCommand 的字段扩展
 * （length 累加，qtextdocument_p.cpp:106-144），undoStack 条目数不变。
 * X 是**快照制**：每步槽承载「该步变更前的整文档快照+表格载荷」。
 * 快照制等价合并 = **丢弃本步快照槽 + 把前槽 meta 扩到合并区间外沿**，
 * 使「一步 undo 恢复到合并区间起点」——undo 语义与 Qt 合并后完全同构
 * （Qt 合并后 undo 一步撤销整段；X 合并后 undo 一步恢复整段之前的
 * 快照）；redo 链自然成立（X 的 redo 镜像在 undo 时拍「合并后」当前
 * 文本，xtd_undoApplySlot；Qt redo 正向重放合并后命令一次）。
 *
 * 【与 Qt 的三项如实差异（评审口径，勿当等价漏判）】
 * ① 格式维度不判：Qt 三分支都要求 format==other.format（:114/:124/:134）；
 *    X 快照制撤销不回放格式（恢复只回放文本，见 xtd_restoreSnapshot 注）
 *    ⇒ 无格式通道可判，缺省不判——合并条件比 Qt 宽一格：Qt 里「位置
 *    续接但格式不同」分两步 undo，X 并一步。
 * ② Qt :1056 第三分支：块后紧邻、同格式的续接插入会**并入前一撤销步**
 *    （Qt 一步撤销整段）。X 因组号门控（块结构步带独立组号 >0）不并 ⇒
 *    保持 **2 个撤销步**——如实差异：X 粒度更细、无内容错误；非行为等价。
 *    〔施工订正 2026-12-02〕Qt 侧还有一道与本门配套的机制：**block_end**
 *    ——表格结构操作整体包在 beginEditBlock/endEditBlock 里
 *    （qtexttable.cpp:296/328、:653/694、:719/796、:844/850），块末命令
 *    带 block_end ⇒ :1054 的 `!last.block_end` 永远拒绝后续命令与
 *    「已完结块」合并。X 等价实现 = xtd_markTopSlotOwnStep：表格结构
 *    操作族的槽发**独立组号**（组号通道即 block_part 载体），门2 的
 *    「组号均 0」把结构步与相邻步隔开——不做这层等价，连续两个同形
 *    结构步（如两次删行）会被误并、中间表格快照丢失
 *    （tableB11RowColRemapWithSpans 实测红，A/B 见台账 AC30）。
 * ③ Qt 的 strPos 连续性检查（原文位置通道）在 X 无对应字段 ⇒ 由当前
 *    坐标系的 From 续接判定承载（同分支同向，等价判定）。
 *
 * 【Custom 挡板】栈顶/前槽任一 kind==Custom ⇒ 不合并——Qt 侧 Custom(256)
 * 也永不命中三分支（command 非 Inserted/Removed，:108-143）⇒
 * appendUndoItem 通道（XTextDocument_appendUndoItem）零触碰。 */

/** @brief 一槽快照载荷的字节估算：strlen(snap)+1 +（表格载荷非 NULL 时
 *         strlen(tableSnap)+1）。Custom 条目不在此口径（不可测，计 0）。
 *  @details 空指针安全（NULL 计 0）；快照串一经压栈不再改写，strlen
 *           结果与压栈时一致 ⇒ 同一槽 add/sub 配对守恒。 */
static int64_t xtd_slotBytes(const char* snap, const char* tableSnap)
{
    int64_t n = 0;
    if (snap) n += (int64_t)XStrlen(snap) + 1;
    if (tableSnap) n += (int64_t)XStrlen(tableSnap) + 1;
    return n;
}

/** @brief 字节预算入账（压栈成功 / undo·redo 搬运建立镜像时调用）。 */
static void xtd_budgetAdd(XTextDocument* self, const char* snap,
                          const char* tableSnap)
{
    if (!self) return;
    self->m_undoBytes += xtd_slotBytes(snap, tableSnap);
}

/** @brief 字节预算扣账（XFree_System 释放点旁调用——释放后指针为 NULL
 *         算不出长度，必须先算后放）。 */
static void xtd_budgetSub(XTextDocument* self, const char* snap,
                          const char* tableSnap)
{
    if (!self) return;
    self->m_undoBytes -= xtd_slotBytes(snap, tableSnap);
}

/** @brief 字节预算淘汰收口（压栈成功后调用；缺省 0=不限零开销直通）。
 *  @details 超预算循环复用 xtd_dropOldestUndoSlot 丢最老步直至 ≤ 预算或
 *           撤销侧只剩 1 步——**至少保 1 步可撤销**（单步快照超预算=
 *           文档大于阈值 ⇒ 放行 = 软上限，绝不丢光栈）。这是**字节维度**
 *           的历史淘汰，不是 AC27 拆掉的步数硬上限（大量小步不触顶照常
 *           累积）；被淘汰的最老槽若是 Custom 条目，经 dropOldest 的
 *           XClassDelete 析构**恰一次**（单侧持有守恒，见
 *           xtd_dropOldestUndoSlot 注）。 */
static void xtd_undoEnforceBudget(XTextDocument* self)
{
    if (!self || self->m_undoBudgetBytes <= 0) return; /* 0=不限（Qt 等价）。 */
    while (self->m_undoBytes > self->m_undoBudgetBytes
           && self->m_undoTop > 1) {
        xtd_dropOldestUndoSlot(self);
    }
}

/** @brief 快照制等价 tryMerge（块外相邻同质续接合并；对标 Qt 6.8.3
 *         QTextUndoCommand::tryMerge qtextdocument_p.cpp:106-144 +
 *         appendUndoItem 调用门 :1050-1061）。
 *  @details 在 xtd_editAfterChange 块外分支 meta 回填之后调用：栈顶槽
 *           （top-1，刚回填 meta 的本步）与前槽（top-2）同质续接 ⇒ 弹掉
 *           本步槽（静默变体，防可用性信号抖动——Qt 合并对信号无痕，
 *           :1059 提前 return），再把前槽 meta 扩成合并区间。
 *           availableUndoSteps（=m_undoTop）不涨 ⇔ Qt undoState 不增
 *           （:1058-1059 命中即 return，:1065 undoState++ 不执行）；
 *           undoCommandAdded X 文本编辑路径本就不发（只有 appendUndoItem
 *           发）⇒ 与 Qt 合并命中不发（:1059 在 :1069 之前）一致。
 *
 *  门1（对齐 :1050 `!undoStack.isEmpty() && modified`）：m_undoTop≥2、
 *  m_undoRedoEnabled、m_modifiedFlag。
 *  门2（对齐 :1054-1056 block_part 三分支）：两槽组号均 0（块外相邻步）。
 *  块内 X「只压一次栈」天然单快照 ⇒ Qt「块内相邻段合并」被实现形态吸收；
 *  :1056「块结束命令接块内段」分支在 X 有槽对（块内快照槽组号>0、块外
 *  续接槽组号 0），门 2 有意拒并、X 保持 2 步、粒度更细、无内容错误（见上方注释）。
 *
 *  同质三分支（prev=前槽、cur=本步槽；meta 五元组 From/Removed/Added/
 *  OpIns/OpRem）：
 *  a) 插入续接（:111-118）：prev/cur 均 Added>0&&Removed==0 且
 *     prev.From+prev.Added==cur.From ⇒ From=prev.From、Added 累加、
 *     OpIns 取 prev.OpIns（Qt 只改 length、保留 last（成员）的
 *     operation/strPos，:116）；
 *  b) 右删/Delete（:121-128）：cur.From==prev.From ⇒ From 不动、
 *     Removed 累加、OpRem 取 prev（成员保留自己的口径）；
 *  c) 左删/Backspace（:131-141 `(*this)=other` 取新命令为基准）：
 *     cur.From+cur.Removed==prev.From ⇒ From=cur.From、Removed 累加、
 *     OpRem 取 cur。
 *  替换步（Removed>0 且 Added>0）与空步不落任何分支 ⇒ 不合并
 *  （Qt 同判：命令异型即拒，:108-109）。 */
static void xtd_undoTryMerge(XTextDocument* self)
{
    int cur;
    int prev;
    int pf;
    int pr;
    int pa;
    int cf;
    int cr;
    int ca;
    if (!self || !self->m_undoRedoEnabled) return;
    /* 门1：Qt :1050 `!undoStack.isEmpty() && modified`。 */
    if (!self->m_modifiedFlag) return;
    if (self->m_undoTop < 2) return;
    cur = self->m_undoTop - 1;
    prev = cur - 1;
    /* 门2：块外相邻步（两槽组号均 0；编辑块内步组号 >0 不并——Qt
     * block_part 三分支的 X 映射）。Custom 挡板：任一槽是命令条目即拒
     * （Qt :108-109 同判）。 */
    if (self->m_undoGroup[cur] != 0 || self->m_undoGroup[prev] != 0) return;
    if (self->m_undoKind[cur] != (uint8_t)XTDUndoKind_Snapshot ||
        self->m_undoKind[prev] != (uint8_t)XTDUndoKind_Snapshot) return;
    pf = self->m_undoMetaFrom[prev];
    pr = self->m_undoMetaRemoved[prev];
    pa = self->m_undoMetaAdded[prev];
    cf = self->m_undoMetaFrom[cur];
    cr = self->m_undoMetaRemoved[cur];
    ca = self->m_undoMetaAdded[cur];
    /* 光标口径（OpIns/OpRem）**不参与相等判定**——Qt tryMerge 也不比较
     * operation（:111-141 只看 command/pos/strPos/format），按分支保留
     * 「成员的口径」（a/b 取 prev，c 取 other）。None 哨兵（既有入口的
     * 纯快照，如 appendText→addFragment 的 None/None）同样照分支规则
     * 保留——AC25 的 60×appendText 续接构造合并后仍是 None 口径，undo
     * 不动光标（旧行为不因合并改变）。 */
    /* a) 插入续接（Qt :111-118）。 */
    if (pa > 0 && pr == 0 && ca > 0 && cr == 0 &&
        pf + pa == cf) {
        /* From/OpIns 取 prev（成员只扩展 length）。 */
        self->m_undoMetaAdded[prev] = pa + ca;
        xtd_dropSnapshotSlotSilent(self, cur);
        return;
    }
    /* b) 右删/Delete（Qt :121-128）。 */
    if (pr > 0 && pa == 0 && cr > 0 && ca == 0 &&
        cf == pf) {
        /* From/OpRem 不动（成员保留自己的口径）。 */
        self->m_undoMetaRemoved[prev] = pr + cr;
        xtd_dropSnapshotSlotSilent(self, cur);
        return;
    }
    /* c) 左删/Backspace（Qt :131-141：(*this)=other 取新命令为基准）。 */
    if (pr > 0 && pa == 0 && cr > 0 && ca == 0 &&
        cf + cr == pf) {
        /* From/OpRem 取 cur（新命令为基准），Removed 累加。 */
        self->m_undoMetaFrom[prev] = cf;
        self->m_undoMetaRemoved[prev] = pr + cr;
        self->m_undoMetaOpRem[prev] = self->m_undoMetaOpRem[cur];
        xtd_dropSnapshotSlotSilent(self, cur);
        return;
    }
    /* 不同质（替换步/不相邻/异向删除）：保持两步（Qt tryMerge 返回
     * false 同判）。 */
}

static void xtd_restoreSnapshot(XTextDocument* self, const char* text)
{
    /* 内部路径：不经公共 setPlainText（否则 clear 会清空刚压入的重做
     * 快照，撤销链断裂）；恢复仅承载纯文本（快照制子集，格式不回放）。 */
    xtd_setPlainTextNoHistory(self, text);
}

/* ==================== 列表格式（QTextListFormat 子集） ==================== */

/**
 * @brief  QTextListFormat::Style → 块内 4 bit 编码（取绝对值）。
 * @details Qt 枚举为 -1..-8 连续 8 档 + 0（Undefined）（qtextformat.h:
 *          730-740）⇒ 编码 1..8；3 bit 只装得下 8 态，「8 档 + Undefined」
 *          共 9 态 ⇒ 收 4 bit（标志位字共 32 位，已用 3+4+1+1=9 位）。
 *          **0 = 未设**（渲染层按 isOrdered 回落 Disc/Decimal）、
 *          **9 = 显式 ListStyleUndefined**（Qt 语义：该列表无标记——
 *          qtextdocumentlayout.cpp:2152-2154 `case ListStyleUndefined:
 *          return;`；来自 HTML `<ul type="none">`）。两者在公开 getter 上
 *          都读 0，渲染层读块字段区分。
 * @param style XTDListStyle 值。
 * @return 0/1..8/9；其它非法值按「未设」返回 0。
 */
static uint32_t xtd_listStyleToCode(int style)
{
    if (style == (int)XTDListStyle_Undefined) return XTD_LIST_STYLE_CODE_UNDEFINED;
    if (style < 0 && style >= (int)XTDListStyle_UpperRoman)
        return (uint32_t)(-style);
    return 0u;
}

/** @brief 清块内列表位与格式（非列表块用；isListItem/isOrdered 由调用方写）。 */
static void xtd_blockClearListFormat(XTDBlock* blk)
{
    if (!blk) return;
    blk->listFresh = 0u;
    blk->listStyleCode = XTD_LIST_STYLE_CODE_UNSET;
    blk->listStartSet = 0u;
    blk->listSuffixParen = 0u;
    blk->listStart = 0;
}

/**
 * @brief  罗马数字（对标 QTextList::itemText 的 ListLower/UpperRoman 分支，
 *         qtextlist.cpp:181-231）。
 * @details 符号表与切片算法逐行照搬 Qt：“iiivixxxlxcccdcmmmm” 的
 *          startDigit = i + (i+3)/4、4/9/40/90/400/900 取 2 位、5/50/500
 *          取 1 位、1/10/100/1000 取 q 位。number<1 回落十进制、number
 *          ≥5000 返回 "?"、大写由小写符号位运算得来（Qt 用两份表）。
 * @return 写入字节数（不含 NUL）。
 */
static int xtd_romanNumber(int number, bool upper, char* out, int cap)
{
    static const char sym[] = "iiivixxxlxcccdcmmmm";
    static const int c[13] = {1, 4, 5, 9, 10, 40, 50, 90, 100, 400, 500,
                              900, 1000};
    char buf[32];
    int n = 0;
    int i;
    int v = number;
    if (!out || cap <= 0) return 0;
    if (number < 1) return XSnprintf(out, (size_t)cap, "%d", number);
    if (number >= 5000) return XSnprintf(out, (size_t)cap, "?");
    for (i = 12; i >= 0; v %= c[i], --i) {
        int q = v / c[i];
        int startDigit;
        int numDigits;
        int k;
        if (q <= 0) continue;
        startDigit = i + (i + 3) / 4;
        if (i % 4) numDigits = ((i - 2) % 4) ? 2 : 1;
        else numDigits = q;
        for (k = 0; k < numDigits && n < (int)sizeof(buf) - 1; ++k) {
            char ch = sym[startDigit + k];
            buf[n++] = upper ? (char)(ch - 'a' + 'A') : ch;
        }
    }
    buf[n] = '\0';
    return XSnprintf(out, (size_t)cap, "%s", buf);
}

/**
 * @brief  列表序号文本（对标 QTextList::itemText 的 switch，qtextlist.cpp:
 *         157-232）：按 style 生成序号本体，不含后缀。
 * @return 写入字节数；无序三态返回 0（调用方画几何标记）。
 */
static int xtd_formatListNumber(int style, int number, char* out, int cap)
{
    int len = 0;
    if (!out || cap <= 0) return 0;
    switch (style) {
    case XTDListStyle_Decimal:
        len = XSnprintf(out, (size_t)cap, "%d", number);
        break;
    case XTDListStyle_LowerAlpha:
    case XTDListStyle_UpperAlpha: {
        /* Qt：低位取模 26 前插（1..26 ⇒ a..z、27 ⇒ aa、28 ⇒ ab）；
           itemNumber<1 回落十进制（qtextlist.cpp:167-171）。 */
        char tmp[24];
        int n = 0;
        int c = number;
        char base = (style == XTDListStyle_UpperAlpha) ? 'A' : 'a';
        if (number < 1) {
            len = XSnprintf(out, (size_t)cap, "%d", number);
            break;
        }
        while (c > 0 && n < (int)sizeof(tmp)) {
            c--;
            tmp[n++] = (char)(base + (c % 26));
            c /= 26;
        }
        while (n > 0 && len < cap - 1) out[len++] = tmp[--n];
        out[len] = '\0';
        break;
    }
    case XTDListStyle_LowerRoman:
        len = xtd_romanNumber(number, false, out, cap);
        break;
    case XTDListStyle_UpperRoman:
        len = xtd_romanNumber(number, true, out, cap);
        break;
    default:
        /* Disc/Circle/Square（无序三态）与 0（未设）：无序号文本。 */
        out[0] = '\0';
        return 0;
    }
    return len > 0 ? len : 0;
}

/**
 * @brief  列表格式字段写入（**无快照、无变更通知**的纯写层）。
 * @details 公开 setter 与 HTML 导入共用本函数（不双份）：HTML 导入是
 *          setHtml 的批量路径，Qt 用单个编辑块收口
 *          （qtextdocumentfragment.cpp:462/569），本实现在 xtd_parseHtml
 *          末尾统一 xtd_changed——故导入路径只落字段，不逐块压快照/发信号
 *          （逐 li 压快照会让一次 setHtml 产生 N 步撤销，且老实现本就是
 *          直写字段）。
 * @param blk 目标块（非 NULL）。
 * @param style/start/suffix 见 setBlockListFormat。
 * @param fresh 新列表首项位。
 */
static void xtd_blockApplyListFormat(XTDBlock* blk, int style, int start,
                                     int suffix, bool fresh)
{
    if (!blk) return;
    if (start < -32768) start = -32768;
    if (start > 32767) start = 32767;
    blk->listStyleCode = xtd_listStyleToCode(style);
    blk->listStart = (int16_t)start;
    blk->listStartSet = 1u;
    blk->listSuffixParen = (suffix == ')') ? 1u : 0u;
    blk->listFresh = fresh ? 1u : 0u;
}

/* ==================== 块级格式 API ==================== */

void XTextDocument_setBlockIndentLevel(XTextDocument* self, int blockIndex, int level)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[blockIndex].indentLevel = level;
    xtd_changed(self);
}

int XTextDocument_blockIndentLevel(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return 0;
    return self->m_blocks[blockIndex].indentLevel;
}

void XTextDocument_setBlockListItem(XTextDocument* self, int blockIndex, bool isItem, bool ordered)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    /* 编辑块内只压一次栈：Markdown/HTML 导入逐列表项调用本入口，直接
       xtd_saveSnapshot 会为每项各压一步（实测 4 项列表 ⇒ 5 步撤销，
       且单次撤销只回到「第 1 项之后」的中途态）。块外语义不变。 */
    xtd_editBeforeChange(self);
    self->m_blocks[blockIndex].isListItem = isItem;
    self->m_blocks[blockIndex].isOrdered = ordered;
    /* 非列表块：列表格式三属性一并清回（拆块/复用会继承旧列表标志，
       残留 style/start/fresh 会被下一次列表项误认；渲染层虽只在
       isListItem 时消费，清干净仍是零残留口径）。 */
    if (!isItem) xtd_blockClearListFormat(&self->m_blocks[blockIndex]);
    xtd_changed(self);
}

/* ==================== 列表格式三属性（QTextListFormat 子集） ==================== */

void XTextDocument_setBlockListStyle(XTextDocument* self, int blockIndex, int style)
{
    uint32_t code;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    code = xtd_listStyleToCode(style);
    if (self->m_blocks[blockIndex].listStyleCode == code) return; /* 同值早退。 */
    xtd_editBeforeChange(self); /* 编辑块内只压一次栈（导入路径同源）。 */
    self->m_blocks[blockIndex].listStyleCode = code;
    xtd_changed(self);
}

int XTextDocument_blockListStyle(const XTextDocument* self, int blockIndex)
{
    uint32_t code;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return 0;
    code = self->m_blocks[blockIndex].listStyleCode;
    /* 1..8 → -1..-8；0（未设）与 9（显式 Undefined）都读 Undefined(0)
       ——需要区分「无标记」的消费方读块字段 listStyleCode。 */
    return (code >= 1u && code <= 8u) ? -(int)code : 0;
}

void XTextDocument_setBlockListStart(XTextDocument* self, int blockIndex, int start)
{
    XTDBlock* blk;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    if (start < -32768) start = -32768;
    if (start > 32767) start = 32767;
    blk = &self->m_blocks[blockIndex];
    if (blk->listStartSet && (int)blk->listStart == start) return; /* 同值早退。 */
    xtd_editBeforeChange(self);
    blk->listStart = (int16_t)start;
    blk->listStartSet = 1;
    xtd_changed(self);
}

int XTextDocument_blockListStart(const XTextDocument* self, int blockIndex)
{
    const XTDBlock* blk;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return 1;
    blk = &self->m_blocks[blockIndex];
    return blk->listStartSet ? (int)blk->listStart : 1; /* Qt 缺省 start=1。 */
}

void XTextDocument_setBlockListSuffix(XTextDocument* self, int blockIndex, int suffix)
{
    XTDBlock* blk;
    uint32_t paren;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    paren = (suffix == ')') ? 1u : 0u; /* 只承载 '.'/')' 两档（其余按 '.'）。 */
    blk = &self->m_blocks[blockIndex];
    if (blk->listSuffixParen == paren) return; /* 同值早退。 */
    xtd_editBeforeChange(self);
    blk->listSuffixParen = paren;
    xtd_changed(self);
}

char XTextDocument_blockListSuffix(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return '.';
    return self->m_blocks[blockIndex].listSuffixParen ? ')' : '.';
}

void XTextDocument_setBlockListFormat(XTextDocument* self, int blockIndex,
                                      int style, int start, int suffix,
                                      bool fresh)
{
    XTDBlock* blk;
    uint32_t code;
    uint32_t paren;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    if (start < -32768) start = -32768;
    if (start > 32767) start = 32767;
    code = xtd_listStyleToCode(style);
    paren = (suffix == ')') ? 1u : 0u;
    blk = &self->m_blocks[blockIndex];
    if (blk->listStyleCode == code && blk->listStartSet &&
        (int)blk->listStart == start && blk->listSuffixParen == paren &&
        blk->listFresh == (fresh ? 1u : 0u))
        return; /* 同值早退。 */
    xtd_editBeforeChange(self);
    xtd_blockApplyListFormat(blk, style, start, suffix, fresh);
    xtd_changed(self);
}

int XTextDocument_listItemText(const XTextDocument* self, int blockIndex,
                               int itemIndex, char* out, int cap)
{
    const XTDBlock* blk;
    int style;
    int number;
    int len;
    if (out && cap > 0) out[0] = '\0';
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return 0;
    blk = &self->m_blocks[blockIndex];
    /* 显式 Undefined（Qt ListStyleUndefined）= 无标记（Qt 渲染层对
       ListStyleUndefined 直接 return，qtextdocumentlayout.cpp:2152）。 */
    if (blk->listStyleCode == XTD_LIST_STYLE_CODE_UNDEFINED) return 0;
    style = blk->listStyleCode ? -(int)blk->listStyleCode
                               : (int)XTDListStyle_Decimal;
    number = itemIndex + (blk->listStartSet ? (int)blk->listStart : 1) - 1;
    len = xtd_formatListNumber(style, number, out, cap);
    if (len <= 0) return 0; /* 无序三态：渲染层画几何标记。 */
    /* 后缀（QTextList::itemText 末尾 numberPrefix+result+numberSuffix 的
       子集：无 prefix 属性；超长按截断，恒 NUL 结尾）。 */
    if (out && cap > 0 && len < cap - 1) {
        out[len++] = blk->listSuffixParen ? ')' : '.';
        out[len] = '\0';
    }
    /* 返回值按**实际写入**计：xtd_formatListNumber 取 XSnprintf 的 snprintf
       语义（返回「应有长度」，截断时大于缓冲），直接透出会与
       「写入的字节数（不含 NUL）」的契约矛盾（复核实测 cap=2、序号 123 ⇒
       返回 3 而缓冲只有 "1"）。此处以 strlen 收口。 */
    return (int)XStrlen(out ? out : "");
}

/* ==================== 可编辑表格容器（对标 QTextTable） ==================== */

/* ---- [B9] 单元格字符格式（纯值子集）辅助 ----
 * cell 级格式只承载 XTDCharFormat 的纯值字段，fontFamily/anchorHref 两个
 * XString* 在 API 边界恒为 NULL（子集边界；见 XTDTableCell.fmt 注释）。
 * 故 cells 数组可整块 XMemcpy 搬移、XMemset 清零、XFree_System 释放，
 * 无堆所有权账，行/列增删的 XMemcpy 天然保留格格式。 */

/** @brief 拷贝 cell 格式的纯值字段（不触碰 fontFamily/anchorHref）。 */
static void xtd_cellFmtAssign(XTDCharFormat* dst, const XTDCharFormat* src)
{
    if (!dst || !src) return;
    dst->fgColor = src->fgColor;
    dst->bgColor = src->bgColor;
    dst->fontPointSize = src->fontPointSize;
    dst->bold = src->bold;
    dst->italic = src->italic;
    dst->underline = src->underline;
    dst->strikeOut = src->strikeOut;
    dst->superScript = src->superScript;
    dst->subScript = src->subScript;
    /* [基线六行簇 2026-11-30] 跨行/列合并格携带三基线（未设位照抄）；
     * 快照 int 字（xtd_cellFmtFlags）承载不了 double，快照往返回落
     * 「未设」（回落文档缺省——与 Qt 属性未设语义一致）。 */
    dst->superScriptBaselineSet = src->superScriptBaselineSet;
    dst->subScriptBaselineSet = src->subScriptBaselineSet;
    dst->baselineOffsetSet = src->baselineOffsetSet;
    dst->superScriptBaseline = src->superScriptBaseline;
    dst->subScriptBaseline = src->subScriptBaseline;
    dst->baselineOffset = src->baselineOffset;
    /* [SP-05 2026-12-05] 上划线 + 字距/词距（跨行/列合并格纯值照抄；
     * 快照 flags 只承载 overline 位，字距/词距 double/float 快照往返
     * 回落「未设」——同三基线快照口径）。 */
    dst->overline = src->overline;
    dst->letterSpacingSet = src->letterSpacingSet;
    dst->letterSpacingAbsolute = src->letterSpacingAbsolute;
    dst->letterSpacingValue = src->letterSpacingValue;
    dst->wordSpacingSet = src->wordSpacingSet;
    dst->wordSpacingValue = src->wordSpacingValue;
    /* [SP-05b 2026-12-06] capitalization/stretch（纯值照抄；快照 flags
       承载不下，快照往返回落未设——同字距/词距口径）。 */
    dst->capitalizationSet = src->capitalizationSet;
    dst->stretchSet = src->stretchSet;
    dst->capitalization = src->capitalization;
    dst->stretchValue = src->stretchValue;
    /* fontFamily/anchorHref 保持调用点已清零的 NULL（不接管、不复制）。 */
}

/** @brief cell 格式纯值字段相等比较。 */
static bool xtd_cellFmtEqual(const XTDCharFormat* a, const XTDCharFormat* b)
{
    if (!a || !b) return a == b;
    return a->fgColor == b->fgColor && a->bgColor == b->bgColor &&
           a->fontPointSize == b->fontPointSize &&
           a->bold == b->bold && a->italic == b->italic &&
           a->underline == b->underline && a->strikeOut == b->strikeOut &&
           a->superScript == b->superScript && a->subScript == b->subScript &&
           /* [基线六行簇 2026-11-30] 已设位+值并入格格式相等。 */
           a->superScriptBaselineSet == b->superScriptBaselineSet &&
           a->subScriptBaselineSet == b->subScriptBaselineSet &&
           a->baselineOffsetSet == b->baselineOffsetSet &&
           (!a->superScriptBaselineSet ||
            a->superScriptBaseline == b->superScriptBaseline) &&
           (!a->subScriptBaselineSet ||
            a->subScriptBaseline == b->subScriptBaseline) &&
           (!a->baselineOffsetSet || a->baselineOffset == b->baselineOffset) &&
           /* [SP-05 2026-12-05] 上划线 + 字距/词距（已设位/类型位+值）。 */
           a->overline == b->overline &&
           a->letterSpacingSet == b->letterSpacingSet &&
           a->letterSpacingAbsolute == b->letterSpacingAbsolute &&
           a->wordSpacingSet == b->wordSpacingSet &&
           (!a->letterSpacingSet ||
            a->letterSpacingValue == b->letterSpacingValue) &&
           (!a->wordSpacingSet || a->wordSpacingValue == b->wordSpacingValue) &&
           /* [SP-05b 2026-12-06] capitalization/stretch（已设位+值）。 */
           a->capitalizationSet == b->capitalizationSet &&
           a->stretchSet == b->stretchSet &&
           (!a->capitalizationSet ||
            a->capitalization == b->capitalization) &&
           (!a->stretchSet || a->stretchValue == b->stretchValue);
}

/* ---- [B11] 合并跨度 helper ----
 * 对标 Qt：跨度存格的 charFormat（tableCellRowSpan/ColumnSpan，
 * qtexttable.cpp:168/178）；Qt grid 被覆盖位置直接存主格 fragment
 * （update() 按跨度填格，qtexttable.cpp:415-424）⇒ cellAt 天然重定向。
 * 本层满格网格：continued 条目自带标记，cellAt 经主格定位重定向。 */

/** @brief 格的跨行数（0=未设按 1 读；continued 格恒 0 由调用点先判）。 */
static int xtd_cellRowSpanOf(const XTDTableCell* cell)
{
    return (cell && cell->rowSpan > 1) ? cell->rowSpan : 1;
}

/** @brief 格的跨列数（0=未设按 1 读；continued 格恒 0 由调用点先判）。 */
static int xtd_cellColSpanOf(const XTDTableCell* cell)
{
    return (cell && cell->columnSpan > 1) ? cell->columnSpan : 1;
}

/**
 * @brief      覆盖 (r,c) 的主格线性下标（Qt cellAt 的 grid 语义）。
 * @details    (r,c) 自身非 continued ⇒ 直接返回；否则全网格扫描找
 *             「非 continued 且跨度覆盖 (r,c)」的条目（网格 ≤256 格，
 *             扫描代价可忽略）。扫描失败（损坏数据）⇒ 返回 (r,c) 自身
 *             兜底——当作普通格呈现，不崩、不悬垂。
 * @return     -1 = (r,c) 越界。
 */
static int xtd_cellMasterIndex(const XTDTable* t, int r, int c)
{
    int n;
    int i;
    if (!t || r < 0 || r >= t->rows || c < 0 || c >= t->columns) return -1;
    n = t->rows * t->columns;
    i = r * t->columns + c;
    if (!t->cells[i].continued) return i;
    for (i = 0; i < n; ++i) {
        const XTDTableCell* cell = &t->cells[i];
        int mr;
        int mc;
        int rs;
        int cs;
        if (cell->continued) continue;
        mr = i / t->columns;
        mc = i % t->columns;
        rs = xtd_cellRowSpanOf(cell);
        cs = xtd_cellColSpanOf(cell);
        if (mr <= r && r < mr + rs && mc <= c && c < mc + cs)
            return i;
    }
    /* 数据损坏兜底：无主格可认领 ⇒ 当作 (r,c) 自身（continued 位保持，
     * 调用方按普通格处理不悬垂）。 */
    return r * t->columns + c;
}

/** @brief xtd_cellMasterIndex 的指针版（越界 NULL）。 */
static const XTDTableCell* xtd_cellMaster(const XTDTable* t, int r, int c)
{
    int idx = xtd_cellMasterIndex(t, r, c);
    return idx >= 0 ? &t->cells[idx] : NULL;
}
static int xtd_cellFmtFlags(const XTDCharFormat* f)
{
    int w = 0;
    if (!f) return 0;
    if (f->bold) w |= 1;
    if (f->italic) w |= 2;
    if (f->underline) w |= 4;
    if (f->strikeOut) w |= 8;
    if (f->superScript) w |= 16;
    if (f->subScript) w |= 32;
    /* [SP-05 2026-12-05] 上划线入快照 flags（bit6；字距/词距承载不了，
     * 快照往返回落未设，同三基线口径）。 */
    if (f->overline) w |= 64;
    /* [SP-05b 2026-12-06] capitalization 值（0..4）入快照 flags bit7-9；
     * stretch/字距/词距浮点承载不下 ⇒ 快照往返回落未设（同三基线口径）。 */
    if (f->capitalizationSet)
        w |= ((int)f->capitalization & 0x7) << 7;
    w |= ((int)f->fontPointSize) << 16;
    return w;
}

/** @brief 快照 flags 字 → cell 格式纯值字段（其余字段由调用点清零）。 */
static void xtd_cellFmtFromFlags(XTDCharFormat* f, int w)
{
    if (!f) return;
    f->bold = (w & 1) ? 1u : 0u;
    f->italic = (w & 2) ? 1u : 0u;
    f->underline = (w & 4) ? 1u : 0u;
    f->strikeOut = (w & 8) ? 1u : 0u;
    f->superScript = (w & 16) ? 1u : 0u;
    f->subScript = (w & 32) ? 1u : 0u;
    f->overline = (w & 64) ? 1u : 0u; /* [SP-05] 上划线位（bit6）。 */
    /* [SP-05b] capitalization 值（bit7-9；非 0 即「已设」，MixedCase 值 0
     * 回落未设——快照无损：MixedCase 与未设消费等价）。 */
    if (((w >> 7) & 0x7) != 0) {
        f->capitalizationSet = 1u;
        f->capitalization = (uint32_t)((w >> 7) & 0x7);
    }
    f->fontPointSize = (uint16_t)((w >> 16) & 0xFFFF);
}

/* ---- 容器生命周期 ---- */

/** @brief 清空表格表（释放每条 cells；保留表格表本体与容量）。 */
static void xtd_tablesClear(XTextDocument* self)
{
    int i;
    if (!self) return;
    if (self->m_tables) {
        for (i = 0; i < self->m_tableCount; ++i) {
            if (self->m_tables[i].cells) {
                XFree_System(self->m_tables[i].cells);
                self->m_tables[i].cells = NULL;
            }
            self->m_tables[i].rows = 0;
            self->m_tables[i].columns = 0;
        }
    }
    self->m_tableCount = 0;
}

/** @brief 析构专用：清空并释放表格表本体。 */
static void xtd_tablesFreeContainer(XTextDocument* self)
{
    if (!self) return;
    xtd_tablesClear(self);
    if (self->m_tables) {
        XFree_System(self->m_tables);
        self->m_tables = NULL;
    }
    self->m_tableCapacity = 0;
}

static bool xtd_tableEnsureCapacity(XTextDocument* self, int minCap)
{
    XTDTable* p;
    int newCap;
    if (!self || minCap <= 0) return minCap <= 0;
    if (self->m_tableCapacity >= minCap) return true;
    newCap = self->m_tableCapacity > 0 ? self->m_tableCapacity * 2 : 4;
    if (newCap < minCap) newCap = minCap;
    p = (XTDTable*)XRealloc_System(self->m_tables,
                                   sizeof(XTDTable) * (size_t)newCap);
    if (!p) return false;
    /* realloc 不清零新增槽位：表条目在 xtd_tableAdd 里逐条 XMemset。 */
    self->m_tables = p;
    self->m_tableCapacity = newCap;
    return true;
}

/** @brief 新建表格条目（单元格块 firstBlock..firstBlock+rows*cols-1 行优先）。 */
static int xtd_tableAdd(XTextDocument* self, int rows, int columns,
                        int firstBlock)
{
    XTDTable* t;
    int n;
    int i;
    if (!self || rows <= 0 || columns <= 0) return -1;
    /* 创建侧与恢复侧同口径：镜像位 8 位 ⇒ 行/列 ≤255；块预算另计。 */
    if (rows > XTD_MAX_TABLE_ROWS || columns > XTD_MAX_TABLE_ROWS) return -1;
    n = rows * columns;
    if (n > XTD_MAX_BLOCKS) return -1;
    if (!xtd_tableEnsureCapacity(self, self->m_tableCount + 1)) return -1;
    t = &self->m_tables[self->m_tableCount];
    XMemset(t, 0, sizeof(*t));
    t->cells = (XTDTableCell*)XMalloc_System(sizeof(XTDTableCell) * (size_t)n);
    if (!t->cells) return -1;
    /* [B9 /RTC1] 整块清零：fmt 纯值字段（含指针）必须显式初始化。 */
    XMemset(t->cells, 0, sizeof(XTDTableCell) * (size_t)n);
    for (i = 0; i < n; ++i) t->cells[i].blockIndex = firstBlock + i;
    t->rows = rows;
    t->columns = columns;
    /* 表格级最小格式缺省（对齐 Qt QTextTableFormat：border=1、cellSpacing=0、
       cellPadding=4、alignment=AlignLeft；B2 toHtml 的硬编码同值）。
       [B9] headerRowCount=0（Qt 缺省）、borderCollapse=true（**Qt 6.8 缺省
       true**，6.8 前为 false；qtextformat.cpp:3161 `setBorderCollapse(true)`）。 */
    t->border = 1;
    t->cellSpacing = 0;
    t->cellPadding = 4;
    t->alignment = (int)XTDAlignment_Left;
    t->headerRowCount = 0;
    t->borderCollapse = true;
    self->m_tableCount++;
    return self->m_tableCount - 1;
}

/** @brief 移除表格条目（释放 cells；后续条目整体前移）。 */
static void xtd_tableRemoveEntry(XTextDocument* self, int tableIndex)
{
    int i;
    if (!self || tableIndex < 0 || tableIndex >= self->m_tableCount) return;
    if (self->m_tables[tableIndex].cells) {
        XFree_System(self->m_tables[tableIndex].cells);
        self->m_tables[tableIndex].cells = NULL;
    }
    for (i = tableIndex + 1; i < self->m_tableCount; ++i)
        self->m_tables[i - 1] = self->m_tables[i];
    self->m_tableCount--;
    XMemset(&self->m_tables[self->m_tableCount], 0, sizeof(XTDTable));
}

/**
 * @brief 重设单元格网格（保留重叠区条目；新增槽位显式置 -1）。
 * @details MSVC /RTC1：新分配槽位必须显式初始化（-1=空槽，0=块 0 会
 *          静默把整格错误指向首块）。
 */
static bool xtd_tableResizeGrid(XTDTable* t, int rows, int columns)
{
    XTDTableCell* nc;
    int n;
    int i;
    int r;
    int c;
    if (!t || rows <= 0 || columns <= 0) return false;
    if (rows > XTD_MAX_TABLE_ROWS || columns > XTD_MAX_TABLE_ROWS) return false;
    if (rows == t->rows && columns == t->columns) return true;
    n = rows * columns;
    if (n > XTD_MAX_BLOCKS) return false;
    nc = (XTDTableCell*)XMalloc_System(sizeof(XTDTableCell) * (size_t)n);
    if (!nc) return false;
    /* [B9 /RTC1] 整块清零后填空槽哨兵（fmt 字段不得留栈垃圾）。 */
    XMemset(nc, 0, sizeof(XTDTableCell) * (size_t)n);
    for (i = 0; i < n; ++i) nc[i].blockIndex = -1;
    for (r = 0; r < t->rows && r < rows; ++r) {
        for (c = 0; c < t->columns && c < columns; ++c)
            nc[r * columns + c] = t->cells[r * t->columns + c];
    }
    XFree_System(t->cells);
    t->cells = nc;
    t->rows = rows;
    t->columns = columns;
    return true;
}

/* ---- 块索引重映射（对标 QTextTablePrivate::fragmentAdded/Removed 的
 *      dirty 重算，qtexttable.cpp:361-401；本层直接改单元格块下标） ---- */

/** @brief 块数组在 at 处插入 count 块后：所有 >= at 的单元格块下标后移。 */
static void xtd_tablesRemapInsert(XTextDocument* self, int at, int count)
{
    int t;
    int c;
    int n;
    if (!self || count <= 0) return;
    for (t = 0; t < self->m_tableCount; ++t) {
        XTDTable* tb = &self->m_tables[t];
        n = tb->rows * tb->columns;
        for (c = 0; c < n; ++c) {
            if (tb->cells[c].blockIndex >= at)
                tb->cells[c].blockIndex += count;
        }
    }
}

/** @brief 块数组删除 [at, at+count) 后：范围内的单元格置空槽、之后的前移。 */
static void xtd_tablesRemapRemove(XTextDocument* self, int at, int count)
{
    int t;
    int c;
    int n;
    if (!self || count <= 0) return;
    for (t = 0; t < self->m_tableCount; ++t) {
        XTDTable* tb = &self->m_tables[t];
        n = tb->rows * tb->columns;
        for (c = 0; c < n; ++c) {
            int bi = tb->cells[c].blockIndex;
            if (bi < 0) continue;
            if (bi >= at && bi < at + count)
                tb->cells[c].blockIndex = -1;
            else if (bi >= at + count)
                tb->cells[c].blockIndex -= count;
        }
    }
}

/** @brief 丢弃所有「单元格全部空槽」的表（块已被文本编辑删光的空壳）。 */
static void xtd_tablesPruneEmpty(XTextDocument* self)
{
    int t = 0;
    if (!self) return;
    while (t < self->m_tableCount) {
        XTDTable* tb = &self->m_tables[t];
        int n = tb->rows * tb->columns;
        int c;
        bool live = false;
        for (c = 0; c < n; ++c) {
            if (tb->cells[c].blockIndex >= 0) {
                live = true;
                break;
            }
        }
        if (live)
            ++t;
        else
            xtd_tableRemoveEntry(self, t);
    }
}

/* ---- 单元格查询 ---- */

/** @brief 块下标 → (表格, 行, 列)；非表格单元格返回 -1。 */
static int xtd_tableFindCellBlock(const XTextDocument* self, int blockIndex,
                                  int* tableIndex, int* row, int* column)
{
    int t;
    if (!self || blockIndex < 0) return -1;
    for (t = 0; t < self->m_tableCount; ++t) {
        const XTDTable* tb = &self->m_tables[t];
        int n = tb->rows * tb->columns;
        int c;
        for (c = 0; c < n; ++c) {
            if (tb->cells[c].blockIndex == blockIndex) {
                if (tableIndex) *tableIndex = t;
                if (row) *row = c / tb->columns;
                if (column) *column = c % tb->columns;
                return t;
            }
        }
    }
    return -1;
}

/** @brief 清块上的表格镜像位（块移出表格/被摘除时用）。 */
static void xtd_tableClearBlockBits(XTextDocument* self, int blockIndex)
{
    XTDBlock* blk;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    blk = &self->m_blocks[blockIndex];
    blk->isTable = 0;
    blk->tableRow = 0;
    blk->tableCol = 0;
}

/** @brief 清所有块的表格镜像位（快照回放失败时撤销已写的镜像，防半表）。 */
static void xtd_tableClearAllBits(XTextDocument* self)
{
    int i;
    if (!self || !self->m_blocks) return;
    for (i = 0; i < self->m_blockCount; ++i)
        xtd_tableClearBlockBits(self, i);
}

/** @brief 文档活动光标钳到当前合法区间（结构删除后防「位置悬垂」）。
 *  @note  只钳位置、不发信号：结构操作自己的 contentsChange 已表达变更；
 *         undo/redo 的元数据映射另走 xtd_adjustActiveCursor。 */
static void xtd_clampActiveCursor(XTextDocument* self)
{
    int cc;
    if (!self) return;
    cc = XTextDocument_characterCountBytes(self);
    if (cc < 1) cc = 1;
    if (self->m_cursorPosition >= cc) self->m_cursorPosition = cc - 1;
    if (self->m_cursorPosition < 0) self->m_cursorPosition = 0;
}

/** @brief 把容器现状写回块的派生镜像位（isTable/tableRow/tableCol）。 */
static void xtd_tableSyncBits(XTextDocument* self, const XTDTable* t)
{
    int r;
    int c;
    if (!self || !t) return;
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < t->columns; ++c) {
            int bi = t->cells[r * t->columns + c].blockIndex;
            XTDBlock* blk;
            if (bi < 0 || bi >= self->m_blockCount) continue;
            blk = &self->m_blocks[bi];
            blk->isTable = 1;
            blk->tableRow = (uint32_t)(r > 255 ? 255 : r);
            blk->tableCol = (uint32_t)(c > 255 ? 255 : c);
        }
    }
}

/* ---- 块数组结构操作（表格用例内部使用；块数预算由调用方预检） ---- */

/** @brief 在块下标 at 处插入 count 个空块（表格单元格块）并重映射表格索引。 */
static bool xtd_blocksInsertEmpty(XTextDocument* self, int at, int count)
{
    if (!self || !self->m_blocks || count <= 0) return count <= 0;
    if (at < 0) at = 0;
    if (at > self->m_blockCount) at = self->m_blockCount;
    if (self->m_blockCount + count > XTD_MAX_BLOCKS) return false;
    xtd_ensureCapacity(self, self->m_blockCount + count);
    if (self->m_blockCount + count > self->m_capacity) return false;
    if (at < self->m_blockCount) {
        XMemmove(&self->m_blocks[at + count], &self->m_blocks[at],
                 sizeof(XTDBlock) * (size_t)(self->m_blockCount - at));
    }
    XMemset(&self->m_blocks[at], 0, sizeof(XTDBlock) * (size_t)count);
    self->m_blockCount += count;
    xtd_tablesRemapInsert(self, at, count);
    return true;
}

/**
 * @brief 删除块 [at, at+count)（释放片段/块格式；尾部槽清零防重复指针）。
 * @return 被删除的文档字符数 = Σ(块文本字节 + 1 个块分隔符)。
 */
static int xtd_blocksRemoveRange(XTextDocument* self, int at, int count)
{
    int i;
    int j;
    int removedChars = 0;
    if (!self || !self->m_blocks || count <= 0) return 0;
    if (at < 0 || at >= self->m_blockCount) return 0;
    if (at + count > self->m_blockCount) count = self->m_blockCount - at;
    for (i = at; i < at + count; ++i) {
        XTDBlock* blk = &self->m_blocks[i];
        removedChars += xtd_blockCharCount(blk) + 1;
        for (j = 0; j < blk->fragmentCount; ++j)
            xtd_fragClear(&blk->fragments[j]);
        if (blk->blockFormat) {
            XClassDelete(blk->blockFormat);
            blk->blockFormat = NULL;
        }
    }
    if (at + count < self->m_blockCount) {
        XMemmove(&self->m_blocks[at], &self->m_blocks[at + count],
                 sizeof(XTDBlock) * (size_t)(self->m_blockCount - at - count));
    }
    XMemset(&self->m_blocks[self->m_blockCount - count], 0,
            sizeof(XTDBlock) * (size_t)count);
    self->m_blockCount -= count;
    if (self->m_blockCount < 1) {
        self->m_blockCount = 1;
        XMemset(&self->m_blocks[0], 0, sizeof(XTDBlock));
    }
    xtd_tablesRemapRemove(self, at, count);
    return removedChars;
}

/**
 * @brief 收集 [row0,row1)×[col0,col1) 区域内的**活**单元格块下标（升序）。
 * @details 空槽（blockIndex=-1，块已被文本编辑删除）不占块、不得参与删除；
 *          否则「按 num*cols 连续删除」会越过本行/本列到相邻块（复习 ①②
 *          的 plain 丢字根因）。n ≤ cap（cap 传区域格数）。
 */
static int xtd_tableCollectLiveBlocks(const XTDTable* t, int row0, int row1,
                                      int col0, int col1, int* out, int cap)
{
    int r;
    int c;
    int n = 0;
    int i;
    int j;
    if (!t || !out || cap <= 0) return 0;
    for (r = row0; r < row1; ++r) {
        for (c = col0; c < col1; ++c) {
            int bi = t->cells[r * t->columns + c].blockIndex;
            if (bi < 0 || n >= cap) continue;
            out[n++] = bi;
        }
    }
    /* 升序插入排序（n ≤ XTD_MAX_BLOCKS=256，量小）。 */
    for (i = 1; i < n; ++i) {
        int v = out[i];
        j = i - 1;
        while (j >= 0 && out[j] > v) {
            out[j + 1] = out[j];
            --j;
        }
        out[j + 1] = v;
    }
    return n;
}

/**
 * @brief 列插入锚点：从 (r, fromCol) 起按块序（行优先）找下一个活块。
 * @details [B11] (r,fromCol) 可能是纵跨主格的 continued（无块）——Qt
 *          insertColumns 的 do-while 跳过纵跨 continued 找逻辑插入点
 *          （qtexttable.cpp:752-768）同款问题；本层块是显式数组，新列块
 *          插在「块序下一个活块」之前即落在正确的行尾段（fromCol ≥ 列数
 *          时行内循环不跑，直接续找下一行——物理上插在该块前 = 本行
 *          尾段）。全表无活块返回 -1。
 */
static int xtd_tableRowAnchor(const XTDTable* t, int r, int fromCol)
{
    int c;
    for (; r < t->rows; ++r, fromCol = 0) {
        for (c = fromCol; c < t->columns; ++c) {
            int bi = t->cells[r * t->columns + c].blockIndex;
            if (bi >= 0) return bi;
        }
    }
    /* 表尾兜底（追加列时最后一行无"下一个活块"）：新块插在表内最后
     * 一个活块之后（= 表后块之前——块序上行尾段）。 */
    {
        int n = t->rows * t->columns;
        int i;
        int last = -1;
        for (i = n - 1; i >= 0; --i) {
            if (t->cells[i].blockIndex >= 0) {
                last = t->cells[i].blockIndex;
                break;
            }
        }
        return last + 1;
    }
}

/* ---- 表格快照（撤销/重做载荷） ----
 * 载荷布局（int 数组，内存字节序、仅本进程内使用）：
 *   [tableCount]
 *   逐表：[rows][columns][border][cellSpacing][cellPadding][alignment]
 *         [headerRowCount][borderCollapse]
 *         然后 rows*columns 个单元格，每格 7 个 int：
 *         [blockIndex][fgColor][bgColor][fmtFlags][rowSpan][columnSpan]
 *         [continued]
 *         （-1=空槽；fg/bg 为 ARGB 位模式经 int 往返；fmtFlags 见
 *          xtd_cellFmtFlags/xtd_cellFmtFromFlags；[B11] 后三 int 为
 *          合并跨度字段原值往返——主格 span ≥1、continued 格 0/1）
 * 无表时返回 NULL（快照「没有表格状态」）。
 * [B9] 新增字段与 cell 格式随快照往返，撤销一步复原（任务书验收③）。
 * [B11] 合并态（rowSpan/columnSpan/continued）随快照往返：undo 一步
 * 复原合并态。
 * **版本注意**：载荷为本进程内 int 数组、只经本进程序列化/反序列化，
 * 不与旧版本二进制交换；字段顺序在 serialize/restore 两处严格对称。 */

static char* xtd_tablesSerialize(const XTextDocument* self)
{
    int total = 1;
    int t;
    int o = 0;
    int* buf;
    if (!self || self->m_tableCount <= 0) return NULL;
    for (t = 0; t < self->m_tableCount; ++t) {
        total += 8 + self->m_tables[t].rows * self->m_tables[t].columns * 7;
    }
    buf = (int*)XMalloc_System(sizeof(int) * (size_t)total);
    if (!buf) return NULL;
    buf[o++] = self->m_tableCount;
    for (t = 0; t < self->m_tableCount; ++t) {
        const XTDTable* tb = &self->m_tables[t];
        int n = tb->rows * tb->columns;
        int c;
        buf[o++] = tb->rows;
        buf[o++] = tb->columns;
        buf[o++] = tb->border;
        buf[o++] = tb->cellSpacing;
        buf[o++] = tb->cellPadding;
        buf[o++] = tb->alignment;
        buf[o++] = tb->headerRowCount;
        buf[o++] = tb->borderCollapse ? 1 : 0;
        for (c = 0; c < n; ++c) {
            buf[o++] = tb->cells[c].blockIndex;
            buf[o++] = (int)tb->cells[c].fmt.fgColor;
            buf[o++] = (int)tb->cells[c].fmt.bgColor;
            buf[o++] = xtd_cellFmtFlags(&tb->cells[c].fmt);
            buf[o++] = tb->cells[c].rowSpan;
            buf[o++] = tb->cells[c].columnSpan;
            buf[o++] = tb->cells[c].continued;
        }
    }
    return (char*)buf;
}

/**
 * @brief 从快照载荷重建表格容器（文本已由 xtd_restoreSnapshot 恢复）。
 * @note  载荷损坏/尺寸越界时安全中止（已建的条目由 xtd_tablesClear 收拾）；
 *        块下标越界者置 -1（不悬垂）。
 */
static void xtd_tablesRestore(XTextDocument* self, const char* payload)
{
    const int* buf = (const int*)payload;
    int count;
    int t;
    int o = 0;
    if (!self) return;
    xtd_tablesClear(self);
    if (!payload) return;
    count = buf[o++];
    if (count <= 0 || count > XTD_MAX_BLOCKS) return;
    if (!xtd_tableEnsureCapacity(self, count)) return;
    for (t = 0; t < count; ++t) {
        int rows = buf[o++];
        int cols = buf[o++];
        int border = buf[o++];
        int spacing = buf[o++];
        int padding = buf[o++];
        int alignment = buf[o++];
        int headerRows = buf[o++];
        int collapse = buf[o++];
        int n;
        int c;
        XTDTable* tb;
        if (rows <= 0 || cols <= 0 || rows > XTD_MAX_TABLE_ROWS ||
            cols > XTD_MAX_TABLE_ROWS || rows * cols > XTD_MAX_BLOCKS) {
            xtd_tablesClear(self);
            xtd_tableClearAllBits(self);
            return;
        }
        n = rows * cols;
        tb = &self->m_tables[self->m_tableCount];
        XMemset(tb, 0, sizeof(*tb));
        tb->cells = (XTDTableCell*)XMalloc_System(sizeof(XTDTableCell) *
                                                  (size_t)n);
        if (!tb->cells) {
            xtd_tablesClear(self);
            xtd_tableClearAllBits(self);
            return;
        }
        /* [B9 /RTC1] 清零 cells（fmt 的字符串指针字段必须显式置 NULL）。 */
        XMemset(tb->cells, 0, sizeof(XTDTableCell) * (size_t)n);
        tb->rows = rows;
        tb->columns = cols;
        tb->border = border;
        tb->cellSpacing = spacing;
        tb->cellPadding = padding;
        tb->alignment = alignment;
        tb->headerRowCount = headerRows;
        tb->borderCollapse = collapse ? true : false;
        for (c = 0; c < n; ++c) {
            int bi = buf[o++];
            int fg = buf[o++];
            int bg = buf[o++];
            int flags = buf[o++];
            int rs = buf[o++];
            int cs = buf[o++];
            int cont = buf[o++];
            int cr = c / cols;
            int cc = c % cols;
            tb->cells[c].blockIndex =
                (bi >= 0 && bi < self->m_blockCount) ? bi : -1;
            /* cell 格式纯值字段回放（字符串指针恒 NULL，由 XMemset 保证）。 */
            tb->cells[c].fmt.fgColor = (uint32_t)fg;
            tb->cells[c].fmt.bgColor = (uint32_t)bg;
            xtd_cellFmtFromFlags(&tb->cells[c].fmt, flags);
            /* [B11] 跨度字段回放 + 防御钳位（主格 span 越网格钳到边界，
             * continued 归一 0/1——载荷损坏不产生越界绘制）。 */
            tb->cells[c].continued = cont ? 1 : 0;
            if (tb->cells[c].continued) {
                tb->cells[c].rowSpan = 0;
                tb->cells[c].columnSpan = 0;
            } else {
                if (rs < 0) rs = 0;
                if (cs < 0) cs = 0;
                if (rs > 0 && cr + rs > rows) rs = rows - cr;
                if (cs > 0 && cc + cs > cols) cs = cols - cc;
                tb->cells[c].rowSpan = rs;
                tb->cells[c].columnSpan = cs;
            }
        }
        self->m_tableCount++;
        xtd_tableSyncBits(self, tb);
    }
}

/* ---- 文档表格 API ---- */

int XTextDocument_insertTable(XTextDocument* self, int rows, int columns)
{
    if (!self) return -1;
    return XTextDocument_insertTableAt(self, self->m_cursorPosition, rows,
                                       columns);
}

int XTextDocument_insertTableAt(XTextDocument* self, int pos, int rows,
                                int columns)
{
    int bi;
    int off;
    int at;
    int count;
    int firstCell;
    int total;
    int tableIndex;
    if (!self || !self->m_blocks) return -1;
    if (rows <= 0 || columns <= 0) return -1;
    /* 与恢复侧同口径（复习 ⑤）：超镜像位宽的行/列拒绝，不静默钳位。 */
    if (rows > XTD_MAX_TABLE_ROWS || columns > XTD_MAX_TABLE_ROWS) return -1;
    count = rows * columns;
    /* 预算：count 个单元格块 + 拆块 1 块，必须一次成功（不留半张表）。 */
    total = self->m_blockCount + count + 1;
    if (count > XTD_MAX_BLOCKS || total > XTD_MAX_BLOCKS) return -1;
    if (XTextDocument_characterCountBytes(self) <= 0) return -1;
    if (pos < 0) pos = 0;
    if (pos > XTextDocument_characterCountBytes(self) - 1)
        pos = XTextDocument_characterCountBytes(self) - 1;
    xtd_posLocate(self, pos, &bi, &off);
    /* 表格嵌套不支持（Qt 可嵌套于单元格；本层一格一块的有界模型不支持）。 */
    if (xtd_tableFindCellBlock(self, bi, NULL, NULL, NULL) >= 0) return -1;
    if (!xtd_tableEnsureCapacity(self, self->m_tableCount + 1)) return -1;
    xtd_ensureCapacity(self, total);
    if (total > self->m_capacity) return -1;
    xtd_editBeforeChange(self);
    if (!xtd_blockSplitAt(self, bi, off)) {
        /* 拆块失败（容量/块预算已在上面预检；这里只兜参数非法）：
         * 占位快照弹回，不留半截文档。 */
        if (self->m_editBlockDepth == 0 && self->m_undoTop > 0)
            xtd_dropTopSnapshot(self);
        return -1;
    }
    at = bi + 1;
    if (!xtd_blocksInsertEmpty(self, at, count)) {
        /* 不可达（预算已预检）；保持失败即回滚快照的契约。 */
        if (self->m_editBlockDepth == 0 && self->m_undoTop > 0)
            xtd_dropTopSnapshot(self);
        return -1;
    }
    firstCell = at;
    tableIndex = xtd_tableAdd(self, rows, columns, firstCell);
    if (tableIndex < 0) {
        /* 表格表分配失败：已插的块回滚（块数组恢复 + 表格重映射）。 */
        xtd_blocksRemoveRange(self, at, count);
        if (self->m_editBlockDepth == 0 && self->m_undoTop > 0)
            xtd_dropTopSnapshot(self);
        return -1;
    }
    xtd_tableSyncBits(self, &self->m_tables[tableIndex]);
    /* 变更区间：拆块的 1 个分隔符 + count 个单元格块分隔符（从 pos 起）。 */
    xtd_editAfterChange(self, pos, 0, count + 1, (int)XTDUndoOp_MoveCursor,
                        (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    /* Qt 语义：insertTable 后光标落进表格首格（qtextcursor.cpp:2151
     * `d->setPosition(pos+1)`）。 */
    if (self->m_editBlockDepth <= 0)
        XTextDocument_setCursorPosition(self,
                                        xtd_blockTextStart(self, firstCell));
    return tableIndex;
}

int XTextDocument_tableCount(const XTextDocument* self)
{
    return self ? self->m_tableCount : 0;
}

XTDTable* XTextDocument_tableAt(XTextDocument* self, int tableIndex)
{
    if (!self || tableIndex < 0 || tableIndex >= self->m_tableCount)
        return NULL;
    return &self->m_tables[tableIndex];
}

const XTDTable* XTextDocument_tableAt_const(const XTextDocument* self,
                                            int tableIndex)
{
    if (!self || tableIndex < 0 || tableIndex >= self->m_tableCount)
        return NULL;
    return &self->m_tables[tableIndex];
}

int XTextDocument_tableAtPosition(const XTextDocument* self, int position)
{
    int bi;
    int off;
    if (!self || self->m_blockCount <= 0) return -1;
    if (position < 0) position = 0;
    xtd_posLocate(self, position, &bi, &off);
    return xtd_tableFindCellBlock(self, bi, NULL, NULL, NULL);
}

int XTextDocument_tableAtBlock(const XTextDocument* self, int blockIndex,
                               int* row, int* column)
{
    return xtd_tableFindCellBlock(self, blockIndex, NULL, row, column);
}

int XTextDocument_tableRows(const XTextDocument* self, int tableIndex)
{
    const XTDTable* t = XTextDocument_tableAt_const(self, tableIndex);
    return t ? t->rows : 0;
}

int XTextDocument_tableColumns(const XTextDocument* self, int tableIndex)
{
    const XTDTable* t = XTextDocument_tableAt_const(self, tableIndex);
    return t ? t->columns : 0;
}

const XTDTableCell* XTextDocument_tableCellAt(const XTextDocument* self,
                                              int tableIndex, int row,
                                              int column)
{
    const XTDTable* t = XTextDocument_tableAt_const(self, tableIndex);
    if (!t || row < 0 || row >= t->rows || column < 0 ||
        column >= t->columns)
        return NULL;
    /* [B11] 合并态：continued 位置重定向主格（Qt cellAt 走 grid 命中
     * 主格，qtexttable.cpp:548-563；探针 P0/P7）。 */
    return xtd_cellMaster(t, row, column);
}

int XTextDocument_tableCellBlockIndex(const XTextDocument* self,
                                      int tableIndex, int row, int column)
{
    const XTDTableCell* cell =
        XTextDocument_tableCellAt(self, tableIndex, row, column);
    return cell ? cell->blockIndex : -1;
}

char* XTextDocument_tableCellText(const XTextDocument* self, int tableIndex,
                                  int row, int column)
{
    const XTDTableCell* cell =
        XTextDocument_tableCellAt(self, tableIndex, row, column);
    const XTDBlock* blk;
    size_t len = 0;
    size_t o = 0;
    char* out;
    int j;
    if (!cell || cell->blockIndex < 0 || cell->blockIndex >= self->m_blockCount) {
        /* 空槽/越界：返回空串对象（契约：空串而非 NULL；调用方统一释放）。 */
        out = (char*)XMalloc_System(1);
        if (out) out[0] = '\0';
        return out;
    }
    blk = &self->m_blocks[cell->blockIndex];
    for (j = 0; j < blk->fragmentCount; ++j)
        len += XStrlen(xtd_fragText(&blk->fragments[j]));
    out = (char*)XMalloc_System(len + 1);
    if (!out) return NULL;
    for (j = 0; j < blk->fragmentCount; ++j) {
        const char* t = xtd_fragText(&blk->fragments[j]);
        size_t n = XStrlen(t);
        if (n > 0) {
            XMemcpy(out + o, t, n);
            o += n;
        }
    }
    out[o] = '\0';
    return out;
}

bool XTextDocument_tableFormat(const XTextDocument* self, int tableIndex,
                               XTDTableFormat* fmt)
{
    const XTDTable* t = XTextDocument_tableAt_const(self, tableIndex);
    if (!t || !fmt) return false;
    fmt->border = t->border;
    fmt->cellSpacing = t->cellSpacing;
    fmt->cellPadding = t->cellPadding;
    fmt->alignment = t->alignment;
    /* [B9] 新增字段随格式读出（与 setTableFormat 同序）。 */
    fmt->headerRowCount = t->headerRowCount;
    fmt->borderCollapse = t->borderCollapse;
    return true;
}

bool XTextDocument_setTableFormat(XTextDocument* self, int tableIndex,
                                  const XTDTableFormat* fmt)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    if (!t || !fmt) return false;
    if (t->border == fmt->border && t->cellSpacing == fmt->cellSpacing &&
        t->cellPadding == fmt->cellPadding && t->alignment == fmt->alignment &&
        t->headerRowCount == fmt->headerRowCount &&
        t->borderCollapse == fmt->borderCollapse)
        return true; /* 同值早退（不占撤销步）。 */
    xtd_editBeforeChange(self);
    t->border = fmt->border;
    t->cellSpacing = fmt->cellSpacing;
    t->cellPadding = fmt->cellPadding;
    t->alignment = fmt->alignment;
    t->headerRowCount = fmt->headerRowCount;
    t->borderCollapse = fmt->borderCollapse;
    xtd_changed(self);
    return true;
}

int XTextDocument_tableHeaderRowCount(const XTextDocument* self,
                                      int tableIndex)
{
    const XTDTable* t = XTextDocument_tableAt_const(self, tableIndex);
    return t ? t->headerRowCount : 0;
}

bool XTextDocument_setTableHeaderRowCount(XTextDocument* self, int tableIndex,
                                          int count)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    if (!t) return false;
    if (count < 0) count = 0;
    if (count > t->rows) count = t->rows; /* Qt: qMin(header, rows-1) 口径。 */
    if (t->headerRowCount == count) return true;
    xtd_editBeforeChange(self);
    t->headerRowCount = count;
    xtd_changed(self);
    return true;
}

bool XTextDocument_tableBorderCollapse(const XTextDocument* self,
                                       int tableIndex)
{
    const XTDTable* t = XTextDocument_tableAt_const(self, tableIndex);
    return t ? t->borderCollapse : false;
}

bool XTextDocument_setTableBorderCollapse(XTextDocument* self, int tableIndex,
                                          bool collapse)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    if (!t) return false;
    if (t->borderCollapse == collapse) return true;
    xtd_editBeforeChange(self);
    t->borderCollapse = collapse;
    xtd_changed(self);
    return true;
}

bool XTextDocument_tableCellFormat(const XTextDocument* self, int tableIndex,
                                   int row, int column, XTDCharFormat* fmt)
{
    const XTDTableCell* cell =
        XTextDocument_tableCellAt(self, tableIndex, row, column);
    if (!cell || !fmt) return false;
    /* 纯值返回：仅拷贝纯值字段（fmt 的 XString* 指针由调用方清零/忽略）。 */
    XMemset(fmt, 0, sizeof(*fmt));
    xtd_cellFmtAssign(fmt, &cell->fmt);
    return true;
}

bool XTextDocument_setTableCellFormat(XTextDocument* self, int tableIndex,
                                      int row, int column,
                                      const XTDCharFormat* fmt)
{
    XTDTableCell* cell;
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    XTDCharFormat value;
    int masterIdx;
    if (!t || !fmt) return false;
    /* [B11 复核修复] 写**主格**条目：continued 位置（cellAt 重定向主格）
     * 若写原始条目 = 写到死格（渲染跳过、下次 split/merge 被 memset
     * 抹掉）。Qt setFormat 作用于 cellAt 返回的主格句柄
     * （qtexttable.cpp:548-557）。 */
    masterIdx = xtd_cellMasterIndex(t, row, column);
    if (masterIdx < 0) return false;
    cell = &t->cells[masterIdx];
    /* 只吸纳纯值字段；字符串指针一律不入栈（所有权子集契约）。 */
    XMemset(&value, 0, sizeof(value));
    xtd_cellFmtAssign(&value, fmt);
    if (xtd_cellFmtEqual(&cell->fmt, &value)) return true;
    xtd_editBeforeChange(self);
    xtd_cellFmtAssign(&cell->fmt, &value);
    xtd_changed(self);
    return true;
}

/* ---- [B11] 合并/拆分（对标 QTextTable::mergeCells/splitCell）---- */

/**
 * @brief 往块尾追加一段 UTF-8 文本（内部路径：**不压快照、不登记**——
 *        登记统一由调用方的 xtd_editAfterChange 完成；addFragment 会
 *        xtd_saveSnapshot，编辑块外调用会裂成多步撤销，禁用）。
 * @details 片段槽满（XTD_MAX_FRAGMENTS_PER_BLOCK）时并入最后片段
 *          （removeTable 合并尾块的既有套路，XTextDocument.c:5764-5768）。
 */
static bool xtd_blockAppendTextInternal(XTextDocument* self, int blockIndex,
                                        const char* utf8)
{
    XTDBlock* blk;
    XTDFragment* pf;
    size_t len;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount)
        return false;
    if (!utf8 || !(len = XStrlen(utf8))) return true; /* 空串 no-op。 */
    blk = &self->m_blocks[blockIndex];
    if (blk->fragmentCount >= XTD_MAX_FRAGMENTS_PER_BLOCK) {
        pf = &blk->fragments[XTD_MAX_FRAGMENTS_PER_BLOCK - 1];
        if (!pf->text) {
            pf->text = XString_create();
            if (!pf->text) return false;
        }
        XString_append_with_length_utf8(pf->text, utf8, len);
        return true;
    }
    pf = &blk->fragments[blk->fragmentCount];
    XMemset(pf, 0, sizeof(*pf));
    pf->m_fmtPoolIndex = -1; /* 未入池哨兵（池索引 0 起，addFragment 同款）。 */
    pf->text = XString_create_utf8(utf8);
    if (!pf->text) return false;
    blk->fragmentCount = (uint8_t)(blk->fragmentCount + 1);
    xtd_fragPoolSync(self, blockIndex, blk->fragmentCount - 1);
    return true;
}

/**
 * @brief      合并单元格（qtexttable.cpp:964 语义；取证见头注释）。
 * @details    步骤（顺序敏感）：
 *             ① Qt 检查链：锚点主格起点 → 钳位 → 小于当前跨度 no-op →
 *                四组边缘邻接检查（qtexttable.cpp:972-999）；
 *             ② 内容搬入：矩形内其余格文本按行优先以空格分隔追加到主格
 *                （Qt 搬入主格 P0 实测；跨行 Qt 用段落分隔——本层一格一块
 *                统一空格，模型边界差异）；
 *             ③ 被覆盖格承载块删除（collectLiveBlocks 收矩形活块、排除
 *                主格块，从高到低删——主格块行优先在最前不受扰动；
 *                xtd_blocksRemoveRange 内部重映射自动把被删格置空槽）；
 *             ④ 矩形内除主格 memset 成 continued；主格写 rowSpan/colSpan；
 *             ⑤ 一步撤销（xtd_editBeforeChange 的表格快照含新字段）。
 */
bool XTextDocument_mergeTableCells(XTextDocument* self, int tableIndex,
                                   int row, int column, int numRows,
                                   int numCols)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    const XTDTableCell* master;
    int masterIdx;
    int masterRow;
    int masterCol;
    int curRS;
    int curCS;
    int masterBi;
    int changeFrom;
    int removedChars;
    int addedChars;
    int r;
    int c;
    int* blocks;
    int nb;
    int i;
    char* joined;
    size_t joinedLen;
    bool needSpace;
    if (!t) return false;
    if (row < 0 || row >= t->rows || column < 0 || column >= t->columns)
        return false;
    if (numRows < 1 || numCols < 1) return false;
    /* Qt :972-976：cellAt(row,column) 必须是主格起点（continued 锚点
     * no-op，探针 P9a）。 */
    masterIdx = xtd_cellMasterIndex(t, row, column);
    masterRow = masterIdx / t->columns;
    masterCol = masterIdx % t->columns;
    if (masterRow != row || masterCol != column) return false;
    master = &t->cells[masterIdx];
    curRS = xtd_cellRowSpanOf(master);
    curCS = xtd_cellColSpanOf(master);
    /* Qt :981-982：qMin 钳到表边界（探针 P9b merge(0,0,99,99) 钳全表）。 */
    if (numRows > t->rows - row) numRows = t->rows - row;
    if (numCols > t->columns - column) numCols = t->columns - column;
    /* Qt :985-986：小于当前跨度 no-op（探针 P9c）。 */
    if (numRows < curRS || numCols < curCS) return false;
    /* Qt :989-999：矩形边缘不得切割他格跨度（四组邻接主格比较；越界侧
     * 跳过——Qt 的 cellAt 越界返回 invalid 与格必不等，探针 P10 实测
     * 边缘切割拒绝）。 */
    for (r = row; r < row + numRows; ++r) {
        if (column > 0 &&
            xtd_cellMasterIndex(t, r, column) ==
                xtd_cellMasterIndex(t, r, column - 1))
            return false;
        if (column + numCols < t->columns &&
            xtd_cellMasterIndex(t, r, column + numCols) ==
                xtd_cellMasterIndex(t, r, column + numCols - 1))
            return false;
    }
    for (c = column; c < column + numCols; ++c) {
        if (row > 0 &&
            xtd_cellMasterIndex(t, row, c) ==
                xtd_cellMasterIndex(t, row - 1, c))
            return false;
        if (row + numRows < t->rows &&
            xtd_cellMasterIndex(t, row + numRows, c) ==
                xtd_cellMasterIndex(t, row + numRows - 1, c))
            return false;
    }
    /* 预检：矩形内活块数 = 矩形格数上界；主格块保留、其余可删。 */
    blocks = (int*)XMalloc_System(sizeof(int) *
                                 (size_t)(numRows * numCols));
    if (!blocks) return false;
    nb = xtd_tableCollectLiveBlocks(t, row, row + numRows, column,
                                    column + numCols, blocks,
                                    numRows * numCols);
    masterBi = master->blockIndex;
    changeFrom = (masterBi >= 0 && masterBi < self->m_blockCount)
                     ? xtd_blockTextStart(self, masterBi) : 0;
    xtd_editBeforeChange(self);
    /* ② 内容搬入（块删除前取样；continued 格无块 ⇒ tableCellText 空串
     * 自动跳过）。 */
    joined = NULL;
    joinedLen = 0;
    addedChars = 0;
    needSpace = false;
    if (masterBi >= 0) {
        const XTDBlock* mb = &self->m_blocks[masterBi];
        needSpace = xtd_blockCharCount(mb) > 0;
    }
    for (r = row; r < row + numRows; ++r) {
        for (c = column; c < column + numCols; ++c) {
            const XTDTableCell* raw;
            char* piece;
            size_t plen;
            if (r == row && c == column) continue; /* 主格自身。 */
            /* [B11 复核修复] 逐**原始条目**判重：continued 格的内容已在
             * 其主格处计过——tableCellText 经 cellAt 重定向主格
             * （XTextDocument.c 的 tableCellText），不跳过会把主格文本
             * 重复追加（同矩形再 merge ⇒ 内容成倍膨胀）。Qt 的等价口径
             * 是 grid 里已被擦除 cell 的位置读回主格 fragment 后
             * `if (fragment == cellFragment) continue`
             * （qtexttable.cpp:1027-1039）；矩形内其它主格（完全落在
             * 矩形内的小合并块）在其起点计一次。 */
            raw = &t->cells[r * t->columns + c];
            if (raw->continued) continue;
            piece = XTextDocument_tableCellText(self, tableIndex, r, c);
            if (!piece) continue;
            plen = XStrlen(piece);
            if (plen > 0) {
                size_t grow = (needSpace ? 1 : 0) + plen;
                char* nj = (char*)XRealloc_System(joined, joinedLen + grow + 1);
                if (nj) {
                    joined = nj;
                    if (needSpace) joined[joinedLen++] = ' ';
                    XMemcpy(joined + joinedLen, piece, plen);
                    joinedLen += plen;
                    joined[joinedLen] = '\0';
                    needSpace = true;
                }
            }
            XFree_System(piece);
        }
    }
    if (joined) {
        if (masterBi >= 0) {
            if (xtd_blockAppendTextInternal(self, masterBi, joined))
                addedChars = (int)joinedLen;
        }
        XFree_System(joined);
    }
    /* ③ 删除被覆盖格的承载块（排除主格块；从高到低——主格块行优先在
     * 最前，低下标不受扰动；xtd_blocksRemoveRange 逐块内部重映射）。 */
    removedChars = 0;
    for (i = nb - 1; i >= 0; --i) {
        if (blocks[i] == masterBi) continue;
        removedChars += xtd_blocksRemoveRange(self, blocks[i], 1);
    }
    XFree_System(blocks);
    /* ④ 矩形内除主格 memset 成 continued（fmt/span 全清——Qt 被合并格
     * 连格式一起消失）；**blockIndex 必须显式置 -1**（无自己的承载块；
     * memset 只给 0，而 0 是合法块下标——漏置会把块 0 当活块卷进后续
     * 删块/重映射）。主格写跨度。 */
    for (r = row; r < row + numRows; ++r) {
        for (c = column; c < column + numCols; ++c) {
            XTDTableCell* cell = &t->cells[r * t->columns + c];
            if (r == row && c == column) continue;
            XMemset(cell, 0, sizeof(*cell));
            cell->blockIndex = -1;
            cell->continued = 1;
        }
    }
    t->cells[masterIdx].rowSpan = numRows;
    t->cells[masterIdx].columnSpan = numCols;
    xtd_tableSyncBits(self, t);
    xtd_editAfterChange(self, changeFrom, removedChars, addedChars,
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    return true;
}

/**
 * @brief      拆分单元格（qtexttable.cpp:1145 语义；取证见头注释）。
 * @details    步骤：
 *             ① (row,column) 重定向主格（Qt :1158-1159，continued 锚点
 *                允许，探针 P5c）；
 *             ② numRows/numCols > 当前跨度 ⇒ false（Qt :1166 no-op；
 *                等于当前跨度 ⇒ 新格 0 个，纯 no-op 成功）；
 *             ③ 新空格块数 = numRows*(colSpan-numCols) +
 *                (rowSpan-numRows)*colSpan（Qt :1177-1191 公式），全部
 *                插在主格块之后（新网格行优先块序：主格块 → 行 mr 的
 *                跨度外新格 → … 与块连续不变量一致）；
 *             ④ 网格回填：旧跨度内、新跨度外的位置成新格（继承主格字符
 *                格式、span=1，Qt :1163-1165 先剥 span 再 indexForFormat
 *                ——新格用主格格式的口径）；新跨度内非主格位置 continued。
 */
bool XTextDocument_splitTableCell(XTextDocument* self, int tableIndex,
                                  int row, int column, int numRows,
                                  int numCols)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    const XTDTableCell* master;
    int masterIdx;
    int masterRow;
    int masterCol;
    int curRS;
    int curCS;
    int masterBi;
    int count;
    int changeFrom;
    int r;
    int c;
    int nextBi;
    if (!t) return false;
    if (row < 0 || row >= t->rows || column < 0 || column >= t->columns)
        return false;
    masterIdx = xtd_cellMasterIndex(t, row, column);
    masterRow = masterIdx / t->columns;
    masterCol = masterIdx % t->columns;
    master = &t->cells[masterIdx];
    curRS = xtd_cellRowSpanOf(master);
    curCS = xtd_cellColSpanOf(master);
    if (numRows < 1 || numCols < 1) return false;
    /* Qt :1166：拆分目标大于当前跨度 no-op。 */
    if (numRows > curRS || numCols > curCS) return false;
    count = numRows * (curCS - numCols) + (curRS - numRows) * curCS;
    if (count <= 0) return true; /* 无新格：纯 no-op（跨度已等于目标）。 */
    masterBi = master->blockIndex;
    if (masterBi < 0 || masterBi >= self->m_blockCount) return false;
    changeFrom = xtd_blockTextStart(self, masterBi);
    if (self->m_blockCount + count > XTD_MAX_BLOCKS) return false;
    xtd_ensureCapacity(self, self->m_blockCount + count);
    if (self->m_blockCount + count > self->m_capacity) return false;
    xtd_editBeforeChange(self);
    /* ③ 主格块后连续插 count 个空块（块内登记挂起；此操作不 touch 表格
     * 容器格条目——新块尚未归属任何格）。 */
    if (!xtd_blocksInsertEmpty(self, masterBi + 1, count)) {
        if (self->m_editBlockDepth == 0 && self->m_undoTop > 0)
            xtd_dropTopSnapshot(self);
        return false;
    }
    /* ④ 网格回填：旧跨度 [mr, mr+curRS)×[mc, mc+curCS)。新格块按行优先
     * 分配：行 [mr, mr+numRows) 的 [mc+numCols, mc+curCS)；行
     * [mr+numRows, mr+curRS) 的整行 [mc, mc+curCS)。 */
    nextBi = masterBi + 1;
    for (r = 0; r < curRS; ++r) {
        int cFrom = (r < numRows) ? (masterCol + numCols) : masterCol;
        int cTo = masterCol + curCS;
        for (c = cFrom; c < cTo; ++c) {
            XTDTableCell* cell =
                &t->cells[(masterRow + r) * t->columns + c];
            XMemset(cell, 0, sizeof(*cell));
            cell->blockIndex = nextBi++;
            xtd_cellFmtAssign(&cell->fmt, &master->fmt);
        }
        /* 新跨度内非主格位置：确保 continued（旧 continued 原样；防御
         * memset 归一——bi 同步置 -1，0 是合法块下标不可留）。 */
        if (r < numRows) {
            for (c = masterCol; c < masterCol + numCols; ++c) {
                if (r == 0 && c == masterCol) continue;
                XMemset(&t->cells[(masterRow + r) * t->columns + c], 0,
                        sizeof(XTDTableCell));
                t->cells[(masterRow + r) * t->columns + c].blockIndex = -1;
                t->cells[(masterRow + r) * t->columns + c].continued = 1;
            }
        }
    }
    t->cells[masterIdx].rowSpan = numRows;
    t->cells[masterIdx].columnSpan = numCols;
    xtd_tableSyncBits(self, t);
    xtd_editAfterChange(self, changeFrom, 0, count,
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    return true;
}

int XTextDocument_tableCellRowSpan(const XTextDocument* self, int tableIndex,
                                   int row, int column)
{
    const XTDTableCell* cell =
        XTextDocument_tableCellAt(self, tableIndex, row, column);
    return cell ? xtd_cellRowSpanOf(cell) : 0;
}

int XTextDocument_tableCellColumnSpan(const XTextDocument* self,
                                      int tableIndex, int row, int column)
{
    const XTDTableCell* cell =
        XTextDocument_tableCellAt(self, tableIndex, row, column);
    return cell ? xtd_cellColSpanOf(cell) : 0;
}

bool XTextDocument_tableCellContinued(const XTextDocument* self,
                                      int tableIndex, int row, int column)
{
    const XTDTable* t = XTextDocument_tableAt_const(self, tableIndex);
    if (!t || row < 0 || row >= t->rows || column < 0 ||
        column >= t->columns)
        return false;
    return t->cells[row * t->columns + column].continued != 0;
}

bool XTextDocument_insertTableRows(XTextDocument* self, int tableIndex, int pos,
                                   int num)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    XTDTableCell* cells;
    int cols;
    int oldCells;
    int count;
    int at;
    int i;
    int r;
    int c;
    int changeFrom;
    /* [B11] 跨度扩展（Qt insertRows qtexttable.cpp:656-677：插入点被主格
     * 跨度覆盖 ⇒ 主格 rowSpan += num 且该列不插新格；探针 P3a：插入行
     * 全在跨度内 ⇒ 不插块、blocks 不变）。 */
    unsigned char extCol[XTD_MAX_TABLE_ROWS];
    int extMasters[XTD_MAX_TABLE_ROWS];
    int nExtMasters = 0;
    int extended = 0;
    if (!t || num <= 0) return false;
    /* Qt insertRows：`if (pos > nRows || pos < 0) pos = nRows;`（负数按
     * 追加处理，qtexttable.cpp:648-651）。 */
    if (pos < 0 || pos > t->rows) pos = t->rows;
    cols = t->columns;
    if (t->rows + num > XTD_MAX_TABLE_ROWS) return false;
    XMemset(extCol, 0, sizeof(extCol));
    if (pos > 0 && pos < t->rows) {
        for (c = 0; c < cols; ++c) {
            int above = xtd_cellMasterIndex(t, pos - 1, c);
            int below = xtd_cellMasterIndex(t, pos, c);
            int seen;
            if (above < 0 || above != below) continue;
            extCol[c] = 1;
            extended++;
            /* 同一主格跨多列：rowSpan 只加一次 num（Qt lastCell 邻接
             * 去重同义；显式集合更稳）。**span 修改延后到快照之后**
             * （undo 快照必须拍到改前状态）。 */
            seen = 0;
            for (i = 0; i < nExtMasters; ++i)
                if (extMasters[i] == above) { seen = 1; break; }
            if (!seen) extMasters[nExtMasters++] = above;
        }
    }
    count = num * (cols - extended);
    oldCells = t->rows * cols;
    if (count == 0) {
        /* 全列扩展（插入点整行都在主格跨度内，探针 P3a）：不插块，但
         * **网格必须按新行数扩容**——新 num 行整行落在扩展后的跨度内
         * （continued、bi=-1）。[B11 复核修复] 原实现只 t->rows += num
         * 不重分配 cells ⇒ 紧随的 xtd_tableSyncBits 按新 rows 越界读
         * （读到栈外内存），越界值若落在合法区间还会把**无关块**写成
         * 表格镜像位（isTable/tableRow/tableCol）。 */
        XTDTableCell* nc;
        nc = (XTDTableCell*)XMalloc_System(
            sizeof(XTDTableCell) * (size_t)((t->rows + num) * cols));
        if (!nc) return false;
        XMemset(nc, 0, sizeof(XTDTableCell) *
                           (size_t)((t->rows + num) * cols));
        for (i = 0; i < (t->rows + num) * cols; ++i) nc[i].blockIndex = -1;
        for (r = 0; r < pos; ++r)
            XMemcpy(&nc[r * cols], &t->cells[r * cols],
                    sizeof(XTDTableCell) * (size_t)cols);
        for (r = 0; r < num; ++r) {
            for (c = 0; c < cols; ++c)
                nc[(pos + r) * cols + c].continued = 1;
        }
        for (r = pos; r < t->rows; ++r)
            XMemcpy(&nc[(r + num) * cols], &t->cells[r * cols],
                    sizeof(XTDTableCell) * (size_t)cols);
        /* 扩展主格的 span 写在**新网格**上（扩展主格必然起点行 < pos，
         * 该行在 nc 里位置不变）；快照稍后压，拍到的仍是旧网格旧跨度。 */
        for (i = 0; i < nExtMasters; ++i)
            nc[extMasters[i]].rowSpan =
                xtd_cellRowSpanOf(&nc[extMasters[i]]) + num;
        xtd_editBeforeChange(self);
        XFree_System(t->cells);
        t->cells = nc;
        t->rows += num;
        xtd_tableSyncBits(self, t);
        xtd_editAfterChange(self, 0, 0, 0, (int)XTDUndoOp_KeepCursor,
                            (int)XTDUndoOp_KeepCursor);
        xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
        return true;
    }
    if (count > XTD_MAX_BLOCKS) return false;
    if (self->m_blockCount + count > XTD_MAX_BLOCKS) return false;
    /* 插入锚点 = pos 行首个**非扩展**列的格块（扩展列在 pos 行是
     * continued、无块；Qt 只为非扩展列插格，qtexttable.cpp:686-689）。 */
    if (pos < t->rows) {
        at = -1;
        for (c = 0; c < cols; ++c) {
            if (extCol[c]) continue;
            at = t->cells[pos * cols + c].blockIndex;
            if (at >= 0) break;
            at = -1;
        }
        /* pos 行全部非扩展列都是空槽：结构不完整，安全拒绝。 */
        if (at < 0) return false;
    } else {
        /* 追加行（pos == rows）：锚点 = 表内**最后一个活块**之后。
         * [B11 复核修复] 原实现直取 cells[oldCells-1].blockIndex，末格是
         * continued（bi=-1）时整操作被误拒；Qt 追加走 fragment_end
         * （qtexttable.cpp:662 一带），与列方向 xtd_tableRowAnchor 的表尾
         * 兜底同口径。 */
        int last = -1;
        for (i = oldCells - 1; i >= 0; --i) {
            if (t->cells[i].blockIndex >= 0) {
                last = t->cells[i].blockIndex;
                break;
            }
        }
        if (last < 0) return false; /* 结构不完整（全空槽）：安全拒绝 */
        at = last + 1;
    }
    if (at < 0) return false; /* 结构不完整（空槽）：安全拒绝 */
    cells = (XTDTableCell*)XMalloc_System(
        sizeof(XTDTableCell) * (size_t)(oldCells + count));
    if (!cells) return false;
    /* [B9 /RTC1] 整块清零（fmt 字段不得留栈垃圾）。 */
    XMemset(cells, 0, sizeof(XTDTableCell) * (size_t)(oldCells + count));
    for (i = 0; i < oldCells + count; ++i) cells[i].blockIndex = -1;
    xtd_ensureCapacity(self, self->m_blockCount + count);
    if (self->m_blockCount + count > self->m_capacity) {
        XFree_System(cells);
        return false;
    }
    changeFrom = xtd_blockTextStart(self, at);
    xtd_editBeforeChange(self);
    /* 主格 rowSpan += num（快照之后改；同一主格跨多列只加一次）。 */
    for (i = 0; i < nExtMasters; ++i)
        t->cells[extMasters[i]].rowSpan =
            xtd_cellRowSpanOf(&t->cells[extMasters[i]]) + num;
    if (!xtd_blocksInsertEmpty(self, at, count)) {
        if (self->m_editBlockDepth == 0 && self->m_undoTop > 0)
            xtd_dropTopSnapshot(self);
        XFree_System(cells);
        return false;
    }
    /* 行重排：前 pos 行原样；新 num 行占 at..at+count-1；旧 [pos, rows) 后移。 */
    for (r = 0; r < pos; ++r)
        XMemcpy(&cells[r * cols], &t->cells[r * cols],
                sizeof(XTDTableCell) * (size_t)cols);
    {
        int nextBi = at;
        for (r = 0; r < num; ++r) {
            int c;
            for (c = 0; c < cols; ++c) {
                XTDTableCell* cell = &cells[(pos + r) * cols + c];
                if (extCol[c]) {
                    cell->continued = 1; /* span 覆盖插入点：无块。 */
                } else {
                    cell->blockIndex = nextBi++;
                }
            }
        }
    }
    for (r = pos; r < t->rows; ++r)
        XMemcpy(&cells[(r + num) * cols], &t->cells[r * cols],
                sizeof(XTDTableCell) * (size_t)cols);
    XFree_System(t->cells);
    t->cells = cells;
    t->rows += num;
    xtd_tableSyncBits(self, t);
    xtd_editAfterChange(self, changeFrom, 0, count, (int)XTDUndoOp_MoveCursor,
                        (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    return true;
}

bool XTextDocument_insertTableColumns(XTextDocument* self, int tableIndex,
                                      int pos, int num)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    XTDTableCell* cells;
    int* ats;
    int cols;
    int newCols;
    int count;
    int r;
    int c;
    int k;
    int changeFrom;
    /* [B11] 跨度扩展（Qt insertColumns qtexttable.cpp:748-786：插入列被
     * 主格横向跨度覆盖 ⇒ 主格 columnSpan += num 且该行不插新格；探针
     * P4a：扩展行新列位 continued、blocks 不变）。 */
    unsigned char extRow[XTD_MAX_TABLE_ROWS];
    int extMasters[XTD_MAX_TABLE_ROWS];
    int nExtMasters = 0;
    int extendedRows = 0;
    if (!t || num <= 0) return false;
    /* Qt insertColumns：负数 pos 视为追加（qtexttable.cpp:714-717）。 */
    if (pos < 0 || pos > t->columns) pos = t->columns;
    cols = t->columns;
    if (cols + num > XTD_MAX_TABLE_ROWS) return false;
    XMemset(extRow, 0, sizeof(extRow));
    if (pos > 0 && pos < cols) {
        for (r = 0; r < t->rows; ++r) {
            int left = xtd_cellMasterIndex(t, r, pos - 1);
            int right = xtd_cellMasterIndex(t, r, pos);
            int seen;
            if (left < 0 || left != right) continue;
            extRow[r] = 1;
            extendedRows++;
            /* 同一主格跨多行（rowSpan>1）：columnSpan 只加一次 num。
             * **span 修改延后到快照之后**（undo 快照拍改前状态）。 */
            seen = 0;
            for (k = 0; k < nExtMasters; ++k)
                if (extMasters[k] == left) { seen = 1; break; }
            if (!seen) extMasters[nExtMasters++] = left;
        }
    }
    count = num * (t->rows - extendedRows);
    newCols = cols + num;
    if (count > XTD_MAX_BLOCKS) return false;
    if (self->m_blockCount + count > XTD_MAX_BLOCKS) return false;
    cells = (XTDTableCell*)XMalloc_System(
        sizeof(XTDTableCell) * (size_t)(t->rows * newCols));
    ats = (int*)XMalloc_System(sizeof(int) * (size_t)t->rows);
    if (!cells || !ats) {
        if (cells) XFree_System(cells);
        if (ats) XFree_System(ats);
        return false;
    }
    /* [B9 /RTC1] 整块清零（fmt 字段不得留栈垃圾）。 */
    XMemset(cells, 0, sizeof(XTDTableCell) * (size_t)(t->rows * newCols));
    for (r = 0; r < t->rows * newCols; ++r) cells[r].blockIndex = -1;
    /* 预检：**非扩展行**的插入锚点必须有效（扩展行不插块、无锚点）；
     * 锚点按块序找活块（(r,pos) 是纵跨 continued 时自动跨列/跨行）。 */
    for (r = 0; r < t->rows; ++r) {
        ats[r] = extRow[r] ? -1
                           : xtd_tableRowAnchor(t, r, pos < cols ? pos : cols);
        if (!extRow[r] && ats[r] < 0) {
            XFree_System(cells);
            XFree_System(ats);
            return false;
        }
    }
    if (count > 0) {
        xtd_ensureCapacity(self, self->m_blockCount + count);
        if (self->m_blockCount + count > self->m_capacity) {
            XFree_System(cells);
            XFree_System(ats);
            return false;
        }
    }
    changeFrom = 0;
    for (r = 0; r < t->rows; ++r) {
        if (!extRow[r] && ats[r] >= 0) {
            changeFrom = xtd_blockTextStart(self, ats[r]);
            break;
        }
    }
    xtd_editBeforeChange(self);
    /* 主格 columnSpan += num（快照之后改；同一主格跨多行只加一次）。 */
    for (k = 0; k < nExtMasters; ++k)
        t->cells[extMasters[k]].columnSpan =
            xtd_cellColSpanOf(&t->cells[extMasters[k]]) + num;
    /* 逐行插入：锚点按当前（已随前序插入重映射的）单元格下标重取；
     * 扩展行跳过（Qt extendedSpans 口径）。 */
    for (r = 0; r < t->rows; ++r) {
        int at;
        if (extRow[r]) { ats[r] = -1; continue; }
        at = xtd_tableRowAnchor(t, r, pos < cols ? pos : cols);
        if (at < 0 || !xtd_blocksInsertEmpty(self, at, num)) {
            if (self->m_editBlockDepth == 0 && self->m_undoTop > 0)
                xtd_dropTopSnapshot(self);
            XFree_System(cells);
            XFree_System(ats);
            return false;
        }
        ats[r] = at;
    }
    /* 列重排：旧列 < pos 原位、>= pos 右移 num；新列占 [pos, pos+num)：
     * 扩展行 continued（span 覆盖插入列）、非扩展行取新块。 */
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < cols; ++c) {
            int dst = (c < pos) ? c : c + num;
            cells[r * newCols + dst] = t->cells[r * cols + c];
        }
        if (extRow[r]) {
            for (k = 0; k < num; ++k)
                cells[r * newCols + pos + k].continued = 1;
        } else if (ats[r] >= 0) {
            for (k = 0; k < num; ++k)
                cells[r * newCols + pos + k].blockIndex = ats[r] + k;
        }
    }
    XFree_System(t->cells);
    t->cells = cells;
    t->columns = newCols;
    XFree_System(ats);
    xtd_tableSyncBits(self, t);
    xtd_editAfterChange(self, changeFrom, 0, count, (int)XTDUndoOp_MoveCursor,
                        (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    return true;
}

/**
 * @brief      删除 num 行（qtexttable.cpp:828 语义 + B11 跨度重映射）。
 * @details    [B11 跨度口径（几何自洽）] Qt removeRows 对交叠主格
 *             rowSpan -= 1（一次；qtexttable.cpp:856-868 touchedCells
 *             无条件去重），rows() 读数保持陈旧值（dirty 只增不减）；
 *             本层满格网格无陈旧态，取几何自洽口径：
 *             - 上方主格（起点 < pos，跨入删除区间）：rowSpan -= 交叠行数
 *               （覆盖区塌到 [mr, pos)）；
 *             - 区间内主格：幸存部分 [pos+num, mr+rs) ≥ 1 行 ⇒ 主格迁到
 *               (pos, mc) 且 rowSpan 收缩；被整格吞掉 ⇒ 块删除；
 *             - 区间内 span==1 的普通格照旧删块；continued 格无块自动
 *               跳过。
 *             探针取证：removeColumns 方向 Qt 与本口径一致（P8c 交叠 2 列
 *             span 3→1）；removeRows 方向 Qt 的 span-1 属 dirty 陈旧网格
 *             伪影（P8a 强制重算后真实 rows 塌缩），本层行满占无空行。
 */
bool XTextDocument_removeTableRows(XTextDocument* self, int tableIndex, int pos,
                                   int num)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    XTDTableCell* cells;
    int* blocks;
    int cols;
    int count;
    int nb = 0;
    int nKeep;
    int i;
    int r;
    int c;
    int removedChars = 0;
    int changeFrom = 0;
    /* 区间内幸存主格（mr ≥ pos 且 mr+rs > pos+num）：新位置 (pos, mc)。 */
    struct XTDRowSurvivor
    {
        int col;
        int newRowSpan;
        int colSpan; /**< [B11 复核修复] 正交跨度原样保留（删行不动列）。 */
        int blockIndex;
        XTDCharFormat fmt;
    } survivors[XTD_MAX_BLOCKS];
    int nSurv = 0;
    int seen[XTD_MAX_BLOCKS];
    int nSeen = 0;
    int shrinkIdx[XTD_MAX_BLOCKS];
    int shrinkSpan[XTD_MAX_BLOCKS];
    int nShrink = 0;
    if (!t || num <= 0) return false;
    /* Qt removeRows：`if (num <= 0 || pos < 0) return;`（负数 pos 是
     * no-op，不钳位，qtexttable.cpp:832-835）。 */
    if (pos < 0) return false;
    if (pos >= t->rows) return false;
    if (num > t->rows - pos) num = t->rows - pos;
    if (pos == 0 && num == t->rows)
        return XTextDocument_removeTable(self, tableIndex);
    cols = t->columns;
    count = num * cols;
    /* ① 交叠主格处理（seen 去重，对标 Qt touchedCells 但按几何收缩）。
     * **上方主格的 span 收缩延后到快照之后**（undo 快照拍改前状态）；
     * 幸存主格的备份是纯读，可在此收集。 */
    for (r = pos; r < pos + num; ++r) {
        for (c = 0; c < cols; ++c) {
            int mi = xtd_cellMasterIndex(t, r, c);
            int mr;
            int mc;
            int rs;
            int ov;
            int seenIt;
            if (mi < 0) continue;
            seenIt = 0;
            for (i = 0; i < nSeen; ++i)
                if (seen[i] == mi) { seenIt = 1; break; }
            if (seenIt) continue;
            seen[nSeen++] = mi;
            mr = mi / cols;
            mc = mi % cols;
            rs = xtd_cellRowSpanOf(&t->cells[mi]);
            ov = ((pos + num < mr + rs) ? (pos + num) : (mr + rs)) -
                 (pos < mr ? mr : pos);
            if (mr < pos) {
                /* 上方主格：覆盖区塌到 [mr, pos)（span 写延后）。 */
                shrinkIdx[nShrink++] = mi;
                shrinkSpan[nShrink - 1] = rs - ov;
            } else {
                int keep = mr + rs - (pos + num);
                if (keep > 0) {
                    /* 幸存：迁到 (pos, mc)，span 收缩为幸存行数。 */
                    survivors[nSurv].col = mc;
                    survivors[nSurv].newRowSpan = keep;
                    survivors[nSurv].colSpan = t->cells[mi].columnSpan;
                    survivors[nSurv].blockIndex = t->cells[mi].blockIndex;
                    XMemset(&survivors[nSurv].fmt, 0,
                            sizeof(XTDCharFormat));
                    xtd_cellFmtAssign(&survivors[nSurv].fmt,
                                      &t->cells[mi].fmt);
                    nSurv++;
                }
                /* keep ≤ 0：整格被吞 ⇒ 块在删块清单中删。 */
            }
        }
    }
    /* ② 删块清单：区间活块（升序），排除幸存主格块。新网格预分配前置
     * （失败不改文档；杜绝「块已删、网格未换」半态——与
     * removeTableColumns 同口径）。 */
    blocks = (int*)XMalloc_System(sizeof(int) * (size_t)count);
    if (!blocks) return false;
    nb = xtd_tableCollectLiveBlocks(t, pos, pos + num, 0, cols, blocks, count);
    nKeep = 0;
    for (i = 0; i < nb; ++i) {
        int isSurv = 0;
        int k;
        for (k = 0; k < nSurv; ++k)
            if (survivors[k].blockIndex == blocks[i]) { isSurv = 1; break; }
        if (!isSurv) blocks[nKeep++] = blocks[i];
    }
    if (nKeep > 0) changeFrom = xtd_blockTextStart(self, blocks[0]);
    cells = (XTDTableCell*)XMalloc_System(
        sizeof(XTDTableCell) * (size_t)((t->rows - num) * cols));
    if (!cells) {
        XFree_System(blocks);
        return false;
    }
    xtd_editBeforeChange(self);
    /* 上方主格 span 收缩（快照之后改）。 */
    for (i = 0; i < nShrink; ++i)
        t->cells[shrinkIdx[i]].rowSpan = shrinkSpan[i];
    for (i = nKeep - 1; i >= 0; --i)
        removedChars += xtd_blocksRemoveRange(self, blocks[i], 1);
    XFree_System(blocks);
    /* ③ 网格重排：区间上方/下方行 memcpy（continued 条目跟位置走）；
     * 幸存主格写入 (pos, mc)。 */
    XMemset(cells, 0, sizeof(XTDTableCell) * (size_t)((t->rows - num) * cols));
    for (r = 0; r < (t->rows - num) * cols; ++r) cells[r].blockIndex = -1;
    for (r = 0; r < pos; ++r)
        XMemcpy(&cells[r * cols], &t->cells[r * cols],
                sizeof(XTDTableCell) * (size_t)cols);
    for (r = pos + num; r < t->rows; ++r)
        XMemcpy(&cells[(r - num) * cols], &t->cells[r * cols],
                sizeof(XTDTableCell) * (size_t)cols);
    for (i = 0; i < nSurv; ++i) {
        XTDTableCell* cell = &cells[pos * cols + survivors[i].col];
        XMemset(cell, 0, sizeof(*cell));
        cell->blockIndex = survivors[i].blockIndex;
        xtd_cellFmtAssign(&cell->fmt, &survivors[i].fmt);
        cell->rowSpan = survivors[i].newRowSpan;
        /* [B11 复核修复] 正交跨度原样保留——只写 rowSpan 会让
         * columnSpan 归 0（按 1 读）⇒ 原横向覆盖区变成无主格认领的
         * 孤儿 continued（渲染跳过 ⇒ 缺格）。 */
        cell->columnSpan = survivors[i].colSpan;
    }
    XFree_System(t->cells);
    t->cells = cells;
    t->rows -= num;
    xtd_tableSyncBits(self, t);
    xtd_editAfterChange(self, changeFrom, removedChars, 0,
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    xtd_clampActiveCursor(self);
    return true;
}

/**
 * @brief      删除 num 列（qtexttable.cpp:890 语义 + B11 跨度重映射）。
 * @details    [B11] 列方向 Qt 与本层几何口径**一致**：removeColumns 按
 *             `if (touched && span<=1) continue` 只去重 span==1 格
 *             （qtexttable.cpp:925），span>1 主格每出现一次 -1 ⇒
 *             span -= 交叠列数（探针 P8c 实测 3→1）。实现同
 *             removeTableRows 的几何自洽口径（行↔列对称）。
 */
bool XTextDocument_removeTableColumns(XTextDocument* self, int tableIndex,
                                      int pos, int num)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    XTDTableCell* cells;
    int* blocks;
    int cols;
    int newCols;
    int r;
    int c;
    int nb = 0;
    int nKeep;
    int i;
    int removedChars = 0;
    int changeFrom = 0;
    struct XTDColSurvivor
    {
        int row;
        int newColSpan;
        int rowSpan; /**< [B11 复核修复] 正交跨度原样保留（删列不动行）。 */
        int blockIndex;
        XTDCharFormat fmt;
    } survivors[XTD_MAX_BLOCKS];
    int nSurv = 0;
    int seen[XTD_MAX_BLOCKS];
    int nSeen = 0;
    int shrinkIdx[XTD_MAX_BLOCKS];
    int shrinkSpan[XTD_MAX_BLOCKS];
    int nShrink = 0;
    if (!t || num <= 0) return false;
    /* Qt removeColumns：`if (num <= 0 || pos < 0) return;`（同上）。 */
    if (pos < 0) return false;
    if (pos >= t->columns) return false;
    if (num > t->columns - pos) num = t->columns - pos;
    if (pos == 0 && num == t->columns)
        return XTextDocument_removeTable(self, tableIndex);
    cols = t->columns;
    newCols = cols - num;
    /* ① 交叠主格处理（span -= 交叠列数；区间内主格幸存则迁 (r, pos)）。 */
    for (r = 0; r < t->rows; ++r) {
        for (c = pos; c < pos + num; ++c) {
            int mi = xtd_cellMasterIndex(t, r, c);
            int mc;
            int cs;
            int ov;
            int seenIt;
            int k;
            if (mi < 0) continue;
            seenIt = 0;
            for (k = 0; k < nSeen; ++k)
                if (seen[k] == mi) { seenIt = 1; break; }
            if (seenIt) continue;
            seen[nSeen++] = mi;
            mc = mi % cols;
            cs = xtd_cellColSpanOf(&t->cells[mi]);
            ov = ((pos + num < mc + cs) ? (pos + num) : (mc + cs)) -
                 (pos < mc ? mc : pos);
            if (mc < pos) {
                /* 左侧主格：span 写延后到快照之后。 */
                shrinkIdx[nShrink] = mi;
                shrinkSpan[nShrink++] = cs - ov;
            } else {
                int keep = mc + cs - (pos + num);
                if (keep > 0) {
                    survivors[nSurv].row = r;
                    survivors[nSurv].newColSpan = keep;
                    survivors[nSurv].rowSpan = t->cells[mi].rowSpan;
                    survivors[nSurv].blockIndex = t->cells[mi].blockIndex;
                    XMemset(&survivors[nSurv].fmt, 0,
                            sizeof(XTDCharFormat));
                    xtd_cellFmtAssign(&survivors[nSurv].fmt,
                                      &t->cells[mi].fmt);
                    nSurv++;
                }
            }
        }
    }
    /* ② 删块清单：被删列的活块（复习 ②：空槽使活块数 < rows*num），
     * 排除幸存主格块。 */
    blocks = (int*)XMalloc_System(sizeof(int) * (size_t)(t->rows * num));
    if (!blocks) return false;
    nb = xtd_tableCollectLiveBlocks(t, 0, t->rows, pos, pos + num, blocks,
                                    t->rows * num);
    nKeep = 0;
    for (i = 0; i < nb; ++i) {
        int isSurv = 0;
        int k;
        for (k = 0; k < nSurv; ++k)
            if (survivors[k].blockIndex == blocks[i]) { isSurv = 1; break; }
        if (!isSurv) blocks[nKeep++] = blocks[i];
    }
    if (nKeep > 0) changeFrom = xtd_blockTextStart(self, blocks[0]);
    /* ③ 网格预分配前置（失败不改文档；与 removeTableRows 同口径）。 */
    cells = (XTDTableCell*)XMalloc_System(
        sizeof(XTDTableCell) * (size_t)(t->rows * newCols));
    if (!cells) {
        XFree_System(blocks);
        return false;
    }
    xtd_editBeforeChange(self);
    /* 左侧主格 columnSpan 收缩（快照之后改）。 */
    for (i = 0; i < nShrink; ++i)
        t->cells[shrinkIdx[i]].columnSpan = shrinkSpan[i];
    /* 从高到低逐块删（低下标不受扰动；每步内部同步重映射）。 */
    for (i = nKeep - 1; i >= 0; --i)
        removedChars += xtd_blocksRemoveRange(self, blocks[i], 1);
    XFree_System(blocks);
    /* ③ 列重排：逐行搬幸存列到新网格；幸存主格写入 (row, pos)。 */
    /* [B9 /RTC1] 整块清零（fmt 字段不得留栈垃圾）。 */
    XMemset(cells, 0, sizeof(XTDTableCell) * (size_t)(t->rows * newCols));
    for (r = 0; r < t->rows * newCols; ++r) cells[r].blockIndex = -1;
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < newCols; ++c) {
            int src = (c < pos) ? c : c + num;
            cells[r * newCols + c] = t->cells[r * cols + src];
        }
    }
    for (i = 0; i < nSurv; ++i) {
        XTDTableCell* cell =
            &cells[survivors[i].row * newCols + pos];
        XMemset(cell, 0, sizeof(*cell));
        cell->blockIndex = survivors[i].blockIndex;
        xtd_cellFmtAssign(&cell->fmt, &survivors[i].fmt);
        cell->columnSpan = survivors[i].newColSpan;
        /* [B11 复核修复] 正交跨度原样保留（同上：只写 columnSpan 会让
         * 原纵向覆盖区成孤儿 continued）。 */
        cell->rowSpan = survivors[i].rowSpan;
    }
    XFree_System(t->cells);
    t->cells = cells;
    t->columns = newCols;
    xtd_tableSyncBits(self, t);
    xtd_editAfterChange(self, changeFrom, removedChars, 0,
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    xtd_clampActiveCursor(self);
    return true;
}

bool XTextDocument_removeTable(XTextDocument* self, int tableIndex)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    int first;
    int last;
    int c;
    int n;
    int removedChars;
    int changeFrom;
    bool mergeTail;
    if (!t) return false;
    n = t->rows * t->columns;
    first = -1;
    last = -1;
    for (c = 0; c < n; ++c) {
        int bi = t->cells[c].blockIndex;
        if (bi < 0) continue;
        if (first < 0 || bi < first) first = bi;
        if (last < 0 || bi > last) last = bi;
    }
    if (first < 0) {
        /* 没有承载块（格全空槽）：只删容器条目。 */
        xtd_editBeforeChange(self);
        xtd_tableRemoveEntry(self, tableIndex);
        xtd_changed(self);
        return true;
    }
    if (last >= self->m_blockCount) last = self->m_blockCount - 1;
    /* 可合并尾块：表前块与表后块都存在且都不是单元格（相邻表格/外部
     * 构造的残缺布局不合并——保持数据不串表）。 */
    mergeTail = (first > 0 && last + 1 < self->m_blockCount &&
                 !self->m_blocks[first - 1].isTable &&
                 !self->m_blocks[last + 1].isTable);
    changeFrom = mergeTail ? xtd_blockTextStart(self, first - 1)
                           : xtd_blockTextStart(self, first);
    xtd_editBeforeChange(self);
    removedChars = xtd_blocksRemoveRange(self, first, last - first + 1);
    /* 整帧删除把表前后块合并（Qt 探针：空文档删表 ⇒ blocks=1；"hello"
     * 中部删表 ⇒ 单块 "hello"）：尾块片段并入前块，删尾块槽（少 1 个
     * 块分隔符）。 */
    if (mergeTail && first < self->m_blockCount && first > 0) {
        XTDBlock* dst = &self->m_blocks[first - 1];
        XTDBlock* src = &self->m_blocks[first];
        int k;
        int i;
        for (k = 0; k < src->fragmentCount; ++k) {
            if (dst->fragmentCount >= XTD_MAX_FRAGMENTS_PER_BLOCK) {
                XTDFragment* pf =
                    &dst->fragments[XTD_MAX_FRAGMENTS_PER_BLOCK - 1];
                const char* txt = xtd_fragText(&src->fragments[k]);
                if (!pf->text) pf->text = XString_create();
                if (pf->text)
                    XString_append_with_length_utf8(pf->text, txt,
                                                    XStrlen(txt));
                xtd_fragClear(&src->fragments[k]);
                XMemset(&src->fragments[k], 0, sizeof(XTDFragment));
            } else {
                dst->fragments[dst->fragmentCount] = src->fragments[k];
                XMemset(&src->fragments[k], 0, sizeof(XTDFragment));
                dst->fragmentCount = (uint8_t)(dst->fragmentCount + 1);
            }
        }
        src->fragmentCount = 0;
        if (src->blockFormat) {
            XClassDelete(src->blockFormat);
            src->blockFormat = NULL;
        }
        for (i = first + 1; i < self->m_blockCount; ++i)
            self->m_blocks[i - 1] = self->m_blocks[i];
        XMemset(&self->m_blocks[self->m_blockCount - 1], 0,
                sizeof(XTDBlock));
        self->m_blockCount--;
        if (self->m_blockCount < 1) self->m_blockCount = 1;
        xtd_tablesRemapRemove(self, first, 1);
        xtd_blockCoalesce(self, first - 1);
        removedChars += 1;
    }
    xtd_tableRemoveEntry(self, tableIndex);
    xtd_editAfterChange(self, changeFrom, removedChars, 0,
                        (int)XTDUndoOp_KeepCursor, (int)XTDUndoOp_KeepCursor);
    xtd_markTopSlotOwnStep(self); /* 〔AC29〕表格结构步不并相邻步。 */
    xtd_clampActiveCursor(self);
    return true;
}

bool XTextDocument_resizeTable(XTextDocument* self, int tableIndex, int rows,
                               int columns)
{
    XTDTable* t = XTextDocument_tableAt(self, tableIndex);
    int curCells;
    int targetCells;
    bool ok = true;
    if (!t || rows <= 0 || columns <= 0 ||
        rows > XTD_MAX_TABLE_ROWS || columns > XTD_MAX_TABLE_ROWS)
        return false;
    if (t->rows == rows && t->columns == columns) return true;
    curCells = t->rows * t->columns;
    targetCells = rows * columns;
    if (targetCells > XTD_MAX_BLOCKS) return false;
    /* 先整单预检块预算（复习 ⑥：旧实现忽略两步返回值、末尾恒 true ⇒
     * 「部分成功报成功」）：新增格数 = target-cur，块数不足则整操作拒绝，
     * 文档不变。 */
    if (targetCells > curCells) {
        int add = targetCells - curCells;
        xtd_ensureCapacity(self, self->m_blockCount + add);
        if (self->m_blockCount + add > XTD_MAX_BLOCKS ||
            self->m_blockCount + add > self->m_capacity)
            return false;
    }
    /* Qt resize 顺序：先列后行（qtexttable.cpp:617-631）；整体一个编辑块
     * ⇒ 一次撤销。 */
    XTextDocument_beginEditBlock(self);
    if (t->columns < columns) {
        if (!XTextDocument_insertTableColumns(self, tableIndex, t->columns,
                                              columns - t->columns))
            ok = false;
    } else if (t->columns > columns) {
        if (!XTextDocument_removeTableColumns(self, tableIndex, columns,
                                              t->columns - columns))
            ok = false;
    }
    t = XTextDocument_tableAt(self, tableIndex);
    if (t) {
        if (t->rows < rows) {
            if (!XTextDocument_insertTableRows(self, tableIndex, t->rows,
                                               rows - t->rows))
                ok = false;
        } else if (t->rows > rows) {
            if (!XTextDocument_removeTableRows(self, tableIndex, rows,
                                               t->rows - rows))
                ok = false;
        }
    } else {
        ok = false;
    }
    XTextDocument_endEditBlock(self);
    /* 结果以**目标尺寸达成**为准，不只看子步骤返回值（分配失败也可能
     * 令某步静默失效）。 */
    t = XTextDocument_tableAt(self, tableIndex);
    return ok && t && t->rows == rows && t->columns == columns;
}

/* ---- 块 → 表格注册入口（Markdown 导入与外部构造共用） ---- */

/**
 * @brief 单元格注册（Markdown 逐格落盘的历史入口，现为容器唯一写入口）。
 * @details 单源纪律：行列号的权威在容器；块位只是派生镜像。注册策略对齐
 *          Qt 导入的落盘顺序（行优先、块连续）：
 *          ① 块已在某表且行列同值 ⇒ 早退；异值 ⇒ 先从旧表摘除该格；
 *          ② 前一块是同表 (row, col-1) 且 col == 表列数 ⇒ 表增一列；
 *          ③ 前一块是上一行末格（col==0、row==前块行+1、前块列==列数-1）
 *             ⇒ 表增一行；
 *          ④ 否则新建表（rows=row+1, cols=col+1，其余格为空槽）。
 */
void XTextDocument_setBlockTableItem(XTextDocument* self, int blockIndex,
                                     int row, int col)
{
    XTDBlock* blk;
    int tIndex;
    int cRow;
    int cCol;
    bool attached = false;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    if (row < 0) row = 0;
    if (row > 255) row = 255;
    if (col < 0) col = 0;
    if (col > 255) col = 255;
    blk = &self->m_blocks[blockIndex];
    tIndex = xtd_tableFindCellBlock(self, blockIndex, NULL, &cRow, &cCol);
    if (tIndex >= 0 && cRow == row && cCol == col) return; /* 同值早退。 */
    xtd_editBeforeChange(self); /* 编辑块内只压一次栈（导入路径同源）。 */
    if (tIndex >= 0) {
        /* 行列改标：从旧表摘除该格（保持单源），再按新位置注册。 */
        self->m_tables[tIndex].cells[cRow * self->m_tables[tIndex].columns +
                                     cCol].blockIndex = -1;
        xtd_tableClearBlockBits(self, blockIndex);
        xtd_tablesPruneEmpty(self);
    }
    if (blockIndex > 0) {
        int pRow = -1;
        int pCol = -1;
        int pIndex = xtd_tableFindCellBlock(self, blockIndex - 1, NULL, &pRow,
                                            &pCol);
        if (pIndex >= 0) {
            XTDTable* pt = &self->m_tables[pIndex];
            if (row == pRow && col == pCol + 1) {
                /* 同行右邻：格位已在网格内且为空槽 ⇒ 直接落位（表体行
                 * 逐格补齐的常态）；正好在行尾之外 ⇒ 表增一列。 */
                if (col < pt->columns) {
                    if (pt->cells[row * pt->columns + col].blockIndex < 0) {
                        pt->cells[row * pt->columns + col].blockIndex =
                            blockIndex;
                        attached = true;
                    }
                } else if (col == pt->columns &&
                           xtd_tableResizeGrid(pt, pt->rows,
                                               pt->columns + 1)) {
                    pt->cells[row * pt->columns + col].blockIndex = blockIndex;
                    attached = true;
                }
            } else if (col == 0 && row == pRow + 1 &&
                       pCol == pt->columns - 1) {
                /* 下一行首格：行号在网格内且空槽 ⇒ 落位；正好是新行 ⇒
                 * 表增一行。 */
                if (row < pt->rows) {
                    if (pt->cells[row * pt->columns + col].blockIndex < 0) {
                        pt->cells[row * pt->columns + col].blockIndex =
                            blockIndex;
                        attached = true;
                    }
                } else if (row == pt->rows &&
                           xtd_tableResizeGrid(pt, pt->rows + 1,
                                               pt->columns)) {
                    pt->cells[row * pt->columns + col].blockIndex = blockIndex;
                    attached = true;
                }
            }
        }
    }
    if (!attached) {
        int newIndex = xtd_tableAdd(self, row + 1, col + 1, 0);
        if (newIndex < 0) {
            /* 分配失败：块位不写（文档结构没变），快照照常留存。 */
            xtd_changed(self);
            return;
        }
        {
            int i;
            int n = self->m_tables[newIndex].rows *
                    self->m_tables[newIndex].columns;
            for (i = 0; i < n; ++i)
                self->m_tables[newIndex].cells[i].blockIndex = -1;
        }
        self->m_tables[newIndex].cells[row * self->m_tables[newIndex].columns +
                                       col].blockIndex = blockIndex;
        xtd_tableSyncBits(self, &self->m_tables[newIndex]);
    } else {
        int idx = xtd_tableFindCellBlock(self, blockIndex, NULL, NULL, NULL);
        if (idx >= 0) xtd_tableSyncBits(self, &self->m_tables[idx]);
    }
    xtd_changed(self);
}

bool XTextDocument_blockIsTableItem(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return false;
    return self->m_blocks[blockIndex].isTable != 0;
}

int XTextDocument_blockTableRow(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return -1;
    if (!self->m_blocks[blockIndex].isTable) return -1;
    return (int)self->m_blocks[blockIndex].tableRow;
}

int XTextDocument_blockTableCol(const XTextDocument* self, int blockIndex)
{
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return -1;
    if (!self->m_blocks[blockIndex].isTable) return -1;
    return (int)self->m_blocks[blockIndex].tableCol;
}

void XTextDocument_setBlockBold(XTextDocument* self, int blockIndex, bool bold)
{
    XTDBlock* blk;
    int j;
    bool any = false;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return;
    blk = &self->m_blocks[blockIndex];
    for (j = 0; j < blk->fragmentCount; ++j) {
        if ((blk->fragments[j].fmt.bold != 0) != bold) { any = true; break; }
    }
    if (!any) return; /* 同值早退。 */
    xtd_editBeforeChange(self); /* 编辑块内只压一次栈。 */
    for (j = 0; j < blk->fragmentCount; ++j) {
        blk->fragments[j].fmt.bold = bold;
        blk->fragments[j].m_fmtPoolIndex = -1;
        xtd_fragPoolSync(self, blockIndex, j);
    }
    xtd_changed(self);
}

/* ==================== 片段格式 API ==================== */

void XTextDocument_setFragmentBold(XTextDocument* self, int bi, int fi, bool bold)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[bi].fragments[fi].fmt.bold = bold;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

void XTextDocument_setFragmentItalic(XTextDocument* self, int bi, int fi, bool italic)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[bi].fragments[fi].fmt.italic = italic;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

void XTextDocument_setFragmentUnderline(XTextDocument* self, int bi, int fi, bool underline)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[bi].fragments[fi].fmt.underline = underline;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

void XTextDocument_setFragmentStrikeOut(XTextDocument* self, int bi, int fi, bool strikeOut)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[bi].fragments[fi].fmt.strikeOut = strikeOut;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

void XTextDocument_setFragmentFgColor(XTextDocument* self, int bi, int fi, uint32_t color)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[bi].fragments[fi].fmt.fgColor = color;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

void XTextDocument_setFragmentBgColor(XTextDocument* self, int bi, int fi, uint32_t color)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[bi].fragments[fi].fmt.bgColor = color;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

void XTextDocument_setFragmentFontFamily(XTextDocument* self, int bi, int fi, const char* family)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    if (!family) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    if (!self->m_blocks[bi].fragments[fi].fmt.fontFamily)
        self->m_blocks[bi].fragments[fi].fmt.fontFamily = XString_create();
    if (self->m_blocks[bi].fragments[fi].fmt.fontFamily)
        XString_assign_utf8(self->m_blocks[bi].fragments[fi].fmt.fontFamily,
                            family);
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

void XTextDocument_setFragmentFontSize(XTextDocument* self, int bi, int fi, int size)
{
    if (!self || bi < 0 || bi >= self->m_blockCount) return;
    if (fi < 0 || fi >= self->m_blocks[bi].fragmentCount) return;
    xtd_saveSnapshot(self); /* 变更前快照入撤销栈。 */
    self->m_blocks[bi].fragments[fi].fmt.fontPointSize = size;
    xtd_fragPoolSync(self, bi, fi); /* 影子池登记 */
    xtd_changed(self);
}

/* ==================== 撤销/重做公共 API ==================== */

void XTextDocument_setCursorPosition(XTextDocument* self, int position)
{
    if (!self) return;
    if (position < 0) position = 0;
    if (self->m_cursorPosition == position) return;
    self->m_cursorPosition = position;
    xtd_emitVoid(self, (size_t)XTextDocument_cursorPositionChanged_signal);
}

int XTextDocument_cursorPosition(const XTextDocument* self)
{ return self ? self->m_cursorPosition : 0; }

/** @brief 词内字符判定（WholeWords 边界用）：ASCII 字母数字 +
 *         UTF-8 多字节序列（>=0x80 视为词内字符——CJK 词不误断）。 */
static bool xtd_findIsWordChar(char c)
{
    unsigned char u = (unsigned char)c;
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') ||
           (u >= 'a' && u <= 'z') || u >= 0x80;
}

/** @brief pos 处是否命中 needle（大小写与整词选项生效）。 */
static bool xtd_findMatchAt(const char* hay, int hayLen, int pos,
                            const char* needle, int needleLen, int flags)
{
    int i;
    if (pos < 0 || pos + needleLen > hayLen) return false;
    if (flags & (int)XTDFindFlag_CaseSensitively) {
        if (XStrncmp(hay + pos, needle, (size_t)needleLen) != 0) return false;
    } else {
        /* 默认大小写不敏感（Qt 同语义；ASCII 折叠，非 ASCII 原样）。 */
        for (i = 0; i < needleLen; ++i) {
            char a = hay[pos + i];
            char b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) return false;
        }
    }
    if (flags & (int)XTDFindFlag_WholeWords) {
        /* 词边界：两侧均不得为词内字符（对标 Qt isLetterOrNumber 子集）。 */
        if (pos > 0 && xtd_findIsWordChar(hay[pos - 1])) return false;
        if (pos + needleLen < hayLen &&
            xtd_findIsWordChar(hay[pos + needleLen])) return false;
    }
    return true;
}

int XTextDocument_find_ex(const XTextDocument* self, const char* text,
                          int from, int flags)
{
    /* 便利口径：返回匹配起点（= findCursor 的 anchor）。 */
    return XTextDocument_findCursor(self, text, from, flags).anchor;
}

XTDTextCursor XTextDocument_findCursor(const XTextDocument* self,
                                       const char* text, int from, int flags)
{
    XTDTextCursor cursor;
    char* plain;
    int len;
    int needleLen;
    int start = -1;
    cursor.position = -1;
    cursor.anchor = -1;
    cursor.hasSelection = false;
    if (!self || !text || !text[0]) return cursor;
    /* 字节位置空间与 characterCountBytes 同口径 ⇒ 用未归一的拼接文本
     * （公开 toPlainText 会把 NBSP 2 字节压成 1 字节，位置会错位）。
     * 图片不占字节（characterCountBytes 同口径；U+FFFC 只在公开导出里
     * 占位）。 */
    plain = xtd_exportJoinedText(self, "\n", 1, false);
    if (!plain) return cursor;
    len = (int)XStrlen(plain);
    needleLen = (int)XStrlen(text);
    if (from < 0) from = 0;
    if (from > len) from = len;
    if (flags & (int)XTDFindFlag_Backward) {
        /* Qt 口径（本机 Qt 6.8 探针）：取「起点严格小于 from 的最后一个
         * 匹配」。探针 aXbXc：from=3 -> 1..2、from=4 -> 3..4；
         * Hello World hello：from=12 -> 0..5、from=13 -> 12..17。 */
        int s;
        int last = -1;
        for (s = 0; s < from && s + needleLen <= len; ++s) {
            if (xtd_findMatchAt(plain, len, s, text, needleLen, flags))
                last = s;
        }
        start = last;
    } else {
        int s;
        for (s = from; s + needleLen <= len; ++s) {
            if (xtd_findMatchAt(plain, len, s, text, needleLen, flags)) {
                start = s;
                break;
            }
        }
    }
    XFree_System(plain);
    if (start >= 0) {
        cursor.position = start + needleLen; /* 对标 Qt：position 落在匹配末尾。 */
        cursor.anchor = start;               /* 选区锚点=匹配起点。 */
        cursor.hasSelection = true;
    }
    return cursor;
}

/* ==================== 正则查找（对标 QTextDocument::find 的
 *     QRegularExpression 重载，qtextdocument.cpp:1467-1610） ==================== */

#if XRegularExpression_ON
/** @brief 块文本堆拷贝（片段文本拼接；图片片段不占字节——与
 *         characterCountBytes 的字节位置空间同口径）。
 *  @return 堆 UTF-8（调用方 XFree_System）；块号越界/分配失败 NULL。 */
static char* xtd_findBlockTextDup(const XTextDocument* self, int blockIndex)
{
    const XTDBlock* blk;
    size_t total = 1;
    size_t o = 0;
    char* out;
    int j;
    if (!self || blockIndex < 0 || blockIndex >= self->m_blockCount) return NULL;
    blk = &self->m_blocks[blockIndex];
    for (j = 0; j < blk->fragmentCount; ++j)
        total += XStrlen(xtd_fragText(&blk->fragments[j]));
    out = (char*)XMalloc_System(total);
    if (!out) return NULL;
    for (j = 0; j < blk->fragmentCount; ++j) {
        const char* t = xtd_fragText(&blk->fragments[j]);
        size_t len = XStrlen(t);
        if (len > 0) {
            XMemcpy(out + o, t, len);
            o += len;
        }
    }
    out[o] = '\0';
    return out;
}

/** @brief 解一个 UTF-8 序列：返回该码点的 UTF-16 码元数（1 或 2），
 *         seqOut 输出字节长（非法/截断序列按 1 字节、1 码元推进）。
 *  @details 正则引擎的偏移按 UTF-16 code unit 计，而文档层位置是
 *           UTF-8 字节 ⇒ 只关心 4 字节序列（补充平面）对应 2 个码元，
 *           其余 1..3 字节 ⇒ 1 个码元；不需要完整码点值。 */
static int xtd_findUtf8SeqU16(const char* s, int remain, int* seqOut)
{
    unsigned char c0;
    int need = 1;
    if (!s || remain <= 0) {
        if (seqOut) *seqOut = 1;
        return 1;
    }
    c0 = (unsigned char)s[0];
    if ((c0 & 0xF8u) == 0xF0u) need = 4;
    else if ((c0 & 0xF0u) == 0xE0u) need = 3;
    else if ((c0 & 0xE0u) == 0xC0u) need = 2;
    if (need > remain) need = remain;
    if (seqOut) *seqOut = need;
    return (need == 4) ? 2 : 1;
}

/** @brief UTF-8 字节偏移 → UTF-16 码元偏移（正则引擎 %subject 偏移空间；
 *         BMP 1 码元、补充平面 2 码元，与 Qt QString 下标同单位）。 */
static int xtd_findByteToU16(const char* text, int total, int bytePos)
{
    int p = 0;
    int u = 0;
    if (!text || total <= 0) return 0;
    if (bytePos < 0) bytePos = 0;
    if (bytePos > total) bytePos = total;
    while (p < bytePos && p < total) {
        int seq = 1;
        u += xtd_findUtf8SeqU16(text + p, total - p, &seq);
        p += seq;
    }
    return u;
}

/** @brief UTF-16 码元偏移 → UTF-8 字节偏移（越界钳文本尾）。 */
static int xtd_findU16ToByte(const char* text, int total, int u16)
{
    int p = 0;
    int u = 0;
    if (!text || total <= 0) return 0;
    while (p < total && u < u16) {
        int seq = 1;
        u += xtd_findUtf8SeqU16(text + p, total - p, &seq);
        p += seq;
    }
    if (p > total) p = total;
    return p;
}
#endif /* XRegularExpression_ON */

/** @brief 在块文本内按正则找一次命中（块内 UTF-8 偏移空间）。
 * @details 对齐 Qt 6.8.3 `findInBlock`（qtextdocument.cpp:1468-1500）：
 *          正向 = `text.indexOf(expr, offset)`（起点 >= offset 的首个），
 *          反向 = `text.lastIndexOf(expr, offset)`（起点 <= offset 的最后
 *          一个——`QString::lastIndexOf(re, from)` 实现取 start < from+1；
 *          Qt 反向入口先 `--pos`，公共 API 上即「起点 < 原 from」）；
 *          WholeWords 按命中两侧字符判词边界，不满足则继续找下一个候选。
 * @param offset 正向起始偏移 / 反向「起点 <= offset」的界限（块内坐标）。
 * @return 命中 true，outStart/outLen 为块内 UTF-8 字节区间。 */
static bool xtd_findInBlockRegex(const char* text, int textLen,
                                 const void* rx, int offset, int flags,
                                 int* outStart, int* outLen)
{
#if XRegularExpression_ON
    const XRegularExpression* expr = (const XRegularExpression*)rx;
    bool backward = (flags & (int)XTDFindFlag_Backward) != 0;
    bool wholeWords = (flags & (int)XTDFindFlag_WholeWords) != 0;
    int found = -1;
    int foundLen = 0;
    int p = 0;
    if (outStart) *outStart = -1;
    if (outLen) *outLen = 0;
    if (!text || textLen < 0) textLen = 0;
    if (offset < 0) offset = 0;
    if (offset > textLen) offset = textLen;
    while (p <= textLen) {
        XRegularExpressionMatch* match;
        int64_t cs;
        int64_t cl;
        int ms;
        int ml;
        int next;
        match = XRegularExpression_match_utf8(
            expr, text, xtd_findByteToU16(text, textLen, p),
            XRegularExpression_NormalMatch, XRegularExpression_NoMatchOption);
        if (!match) break;
        if (!XRegularExpressionMatch_isValid(match) ||
            !XRegularExpressionMatch_hasMatch(match)) {
            XClassDelete((XClass*)match);
            break;
        }
        cs = XRegularExpressionMatch_capturedStart(match, 0);
        cl = XRegularExpressionMatch_capturedLength(match, 0);
        if (cs < 0) {
            cs = 0;
            cl = 0;
        }
        ms = xtd_findU16ToByte(text, textLen, (int)cs);
        ml = xtd_findU16ToByte(text, textLen, (int)(cs + cl)) - ms;
        XClassDelete((XClass*)match);
        {
            bool wordOk = true;
            if (wholeWords) {
                if (ms > 0 && xtd_findIsWordChar(text[ms - 1])) wordOk = false;
                if (ms + ml < textLen && xtd_findIsWordChar(text[ms + ml]))
                    wordOk = false;
            }
            if (wordOk) {
                if (backward) {
                    /* lastIndexOf 取「起点 <= offset 的最后一个」（Qt
                     * QRegularExpression 版实现：endpos=from+1、start<endpos）。 */
                    if (ms > offset) break;
                    found = ms;
                    foundLen = ml;
                } else if (ms >= offset) {
                    found = ms;
                    foundLen = ml;
                    break;
                }
            }
        }
        /* 前进到下一候选；空匹配推进一个码点，避免死循环。 */
        next = ms + ml;
        if (next <= ms) {
            int seq = 1;
            if (ms < textLen)
                (void)xtd_findUtf8SeqU16(text + ms, textLen - ms, &seq);
            next = ms + (seq > 0 ? seq : 1);
        }
        if (next <= p) next = p + 1;
        p = next;
    }
    if (found < 0) return false;
    if (outStart) *outStart = found;
    if (outLen) *outLen = foundLen;
    return true;
#else
    (void)text;
    (void)textLen;
    (void)rx;
    (void)offset;
    (void)flags;
    if (outStart) *outStart = -1;
    if (outLen) *outLen = 0;
    return false;
#endif
}

XTDTextCursor XTextDocument_findCursorRegex(const XTextDocument* self,
                                            const char* pattern, int from,
                                            int flags)
{
    XTDTextCursor cursor;
    int total;
    cursor.position = -1;
    cursor.anchor = -1;
    cursor.hasSelection = false;
    if (!self || !pattern || !pattern[0]) return cursor;
#if XRegularExpression_ON
    {
        XRegularExpression* rx;
        bool backward = (flags & (int)XTDFindFlag_Backward) != 0;
        bool caseSensitive =
            (flags & (int)XTDFindFlag_CaseSensitively) != 0;
        int bi = 0;
        int off = 0;
        int b;
        total = XTextDocument_characterCountBytes(self) - 1;
        if (total < 0) total = 0;
        if (from < 0) from = 0;
        if (from > total) from = total;
        /* 大小写口径逐字对齐 Qt（qtextdocument.cpp:1542-1546）：flags
         * 覆盖 pattern 自带选项（未置 FindCaseSensitively ⇒ 并上
         * CaseInsensitiveOption；置位 ⇒ 剥掉该选项）。 */
        rx = XRegularExpression_create_utf8(
            pattern, caseSensitive ? XRegularExpression_NoPatternOption
                                   : XRegularExpression_CaseInsensitiveOption);
        if (!rx || !XRegularExpression_isValid(rx)) {
            if (rx) XClassDelete((XClass*)rx);
            return cursor;
        }
        if (backward) {
            /* Qt：`--pos; if (pos < 0) return null;`（qtextdocument.cpp:
             * 1532-1536）。 */
            int pos = from - 1;
            if (pos >= 0) {
                xtd_posLocate(self, pos, &bi, &off);
                /* Qt 首块 offset = pos - block.position()；后续块
                 * blockOffset = block.length() - 1（= 块文本长）。 */
                for (b = bi; b >= 0; --b) {
                    char* text = xtd_findBlockTextDup(self, b);
                    int textLen;
                    int limit;
                    int ms = -1;
                    int ml = 0;
                    if (!text) break;
                    textLen = (int)XStrlen(text);
                    limit = (b == bi) ? off : textLen;
                    if (xtd_findInBlockRegex(text, textLen, rx, limit, flags,
                                             &ms, &ml)) {
                        int start =
                            xtd_blockTextStart(self, b) + ms;
                        XFree_System(text);
                        cursor.anchor = start;
                        cursor.position = start + ml;
                        cursor.hasSelection = true;
                        XClassDelete((XClass*)rx);
                        return cursor;
                    }
                    XFree_System(text);
                }
            }
        } else {
            xtd_posLocate(self, from, &bi, &off);
            for (b = bi; b < self->m_blockCount; ++b) {
                char* text = xtd_findBlockTextDup(self, b);
                int textLen;
                int limit;
                int ms = -1;
                int ml = 0;
                if (!text) break;
                textLen = (int)XStrlen(text);
                limit = (b == bi) ? off : 0;
                if (xtd_findInBlockRegex(text, textLen, rx, limit, flags,
                                         &ms, &ml)) {
                    int start = xtd_blockTextStart(self, b) + ms;
                    XFree_System(text);
                    cursor.anchor = start;
                    cursor.position = start + ml;
                    cursor.hasSelection = true;
                    XClassDelete((XClass*)rx);
                    return cursor;
                }
                XFree_System(text);
            }
        }
        XClassDelete((XClass*)rx);
    }
#endif /* XRegularExpression_ON */
    return cursor;
}

int XTextDocument_findRegex(const XTextDocument* self, const char* pattern,
                            int from, int flags)
{
    /* 便利口径：返回匹配起点（= findCursorRegex 的 anchor）。 */
    return XTextDocument_findCursorRegex(self, pattern, from, flags).anchor;
}

/** @brief 光标重载的起始位置（字符串版与正则版共用同一算式）。
 *  @details 对标 Qt 两个 cursor 重载的同一段
 *           （`find(const QString&, const QTextCursor&, FindFlags)` 的
 *           from 段与 `find(const QRegularExpression&, const QTextCursor&,
 *           FindFlags)`，qtextdocument.cpp:1454-1465 / :1586-1596）：
 *           `pos = cursor.isNull() ? 0
 *                : (FindBackward ? cursor.selectionStart()
 *                                : cursor.selectionEnd())`
 *           ——选区起止即 position/anchor 的较小/较大者（无选区时两者同值；
 *           本库没有「仅有选区才生效」的附加条件，与 Qt 相同：无选区的
 *           QTextCursor 也是 selectionStart()==selectionEnd()==position）。
 *           游标结构里负值（未命中游标 -1/-1）按 0 处理，不产生负起点。
 *  @param cursor 起点游标（借用；NULL = Qt 的 null QTextCursor ⇒ from=0）。
 *  @param flags XTDFindFlag 位组合（只看 Backward）。
 *  @return 起始字符位置（≥0）。 */
static int xtd_findStartFromCursor(const XTDTextCursor* cursor, int flags)
{
    int pos = 0;
    if (cursor) {
        int a = cursor->anchor;
        int p = cursor->position;
        if (a < 0) a = p;
        if (p < 0) p = a;
        if (a < 0) a = 0;
        if (p < 0) p = 0;
        if (flags & (int)XTDFindFlag_Backward)
            pos = (a < p) ? a : p;
        else
            pos = (a > p) ? a : p;
    }
    return pos;
}

XTDTextCursor XTextDocument_findFromCursor(const XTextDocument* self,
                                           const char* text,
                                           const XTDTextCursor* cursor,
                                           int flags)
{
    /* 对标 Qt `find(subString, const QTextCursor &cursor, FindFlags)`
     * （qtextdocument.cpp:1454-1465）：`from = FindBackward ?
     * cursor.selectionStart() : cursor.selectionEnd()`。 */
    int pos = xtd_findStartFromCursor(cursor, flags);
    return XTextDocument_findCursor(self, text, pos, flags);
}

XTDTextCursor XTextDocument_findRegexFromCursor(const XTextDocument* self,
                                                const char* pattern,
                                                const XTDTextCursor* cursor,
                                                int flags)
{
    /* 对标 Qt `find(const QRegularExpression&, const QTextCursor&, FindFlags)`
     * （qtextdocument.cpp:1586-1596）：`pos = cursor.isNull() ? 0 :
     * (FindBackward ? cursor.selectionStart() : cursor.selectionEnd())`，
     * 随后**直接委托** `find(expr, pos, options)`——即整篇从 pos 起找
     * 「下一处」（光标重载自身不做任何别的特判：不跳过块、不改 flags）。
     * 本层委托正则版 findCursorRegex（同一 from/flags 语义）。
     * 因此「光标选中的是第一处、再按一次找第二处」的口径与 Qt 一致：
     * 调用方把上次返回的游标（position=命中末尾）再传回来即可。 */
    int pos = xtd_findStartFromCursor(cursor, flags);
    return XTextDocument_findCursorRegex(self, pattern, pos, flags);
}

int XTextDocument_find(const XTextDocument* self, const char* text)
{
    return XTextDocument_find_ex(self, text, 0, 0);
}

XChar XTextDocument_characterAt(const XTextDocument* self, int position)
{
    int i;
    int j;
    int pos = 0; /* 已消费的 UTF-16 码元数（= characterCount 的同一空间）。 */
    if (!self || position < 0) return 0;
    /* 对标 QTextDocument::characterAt（qtextdocument.cpp:939-947）：
     *   `if (pos < 0 || pos >= d->length()) return QChar();
     *    fragIt = d->find(pos); return d->text.at(frag->stringPosition +
     *                                            offsetInFragment);`
     * ——返回 **QChar（UTF-16 码元）**，位置空间就是 d->length()
     * （= XTextDocument_characterCount 的同一空间）：
     *  - 文本按 UTF-16 码元计（XString 内码即 XChar/uint16_t，代理对 2）；
     *  - 每块末尾 1 个块分隔符 U+2029（含末块；QTextBlock::length() 的 +1）；
     *  - 图片片段 1 位 U+FFFC（QChar::ObjectReplacementCharacter）。
     * 逐片段线性推进（不拼临时串：UTF-8 拼接是字节空间，多字节会被切成
     * 首字节——改前即此处偏差）。越界返回 0（QChar()）。*/
    for (i = 0; i < self->m_blockCount; ++i) {
        const XTDBlock* blk = &self->m_blocks[i];
        for (j = 0; j < blk->fragmentCount; ++j) {
            const XTDFragment* frag = &blk->fragments[j];
            if (frag->image) {
                if (position == pos) return (XChar)0xFFFC; /* U+FFFC。 */
                ++pos;
                continue;
            }
            if (frag->text) {
                int n = (int)XString_size((const XContainer*)frag->text);
                if (position >= pos && position < pos + n) {
                    XChar ch = XString_at(frag->text,
                                          (size_t)(position - pos));
                    return ch;
                }
                pos += n;
            }
        }
        /* 块分隔符 U+2029（QChar::ParagraphSeparator）：每块一位，含末块
         * ——与 characterCount 的 `++total` 同位置。 */
        if (position == pos) return (XChar)0x2029;
        ++pos;
    }
    return 0; /* 越界（pos ≥ characterCount）。 */
}

/* ==================== 命令式撤销项（单一命令栈的 Custom 槽） ====================
 * [text-document 2026-11-29 单栈收口] 对标 QTextDocumentPrivate 的单一
 * undoStack：appendUndoItem 压 `QTextUndoCommand::Custom`
 * （qtextdocument_p.cpp:1009-1024），与文本快照槽共栈同游标 ⇒ 交错序天然
 * 是 Qt 的严格逆序（B → 文本 → A）。编辑块内的槽带同一组号
 * （block_part），undo/redo 一次消费整组（:980-990 的 inBlock 循环）。 */

void XTextDocument_appendUndoItem(XTextDocument* self,
                                  struct XAbstractUndoItem* item)
{
    int slot;
    if (!self || !item) return;
    /* 对标 QTextDocumentPrivate::appendUndoItem（qtextdocument_p.cpp:
     * 1009-1014）：**undo 禁用时直接 delete item**（文档不接管条目）。 */
    if (!self->m_undoRedoEnabled) {
        XClassDelete((XClass*)item);
        return;
    }
    /* 新命令使既有重做历史失效（:1034-1035 `clearUndoRedoStacks(
     * RedoStack)`）——**快照槽 + 条目槽两路一起清**（本层单栈，但两侧
     * 载荷形态不同，见 xtd_clearRedoStacks）。 */
    if (self->m_redoTop > 0) xtd_clearRedoStacks(self);
    /* 〔2026-12-01 AC27〕无界栈深：先扩容再压栈（Qt undoStack 无界同款，
     * qtextdocument_p.cpp:1018-1022 的 undoStack.append 无深度闸）。
     * 扩容失败（OOM）降级丢最老槽；仍腾不出（槽表未建立）则与禁用路径
     * 同款 delete item（文档不接管，不泄漏）。 */
    if (!xtd_undoEnsureCapacity(self, self->m_undoTop + 1)) {
        xtd_dropOldestUndoSlot(self);
        if (self->m_undoTop >= self->m_undoCapacity) {
            XClassDelete((XClass*)item);
            return;
        }
    }
    slot = self->m_undoTop;
    self->m_undoStack[slot] = NULL;      /* Custom 槽不承载文本快照。 */
    self->m_undoTables[slot] = NULL;
    self->m_undoKind[slot] = (uint8_t)XTDUndoKind_Custom;
    self->m_undoItem[slot] = (XAbstractUndoItem*)item;
    self->m_undoGroup[slot] = (self->m_editBlockDepth > 0)
                                  ? self->m_editBlockGroup
                                  : 0;
    self->m_undoMetaFrom[slot] = 0;
    self->m_undoMetaRemoved[slot] = 0;
    self->m_undoMetaAdded[slot] = 0;
    self->m_undoMetaOpIns[slot] = (uint8_t)XTDUndoOp_None;
    self->m_undoMetaOpRem[slot] = (uint8_t)XTDUndoOp_None;
    self->m_undoTop = slot + 1;
    if (self->m_editBlockDepth > 0) self->m_editBlockCustom++;
    /* 入栈即 emitUndoAvailable(true)/emitRedoAvailable(false)（:1065-1066）。 */
    xtd_notifyUndoRedo(self);
    /* undoCommandAdded（:1069-1070 `if (!c.block_part)`）：块内追加**不发**
     * ——由 endEditBlock 统一补发一次（:1164-1168）。 */
    if (self->m_editBlockDepth <= 0)
        xtd_emitVoid(self, (size_t)XTextDocument_undoCommandAdded_signal(self));
}

int XTextDocument_undoItemCount(const XTextDocument* self)
{
    return xtd_undoItemsCount(self);
}

/** @brief 撤销侧一个槽的**撤销**动作（按 kind 分派），并把镜像压到重做侧。
 *  @param slot 槽下标（自栈顶向下逐个调用）。
 *  @note 调用方保证 slot 仍在 [0, m_undoTop) 内且尚未被消费。 */
static void xtd_undoApplySlot(XTextDocument* self, int slot)
{
    int rtop;
    if (!self || slot < 0 || slot >= self->m_undoTop) return;
    if (self->m_undoKind[slot] == (uint8_t)XTDUndoKind_Custom) {
        XAbstractUndoItem* item = self->m_undoItem[slot];
        if (item) XAbstractUndoItem_undo(item);
        /* 条目随栈往返、**不释放**（Qt：Custom 命令留在 undoStack 上，
         * undo 只前移 undoState，redo 反向调 redo()）。 */
        if (xtd_redoEnsureCapacity(self, self->m_redoTop + 1)) {
            rtop = self->m_redoTop;
            self->m_redoStack[rtop] = NULL;
            self->m_redoTables[rtop] = NULL;
            self->m_redoKind[rtop] = (uint8_t)XTDUndoKind_Custom;
            self->m_redoItem[rtop] = item;
            self->m_redoGroup[rtop] = self->m_undoGroup[slot];
            self->m_redoMetaFrom[rtop] = 0;
            self->m_redoMetaRemoved[rtop] = 0;
            self->m_redoMetaAdded[rtop] = 0;
            self->m_redoMetaOpIns[rtop] = (uint8_t)XTDUndoOp_None;
            self->m_redoMetaOpRem[rtop] = (uint8_t)XTDUndoOp_None;
            self->m_redoTop = rtop + 1;
        } else if (item) {
            /* 重做侧扩容失败（OOM 兜底）：条目不进重做侧 ⇒ 文档不再拥有
             * 它，释放以免泄漏（Qt 无界栈不会发生）。 */
            XClassDelete((XClass*)item);
        }
        self->m_undoItem[slot] = NULL;
        self->m_undoKind[slot] = (uint8_t)XTDUndoKind_Snapshot;
        self->m_undoGroup[slot] = 0;
        return;
    }
    {
        int metaFrom = self->m_undoMetaFrom[slot];
        int metaRemoved = self->m_undoMetaRemoved[slot];
        int metaAdded = self->m_undoMetaAdded[slot];
        int metaOpIns = (int)self->m_undoMetaOpIns[slot];
        int metaOpRem = (int)self->m_undoMetaOpRem[slot];
        char* snap = self->m_undoStack[slot];
        char* tableSnap = self->m_undoTables[slot];
        self->m_undoStack[slot] = NULL;
        self->m_undoTables[slot] = NULL;
        /* 重做侧压当前文本 + **同一**变更元数据（redo 重放同一变更，
         * 光标口径随命令——Qt undoRedo 的命令栈双向同构）。 */
        if (xtd_redoEnsureCapacity(self, self->m_redoTop + 1)) {
            rtop = self->m_redoTop;
            /* 快照保留原内容字节（与 xtd_saveSnapshot 同口径），不走
             * 会做 NBSP/分隔符归一的公开 toPlainText；图片不占字节。 */
            self->m_redoStack[rtop] = xtd_exportJoinedText(self, "\n", 1, false);
            if (self->m_redoStack[rtop]) {
                self->m_redoMetaFrom[rtop] = metaFrom;
                self->m_redoMetaRemoved[rtop] = metaRemoved;
                self->m_redoMetaAdded[rtop] = metaAdded;
                self->m_redoMetaOpIns[rtop] = (uint8_t)metaOpIns;
                self->m_redoMetaOpRem[rtop] = (uint8_t)metaOpRem;
                self->m_redoTables[rtop] = xtd_tablesSerialize(self);
                self->m_redoKind[rtop] = (uint8_t)XTDUndoKind_Snapshot;
                self->m_redoItem[rtop] = NULL;
                self->m_redoGroup[rtop] = self->m_undoGroup[slot];
                self->m_redoTop = rtop + 1;
                /* 〔AC29〕搬运入账：镜像载荷建立即入账（与下方释放点
                 * 配对——undo 侧快照转重做侧，总量守恒换侧）。 */
                xtd_budgetAdd(self, self->m_redoStack[rtop],
                              self->m_redoTables[rtop]);
            }
        }
        self->m_undoKind[slot] = (uint8_t)XTDUndoKind_Snapshot;
        self->m_undoGroup[slot] = 0;
        xtd_restoreSnapshot(self, snap ? snap : "");
        /* 〔AC29〕搬运扣账：撤销侧载荷释放（先算后放）。 */
        xtd_budgetSub(self, snap, tableSnap);
        XFree_System(snap);
        /* 文本恢复后回放表格结构（行列/单元格块下标/表格格式）；载荷为
         * NULL 表示该步没有表格 ⇒ 恢复成无表文档。 */
        xtd_tablesRestore(self, tableSnap);
        if (tableSnap) XFree_System(tableSnap);
        /* 活动光标按 Qt undoRedo 的命令序映射（qtextdocument_p.cpp:866-881
         * + qtextcursor.cpp:57-94）：undo 先摘新增（Inserted 命令的反向，
         * 口径 opIns）、再回填删除（Removed 命令的反向，口径 opRem）；
         * 探针 R1/R2（替换两方向）/P7/N1/N2 系全对上。元数据缺失（None）
         * 不动——旧行为。 */
        if (metaOpIns != (int)XTDUndoOp_None &&
            metaOpRem != (int)XTDUndoOp_None) {
            if (metaAdded > 0)
                xtd_adjustActiveCursor(self, metaFrom, -metaAdded, metaOpIns);
            if (metaRemoved > 0)
                xtd_adjustActiveCursor(self, metaFrom, metaRemoved, metaOpRem);
        }
    }
}

void XTextDocument_undo(XTextDocument* self)
{
    int top;
    int first;
    int group;
    int i;
    if (!self || !self->m_undoRedoEnabled || self->m_undoTop <= 0) return;
    top = self->m_undoTop - 1;
    group = self->m_undoGroup[top];
    first = top;
    if (group != 0) {
        /* 编辑块归步：连续同组槽属同一步（Qt undoRedo 的 inBlock 判定，
         * qtextdocument_p.cpp:980-990）。 */
        while (first > 0 && self->m_undoGroup[first - 1] == group) --first;
    }
    /* 递归闸（对标 qtextdocument_p.cpp:852-856 `undoEnabled = false;`）：
     * 循环期间关闭撤销记录 —— 自定义条目（XAbstractUndoItem）的
     * undo() 里改文档时，编辑入口的 xtd_saveSnapshot/appendUndoItem
     * 必须**静默**（不可在正被遍历的栈上再压快照、更不可经
     * xtd_clearRedoStacks 释放仍在其 redo() 执行帧内的条目 ⇒ UAF）。
     * 同时挡掉条目 undo() 里再调 undo/redo 的嵌套重入。循环末复位
     * （Qt 同位置 `undoEnabled = true;`），再发可用性信号。
     * 入口已判 m_undoRedoEnabled ⇒ 此处原值恒 true，恢复即 true。 */
    self->m_undoRedoEnabled = false;
    /* 自栈顶向下逐槽应用 ⇒ 严格逆序（Qt 单一 undoStack 的逆序命令序）；
     * 镜像按同一迭代序压入重做侧 ⇒ redo 从栈顶起即为原栈序。 */
    for (i = top; i >= first; --i) xtd_undoApplySlot(self, i);
    self->m_undoTop = first;
    self->m_undoRedoEnabled = true;
    /* undoState 前移：undo/redo 边沿可用性翻转要发信号（对标 Qt
     * finishUndoRedo 的 emitUndoAvailable/emitRedoAvailable，
     * qtextdocument_p.cpp:1000-1002）。 */
    xtd_notifyUndoRedo(self);
}

/** @brief 重做侧一个槽的**重做**动作（按 kind 分派），并把镜像压回撤销侧。
 *  @param slot 槽下标（自重做栈顶向下逐个调用）。 */
static void xtd_redoApplySlot(XTextDocument* self, int slot)
{
    int utop;
    if (!self || slot < 0 || slot >= self->m_redoTop) return;
    if (self->m_redoKind[slot] == (uint8_t)XTDUndoKind_Custom) {
        XAbstractUndoItem* item = self->m_redoItem[slot];
        if (item) XAbstractUndoItem_redo(item);
        if (xtd_undoEnsureCapacity(self, self->m_undoTop + 1)) {
            utop = self->m_undoTop;
            self->m_undoStack[utop] = NULL;
            self->m_undoTables[utop] = NULL;
            self->m_undoKind[utop] = (uint8_t)XTDUndoKind_Custom;
            self->m_undoItem[utop] = item;
            self->m_undoGroup[utop] = self->m_redoGroup[slot];
            self->m_undoMetaFrom[utop] = 0;
            self->m_undoMetaRemoved[utop] = 0;
            self->m_undoMetaAdded[utop] = 0;
            self->m_undoMetaOpIns[utop] = (uint8_t)XTDUndoOp_None;
            self->m_undoMetaOpRem[utop] = (uint8_t)XTDUndoOp_None;
            self->m_undoTop = utop + 1;
        } else if (item) {
            /* 撤销侧扩容失败（OOM 兜底）：条目无处安放 ⇒ 释放（防泄漏）。 */
            XClassDelete((XClass*)item);
        }
        self->m_redoItem[slot] = NULL;
        self->m_redoKind[slot] = (uint8_t)XTDUndoKind_Snapshot;
        self->m_redoGroup[slot] = 0;
        return;
    }
    {
        int metaFrom = self->m_redoMetaFrom[slot];
        int metaRemoved = self->m_redoMetaRemoved[slot];
        int metaAdded = self->m_redoMetaAdded[slot];
        int metaOpIns = (int)self->m_redoMetaOpIns[slot];
        int metaOpRem = (int)self->m_redoMetaOpRem[slot];
        char* snap = self->m_redoStack[slot];
        char* tableSnap = self->m_redoTables[slot];
        self->m_redoStack[slot] = NULL;
        self->m_redoTables[slot] = NULL;
        /* 撤销侧回压当前文本 + 同一元数据（对称口径）。 */
        if (xtd_undoEnsureCapacity(self, self->m_undoTop + 1)) {
            utop = self->m_undoTop;
            /* 快照保留原内容字节（与 xtd_saveSnapshot 同口径；图片不占
             * 字节——快照恢复只回放文本）。 */
            self->m_undoStack[utop] = xtd_exportJoinedText(self, "\n", 1, false);
            if (self->m_undoStack[utop]) {
                self->m_undoMetaFrom[utop] = metaFrom;
                self->m_undoMetaRemoved[utop] = metaRemoved;
                self->m_undoMetaAdded[utop] = metaAdded;
                self->m_undoMetaOpIns[utop] = (uint8_t)metaOpIns;
                self->m_undoMetaOpRem[utop] = (uint8_t)metaOpRem;
                self->m_undoTables[utop] = xtd_tablesSerialize(self);
                self->m_undoKind[utop] = (uint8_t)XTDUndoKind_Snapshot;
                self->m_undoItem[utop] = NULL;
                self->m_undoGroup[utop] = self->m_redoGroup[slot];
                self->m_undoTop = utop + 1;
                /* 〔AC29〕搬运入账（redo→undo 侧，与下方释放点配对）。 */
                xtd_budgetAdd(self, self->m_undoStack[utop],
                              self->m_undoTables[utop]);
            }
        }
        self->m_redoKind[slot] = (uint8_t)XTDUndoKind_Snapshot;
        self->m_redoGroup[slot] = 0;
        xtd_restoreSnapshot(self, snap ? snap : "");
        /* 〔AC29〕搬运扣账：重做侧载荷释放（先算后放）。 */
        xtd_budgetSub(self, snap, tableSnap);
        XFree_System(snap);
        xtd_tablesRestore(self, tableSnap);
        if (tableSnap) XFree_System(tableSnap);
        /* redo 命令序（Qt undoRedo(false) 正向重放已翻转的命令栈）：栈首
         * 原 Removed 命令（undo 已翻成 Inserted）→ redo 再**摘除**回填的
         * 文本：adjust(-removed, opRem)；栈尾原 Inserted（已翻成 Removed）
         * → redo 再**回插**：adjust(+added, opIns)。探针 R6 afterRedo=1
         * （undo 2 → redo 1）即由第一支兑现。 */
        if (metaOpIns != (int)XTDUndoOp_None &&
            metaOpRem != (int)XTDUndoOp_None) {
            if (metaRemoved > 0)
                xtd_adjustActiveCursor(self, metaFrom, -metaRemoved, metaOpRem);
            if (metaAdded > 0)
                xtd_adjustActiveCursor(self, metaFrom, metaAdded, metaOpIns);
        }
    }
}

void XTextDocument_redo(XTextDocument* self)
{
    int top;
    int first;
    int group;
    int i;
    if (!self || !self->m_undoRedoEnabled || self->m_redoTop <= 0) return;
    top = self->m_redoTop - 1;
    group = self->m_redoGroup[top];
    first = top;
    if (group != 0) {
        while (first > 0 && self->m_redoGroup[first - 1] == group) --first;
    }
    /* 递归闸（同 undo；Qt qtextdocument_p.cpp:852-856 的 `undoEnabled =
     * false` 在 undoRedo(true/false) 两向共用）：自定义条目 redo() 里改
     * 文档时不得再压栈/清重做侧 —— 此时条目正位于重做槽上，嵌套的
     * xtd_clearRedoStacks 会把它在本执行帧内释放（UAF/redo 悬垂）。 */
    self->m_undoRedoEnabled = false;
    /* 自栈顶向下逐槽重放：undo 侧镜像按「栈顶→栈底」压入 ⇒ 重做侧从栈顶
     * 起就是原编辑块的正序，与 Qt redo 正向重放一致。 */
    for (i = top; i >= first; --i) xtd_redoApplySlot(self, i);
    self->m_redoTop = first;
    self->m_undoRedoEnabled = true;
    xtd_notifyUndoRedo(self);
}

/* ==================== 修改状态（对标 modified 属性族） ==================== */

bool XTextDocument_isModified(const XTextDocument* self)
{ return self ? self->m_modifiedFlag : false; }

void XTextDocument_setModified(XTextDocument* self, bool m)
{
    /* 对标 QTextDocumentPrivate::setModified：仅状态翻转时发射
     * modificationChanged；复位即记撤销基准（快照制无基准——简化）。 */
    if (!self || m == self->m_modifiedFlag) return;
    self->m_modifiedFlag = m;
    xtd_emitBool(self, (size_t)XTextDocument_modificationChanged_signal, m);
}

int XTextDocument_revision(const XTextDocument* self)
{ return self ? self->m_modified : 0; }

int XTextDocument_lineCount(const XTextDocument* self)
{
    /* 子集无换行布局（无折行）：每块即一行。 */
    return self ? self->m_blockCount : 0;
}

/* ==================== 块查询（对标 findBlock 族） ==================== */

/** @brief 单块字符数（不含块分隔符；空片段安全）。 */
static int xtd_blockCharCount(const XTDBlock* blk)
{
    int j;
    int total = 0;
    if (!blk) return 0;
    for (j = 0; j < blk->fragmentCount; ++j)
        total += (int)XStrlen(xtd_fragText(&blk->fragments[j]));
    return total;
}

const XTDBlock* XTextDocument_firstBlock(const XTextDocument* self)
{
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return NULL;
    return &self->m_blocks[0];
}

const XTDBlock* XTextDocument_lastBlock(const XTextDocument* self)
{
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return NULL;
    return &self->m_blocks[self->m_blockCount - 1];
}

const XTDBlock* XTextDocument_begin(const XTextDocument* self)
{
    /* 对标 QTextDocument::begin()：迭代起点即首块（qtextdocument.h 的
       begin() 与 firstBlock() 同值；本库块借用指针即 QTextBlock 承载，
       故直接转发）。 */
    return XTextDocument_firstBlock(self);
}

const XTDBlock* XTextDocument_end(const XTextDocument* self)
{
    /* 对标 QTextDocument::end()：返回 isValid()==false 的过尾块。本库以
       NULL 表达无效块 ⇒ 恒返回 NULL（头文件契约「NULL = 过尾哨兵」）。
       形参保留以对齐 Qt 的成员函数形态，本实现不读取。 */
    (void)self;
    return NULL;
}

const XTDBlock* XTextDocument_findBlockByNumber(const XTextDocument* self, int blockNumber)
{
    if (!self || !self->m_blocks || blockNumber < 0 ||
        blockNumber >= self->m_blockCount) return NULL;
    return &self->m_blocks[blockNumber];
}

const XTDBlock* XTextDocument_findBlockByLineNumber(const XTextDocument* self, int lineNumber)
{
    XTextDocumentLayout* lay;
    XTextDocLayoutRow row;
    int rows;

    if (!self) return NULL;
    lay = self->m_layout;
    /* [Q68 对齐 2026-12-11] 无布局器（创建失败/显式解绑）⇒ 回落旧块号
     * 口径（有界差异，见头文件契约注）。 */
    if (!lay) return XTextDocument_findBlockByNumber(self, lineNumber);
    (void)XTextDocumentLayout_ensureLayout(lay);
    rows = XTextDocumentLayout_rowCount(lay);
    /* 无行表（layoutEnabled=false 从未排版/内存失败）⇒ 同样回落旧口径。 */
    if (rows <= 0) return XTextDocument_findBlockByNumber(self, lineNumber);
    /* Qt 6.8 qtextdocument.cpp:1687-1691：findBlockByLineNumber(line) =
     * blockMap().findNode(line, 2)，field 2 是每块**视觉行数**
     * （qtextobject.cpp:1393-1397 setLineCount / :1406-1410 lineCount）——
     * 软折行时多行同属一块；越界/负行号 ⇒ 无效块（NULL）。
     * X 的全局行表每行一条（xtdl_rebuild 逐 XTextLayout 行 pushRow），
     * 行号即行表下标，m_blockIndex 即该视觉行所属块。 */
    if (lineNumber < 0 || lineNumber >= rows) return NULL;
    if (!XTextDocumentLayout_rowAt(lay, lineNumber, &row)) return NULL;
    return XTextDocument_findBlockByNumber(self, row.m_blockIndex);
}

const XTDBlock* XTextDocument_findBlock(const XTextDocument* self, int position)
{
    int i;
    int acc = 0;
    if (!self || !self->m_blocks || self->m_blockCount <= 0) return NULL;
    if (position < 0) return XTextDocument_firstBlock(self);
    for (i = 0; i < self->m_blockCount; ++i) {
        int n = xtd_blockCharCount(&self->m_blocks[i]);
        if (position < acc + n) return &self->m_blocks[i];
        acc += n;
    }
    /* 越过文档尾：钳到末块（Qt 光标语义）。 */
    return XTextDocument_lastBlock(self);
}

/* ==================== 块数上限（对标 maximumBlockCount） ==================== */

int XTextDocument_maximumBlockCount(const XTextDocument* self)
{ return self ? self->m_maximumBlockCount : 0; }

void XTextDocument_setMaximumBlockCount(XTextDocument* self, int maximum)
{
    int trimmed;
    if (!self) return;
    /* Qt 6.8（qtextdocument.cpp:518-524；本机探针 setMaximumBlockCount(-4)
     * 后 maximumBlockCount()==-4、undoRedoEnabled()==0）：值原样保存
     * （负值不按不限折叠），>0 才裁剪旧块，撤销/重做**无条件**关闭。 */
    self->m_maximumBlockCount = maximum;
    /* 上限立即生效（超出从文档开头移除，Qt 同语义）。裁剪本身是独立编辑块：
     * 精确区间 (0, 被裁字符数, 0)（Qt 探针：3 块裁到 2 ⇒ contentsChange(0,2,0)
     * 后 contentsChanged 再 blockCountChanged(2)）。**没有裁剪就不发任何
     * 内容信号**（Qt 同口径，探针在未超限时零信号）。 */
    trimmed = xtd_enforceMaximumBlockCount(self);
    if (trimmed > 0) {
        xtd_setPreciseChange(self, 0, trimmed, 0);
        xtd_changedCore(self, false);
        self->m_changeValid = 0u;
    }
    /* 设置上限同时禁用撤销/重做历史（Qt setMaximumBlockCount 同语义）。 */
    XTextDocument_setUndoRedoEnabled(self, false);
}

/* ==================== baseUrl 属性 ==================== */

const char* XTextDocument_baseUrl(const XTextDocument* self)
{
    const char* text;
    if (!self || !self->m_baseUrl) return "";
    text = XString_toUtf8(self->m_baseUrl);
    return text ? text : "";
}

void XTextDocument_setBaseUrl(XTextDocument* self, const char* url)
{
    const char* cur;
    if (!self || !url) return;
    if (!self->m_baseUrl) {
        self->m_baseUrl = XString_create();
        if (!self->m_baseUrl) return;
    }
    /* 对标 Qt setBaseUrl：值未变化不发射。
     * [B5] **不在此清加载缓存**（Qt setBaseUrl 同样不碰 cachedResources）：
     * 缓存键是 baseUrl 解析后的 URL（XTextDocument_resource/loadResource
     * 入口先 resolved，qtextdocument.cpp:2154），换 base 后同一相对名求出
     * 的键不同 ⇒ 旧条目不会被错误命中；换回旧 base 时仍能复用旧条目
     * （Qt 同）。 */
    cur = XString_toUtf8(self->m_baseUrl);
    if (cur && XStrcmp(cur, url) == 0) return;
    XString_assign_utf8(self->m_baseUrl, url);
    xtd_emitVoid(self, (size_t)XTextDocument_baseUrlChanged_signal);
}

/* ==================== 文档级标量属性（对标 qtextdocument.h:231-268） ==== */

double XTextDocument_documentMargin(const XTextDocument* self)
{
    /* [textdoc 2026-11-26] 根帧 FrameMargin 是 documentMargin 的实际载体
     * （Qt：根帧 QTextFrameFormat 的 FrameMargin，qtextdocument.cpp:776-790
     * 的 `format.setMargin(margin)`）；标量只作缺省回落（属性缺失＝未建
     * 根帧/I-O 失败，按 Qt 缺省 4.0）。两处由 setDocumentMargin 同拍双写，
     * 不会分叉。 */
    if (!self) return 4.0;
    if (XTextFormat_hasProperty(
            &self->m_rootFrameFormat,
            (int)XTextDocumentFormatProperty_FrameMargin))
        return XTextFormat_doubleProperty(
            &self->m_rootFrameFormat,
            (int)XTextDocumentFormatProperty_FrameMargin);
    return self->m_documentMargin;
}

void XTextDocument_setDocumentMargin(XTextDocument* self, double margin)
{
    /* 对标 Qt 6.8 QTextDocument::setDocumentMargin（qtextdocument.cpp:
     * 776-790）：`if (d->documentMargin != margin) { d->documentMargin =
     * margin; ...; if (d->lout) d->lout->documentChanged(0,0,d->length()); }`
     * ——**同值早退**；变值写入后通知布局器整篇重排。
     * [T1 2026-11-24] 本库 XTextDocumentLayout 已消费 documentMargin
     * （内容区四向内缩 + 文档尺寸两侧各含一次，见
     * XTextDocumentLayout.c 的 xtdl_documentMargin），故此通知是**几何
     * 生效**的必经链路（不再是仅置脏的空通知）。负值原样保存（Qt 探针
     * setDocumentMargin(-3) 返回 -3）并按 Qt 同口径参与内缩。
     * [textdoc 2026-11-26] 同拍写根帧格式的 FrameMargin（Qt 原文
     * `format.setMargin(margin); root->setFrameFormat(format)`，
     * qtextdocument.cpp:783-786）——两处同值，读写不会分叉。 */
    if (!self || self->m_documentMargin == margin) return;
    self->m_documentMargin = margin;
    XTextFormat_setProperty_double(
        &self->m_rootFrameFormat,
        (int)XTextDocumentFormatProperty_FrameMargin, margin);
    if (self->m_layout) {
        XTextDocumentLayout_documentChanged(self->m_layout, 0, 0,
                                            XTextDocument_characterCount(self));
    }
}

bool XTextDocument_rootFrameFormat(const XTextDocument* self, XTextFormat* out)
{
    /* 对标 Qt `rootFrame()->frameFormat()`：type=FrameFormat、
       FrameMargin=documentMargin（qtextdocument_p.cpp:1416-1421 +
       setDocumentMargin 的镜像写，qtextdocument.cpp:783-786）。
       本框架无帧树 ⇒ 直接返回文档级单份根帧格式的深拷贝。 */
    if (!self) return false;
    if (out) XTextFormat_copy(out, &self->m_rootFrameFormat);
    return true;
}

double XTextDocument_indentWidth(const XTextDocument* self)
{ return self ? self->m_indentWidth : 40.0; }

void XTextDocument_setIndentWidth(XTextDocument* self, double width)
{
    /* 对标 Qt 6.8 QTextDocument::setIndentWidth（qtextdocument.cpp:819-827）：
     *   `if (d->indentWidth != width) { d->indentWidth = width;
     *    if (d->lout) d->lout->documentChanged(0, 0, d->length()); }`
     * ——**同值早退**；变值写入后通知布局器整篇重排（length() = 本库
     * characterCount 的 UTF-16 口径）。负值原样保存（探针 -1）。
     * [indent 2026-12-03] XTextDocumentLayout **已消费** indentWidth：块上下文
     * 按 indentLevel × indentWidth 计算缩进（断行宽扣减 + 行表 x/宽平移，
     * 对齐 Qt blockIndent qtextdocumentlayout.cpp:842-859 / :3448-3450），
     * 变值通知即整篇重排。
     * [B2 2026-12-12] **编辑态也消费**：XTextEdit 经 XTextControl 块视觉
     * provider 按「行号==块号且同文」把「indentLevel × indentWidth」投到
     * 编辑面行起笔 x（标记/光标/命中/选区同源，XTextEdit.c 的
     * xte_editBlockVisual），纯文本/非列表块输出 0 ⇒ 零漂移。
     * 残留有界差异：① 编辑缓冲与文档不同文（HTML 多 `<li>` 剥标签后
     * 行数 ≠ 块数）时 provider fail-closed、编辑态不显示缩进；② 普通
     * 键入清 m_docRichSource 后同上停用（AutoBulletList 增量镜像路径
     * 例外）；③ 外部改 indentWidth 时行起笔 x/标记即时更新，但既有
     * 软折行宽要等下一次布局失效才按新缩进重算；④ 负缩进钳 0；⑤ 无
     * 页宽时 idealWidth 右缘不含缩进（矩阵 L4362/L4363 登记）。 */
    if (!self || self->m_indentWidth == width) return;
    self->m_indentWidth = width;
    if (self->m_layout) {
        XTextDocumentLayout_documentChanged(self->m_layout, 0, 0,
                                            XTextDocument_characterCount(self));
    }
}

double XTextDocument_textWidth(const XTextDocument* self)
{ return self ? self->m_textWidth : -1.0; }

void XTextDocument_setTextWidth(XTextDocument* self, double width)
{
    if (!self) return;
    /* Qt setTextWidth：pageSize = (width, -1)（qtextdocument.cpp
     * setTextWidth：sz.setWidth(width); sz.setHeight(-1); setPageSize(sz);
     * 本机探针 setTextWidth(120) 后 pageSize==120x-1）。宽度即 textWidth
     * 的读数（同函数 textWidth() 返回 pageSize.width）。 */
    self->m_textWidth = width;
    self->m_pageHeight = -1.0;
    /* [B4] 页尺寸转发布局器（Qt：文档的 pageSize 是布局器的唯一事实源
     * ——qtextdocumentlayout.cpp 多处直接读 document->pageSize()）。 */
    xtd_syncLayoutPageSize(self);
}

bool XTextDocument_useDesignMetrics(const XTextDocument* self)
{
    /* Qt：useDesignMetrics() 返回 defaultTextOption.useDesignMetrics()
     * （qtextdocument.cpp），单源于 defaultTextOption。 */
    return self ? self->m_textOption.m_useDesignMetrics != 0 : false;
}

void XTextDocument_setUseDesignMetrics(XTextDocument* self, bool enable)
{
    int flag = enable ? 1 : 0;
    if (!self) return;
    /* Qt setUseDesignMetrics：同值早退后写入 defaultTextOption
     * （qtextdocument.cpp setUseDesignMetrics）。 */
    if (self->m_textOption.m_useDesignMetrics == flag) return;
    self->m_textOption.m_useDesignMetrics = flag;
    /* 〔2026-11-21 补〕同 `setDefaultTextOption`：选项改了就**转推布局器
     * + 触发重排**（布局器自持副本，不回读文档）——否则运行期改该标志
     * 对排版无影响（Qt：qtextdocument.cpp setUseDesignMetrics 同样走
     * defaultTextOption + documentChanged 口径）。 */
    if (self->m_layout) {
        XTextDocumentLayout_setTextOption(self->m_layout, &self->m_textOption);
        XTextDocumentLayout_documentChanged(self->m_layout, 0, 0,
                                            XTextDocument_characterCount(self));
    }
}

bool XTextDocument_isLayoutEnabled(const XTextDocument* self)
{ return self ? self->m_layoutEnabled != 0u : false; }

void XTextDocument_setLayoutEnabled(XTextDocument* self, bool enable)
{
    uint32_t flag;
    if (!self) return;
    flag = enable ? 1u : 0u;
    /* [B25-③ 2026-11-21] 对标 Qt 6.8 QTextDocument::setLayoutEnabled
     * （qtextdocument.cpp:677-685）：**同值早退**（:680-682）；
     * **重新启用**时通知布局器整篇重排（:683-684
     * `if (b && d->lout) d->lout->documentChanged(0, 0, d->length())`）。
     * 关闭时 Qt 不通知——布局器保留既有几何（探针实测：关闭后
     * documentSize 保留上次值、blockBoundingRect 变空）。 */
    if (self->m_layoutEnabled == flag) return;
    self->m_layoutEnabled = flag;
    if (enable && self->m_layout) {
        XTextDocumentLayout_documentChanged(self->m_layout, 0, 0,
                                            XTextDocument_characterCount(self));
    }
}

const char* XTextDocument_defaultStyleSheet(const XTextDocument* self)
{
    const char* text;
    if (!self || !self->m_defaultStyleSheet) return "";
    text = XString_toUtf8(self->m_defaultStyleSheet);
    return text ? text : "";
}

void XTextDocument_setDefaultStyleSheet(XTextDocument* self, const char* sheet)
{
    if (!self) return;
    if (!self->m_defaultStyleSheet)
        self->m_defaultStyleSheet = XString_create();
    if (self->m_defaultStyleSheet)
        XString_assign_utf8(self->m_defaultStyleSheet, sheet ? sheet : "");
}

int XTextDocument_defaultCursorMoveStyle(const XTextDocument* self)
{ return self ? self->m_defaultCursorMoveStyle : 0; }

void XTextDocument_setDefaultCursorMoveStyle(XTextDocument* self, int style)
{ if (self) self->m_defaultCursorMoveStyle = style; }

/* ==================== §B16 有界子集：页面尺寸 / 默认文本选项 / 基线偏移 === */

XSizeF XTextDocument_pageSize(const XTextDocument* self)
{
    XSizeF size;
    size.width = (float)(self ? self->m_textWidth : -1.0);
    size.height = (float)(self ? self->m_pageHeight : -1.0);
    return size;
}

void XTextDocument_setPageSize(XTextDocument* self, XSizeF size)
{
    if (!self) return;
    /* Qt setPageSize：只改 d->pageSize，宽度同时是 textWidth 的读数
     * （本机 Qt 6.8.0 探针：setPageSize(300,400) 后 textWidth()==300、
     * pageCount 仍由布局决定）；无信号（Qt 仅在有布局时 relayout）。 */
    self->m_textWidth = (double)size.width;
    self->m_pageHeight = (double)size.height;
    /* [B4] 转发布局器（Qt：布局器的页尺寸取自 document->pageSize()，
     * qtextdocumentlayout.cpp:864/1092/2015/2909/3965）。 */
    xtd_syncLayoutPageSize(self);
}

XTextOption XTextDocument_defaultTextOption(const XTextDocument* self)
{
    if (!self) return XTextOption_create();
    return self->m_textOption;
}

void XTextDocument_setDefaultTextOption(XTextDocument* self,
                                        const XTextOption* option)
{
    if (!self || !option) return;
    /* Qt setDefaultTextOption：整值替换 d->defaultTextOption（本机探针：
     * 设入 tab=-1 的裸 QTextOption 后文档选项 tab=-1，无字段合并）；
     * 无信号（Qt 仅在有布局时 relayout）。 */
    self->m_textOption = *option;
    /* 〔2026-11-21 补〕选项必须**转推给布局器**并触发重排——布局器自持
     * option 副本、从不回读文档（XTextDocumentLayout.c:642），而本函数
     * 此前只写文档字段 ⇒ **运行期改缺省选项改了没反应**（init 路径 :286 与
     * 换布局器路径 :9075 都调 XTextDocumentLayout_setTextOption，唯独这里漏了）。
     * Qt 对照（qtextdocument.cpp:544-550）：`d->defaultTextOption = option;
     * if (d->lout) d->lout->documentChanged(0, 0, d->length());`
     * ⇒ 同款：转推 + 整篇重排。 */
    if (self->m_layout) {
        XTextDocumentLayout_setTextOption(self->m_layout, &self->m_textOption);
        XTextDocumentLayout_documentChanged(self->m_layout, 0, 0,
                                            XTextDocument_characterCount(self));
    }
}

double XTextDocument_superScriptBaseline(const XTextDocument* self)
{
    return self ? self->m_superScriptBaseline : 50.0;
}

void XTextDocument_setSuperScriptBaseline(XTextDocument* self, double baseline)
{
    /* Qt setSuperScriptBaseline：写 defaultTextFormat 属性，无信号；
     * 本库把文档级缺省基线收成三个标量（XTDCharFormat 为片段级内联结构，
     * 不承载基线百分比——有界子集登记）。 */
    if (self) self->m_superScriptBaseline = baseline;
}

double XTextDocument_subScriptBaseline(const XTextDocument* self)
{
    return self ? self->m_subScriptBaseline : 100.0 / 6.0;
}

void XTextDocument_setSubScriptBaseline(XTextDocument* self, double baseline)
{
    if (self) self->m_subScriptBaseline = baseline;
}

double XTextDocument_baselineOffset(const XTextDocument* self)
{
    return self ? self->m_baselineOffset : 0.0;
}

void XTextDocument_setBaselineOffset(XTextDocument* self, double offset)
{
    if (self) self->m_baselineOffset = offset;
}

/* ==================== [基线六行簇 2026-11-30] 片段级三基线访问器 =====
 * 对标 QTextCharFormat 的三基线族（qtextformat.h:545-558）：setter 只落
 * 属性（hasProperty 真），getter 在「属性未设」时回落内建缺省
 * （50.0 / 100.0/6.0 / 0.0）。本结构以显式 *Set 位承载「已设」；绘制期
 * 生效值的合并链（片段已设 > 文档缺省 > 内建缺省）在
 * XTextDocumentLayout 绘制段（qtextlayout.cpp:2733-2735 同构）。 */

void XTDCharFormat_setSuperScriptBaseline(XTDCharFormat* self, double baseline)
{
    if (!self) return;
    self->superScriptBaselineSet = 1u;
    self->superScriptBaseline = baseline;
}

double XTDCharFormat_superScriptBaseline(const XTDCharFormat* self)
{
    if (!self || !self->superScriptBaselineSet) return 50.0;
    return self->superScriptBaseline;
}

bool XTDCharFormat_hasSuperScriptBaseline(const XTDCharFormat* self)
{
    return self ? self->superScriptBaselineSet != 0u : false;
}

void XTDCharFormat_setSubScriptBaseline(XTDCharFormat* self, double baseline)
{
    if (!self) return;
    self->subScriptBaselineSet = 1u;
    self->subScriptBaseline = baseline;
}

double XTDCharFormat_subScriptBaseline(const XTDCharFormat* self)
{
    if (!self || !self->subScriptBaselineSet) return 100.0 / 6.0;
    return self->subScriptBaseline;
}

bool XTDCharFormat_hasSubScriptBaseline(const XTDCharFormat* self)
{
    return self ? self->subScriptBaselineSet != 0u : false;
}

void XTDCharFormat_setBaselineOffset(XTDCharFormat* self, double offset)
{
    if (!self) return;
    self->baselineOffsetSet = 1u;
    self->baselineOffset = offset;
}

double XTDCharFormat_baselineOffset(const XTDCharFormat* self)
{
    if (!self || !self->baselineOffsetSet) return 0.0;
    return self->baselineOffset;
}

bool XTDCharFormat_hasBaselineOffset(const XTDCharFormat* self)
{
    return self ? self->baselineOffsetSet != 0u : false;
}

/* ==================== 按名资源表（对标 resource/addResource） ==================== */

/** @brief 释放单个资源条目载荷（不移动数组）。 */
static void xtd_resourceEntryClear(XTDResource* res)
{
    if (!res) return;
    if (res->name) {
        XClassDelete(res->name);
        res->name = NULL;
    }
    if (res->text) {
        XClassDelete(res->text);
        res->text = NULL;
    }
    if (res->image) {
        XClassDelete((XClass*)res->image);
        res->image = NULL;
    }
    res->type = 0;
}

/** @brief XVector 元素析构回调（资源条目载荷释放；容器 clear/remove/
 *         析构三路都会调用）。 */
static void xtd_resourceElemDeinit(void* p)
{
    xtd_resourceEntryClear((XTDResource*)p);
}

/** @brief 惰性创建按名资源表容器（元素 = XTDResource 值；useCow=false——
 *         元素含堆资源，禁止共享块）。
 *  @note 只注册 DataDeinit（本层只 push_back 值/remove/clear；不注册
 *        Copy/Move ⇒ push_back 走 memcpy 浅转移，局部值所有权交给容器，
 *        与 m_loadCache/m_anchors 的既有口径一致）。 */
static XVector* xtd_resourcesEnsure(XTextDocument* self)
{
    if (!self) return NULL;
    if (self->m_resources) return self->m_resources;
    self->m_resources = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                          sizeof(XTDResource), false);
    if (!self->m_resources) return NULL;
    XContainerSetDataDeinitMethod(self->m_resources, xtd_resourceElemDeinit);
    return self->m_resources;
}

void XTextDocument_addResource(XTextDocument* self, int type,
                               const char* name, const void* resource)
{
    XTDResource* slot = NULL;
    char* key;
    int i;
    int n;
    if (!self || !name || !name[0]) return;
    /* 表键 = **name 原值（未按 baseUrl 解析），且只有 URL**。对标 Qt
     * `d->resources.insert(name, resource)`（qtextdocument.cpp:2189-2194）：
     * QMap 的键是传入的 QUrl 原值，同名不同 type 是**同一条目**（后写
     * 覆盖），type 在 Qt 侧是 `Q_UNUSED(type)` ⇒ 本层同样不按 type 分键，
     * type 仅作条目登记信息（决定载荷按图像深拷贝还是文本深拷贝；查询不
     * 参与匹配）。
     * **相对名原样登记**（2026-11-26 对齐 Qt）：Qt 的 addResource 存 name
     * 原值而 resource() 查 `baseUrl.resolved(name)`（qtextdocument.cpp:
     * 2154）⇒ 带 base 的相对名在 Qt 里「登记了查不到」、清 baseUrl 后同一
     * 相对名可查到；本层同口径（旧实现登记与查询同用解析键，Qt 则查不到
     * ——行为偏差已删）。使用绝对 URL 登记时，带 base 的相对名查询会解析成
     * 该绝对 URL ⇒ 命中（Qt 同）。
     * type==UnknownResource 照样可登记（Qt 的 Q_UNUSED 不拒任何 type）；
     * 条目占用只看键（name 非 NULL），不看 type。 */
    key = xtd_cloneUtf8(name);
    if (!key) return;
    /* 同键已存在则替换（Qt QMap 覆盖语义；**不看 type**）。 */
    n = self->m_resources
            ? (int)XVector_size_base((const XContainer*)self->m_resources)
            : 0;
    for (i = 0; i < n; ++i) {
        XTDResource* res = (XTDResource*)XVector_at_base(self->m_resources,
                                                         (int64_t)i);
        const char* rn = (res && res->name) ? XString_toUtf8(res->name) : NULL;
        if (res && rn && XStrcmp(rn, key) == 0) {
            if (!resource) {
                /* NULL 载荷：移除条目（容器 remove 先走 DataDeinit 释放
                 * 载荷再左移尾部，调用方无需手动清）。 */
                XVector_remove_base(self->m_resources, (int64_t)i, 1);
            } else {
                slot = res;
                xtd_resourceEntryClear(slot);
                slot->type = type;
            }
            break;
        }
    }
    if (!resource) {
        /* NULL 载荷 = 移除登记项，**不清加载缓存**（2026-11-26 对齐 Qt）：
         * Qt 的 addResource 只是 `resources.insert(name, QVariant())`——
         * 无效变体在 `resources.value(url)` 判无效后**继续查
         * cachedResources**（qtextdocument.cpp:2155-2157）⇒ 缓存里的旧载荷
         * 照旧可见；本层同（登记项移除、m_loadCache 原地不动）。旧「移除
         * 联动清缓存」是 X 自加扩展、无 Qt 原文，已删除——要失效缓存请走
         * clear()（清缓存）或换 URL。 */
        XFree_System(key);
        return;
    }
    if (!slot) {
        XVector* vec = xtd_resourcesEnsure(self);
        XTDResource entry;
        if (!vec) {
            XFree_System(key);
            return;
        }
        /* Qt 的 resources 是 QMap（无条数上限，qtextdocument_p.h:336）：
         * 表满丢弃语义已删除。先在局部值里备好载荷，push 成功后所有权
         * 随元素转移（失败则就地清理，不留残槽）。 */
        XMemset(&entry, 0, sizeof(entry));
        entry.type = type;
        entry.name = XString_create_utf8(key);
        if (type == (int)XTDResourceType_ImageResource)
            entry.image = xtd_imageDeepCopy((const XImage*)resource);
        else
            entry.text = XString_create_utf8((const char*)resource);
        if (!XVector_push_back_1_base(vec, &entry)) {
            xtd_resourceEntryClear(&entry);
            XFree_System(key);
            return;
        }
        /* 载荷失败：条目仅剩 name 的残槽不判定命中（resource 查询按
         * text/image 非空返回），clear/析构统一回收。 */
        XFree_System(key);
        return;
    }
    slot->name = XString_create_utf8(key);
    if (type == (int)XTDResourceType_ImageResource) {
        slot->image = xtd_imageDeepCopy((const XImage*)resource);
    } else {
        slot->text = XString_create_utf8((const char*)resource);
    }
    /* 载荷失败：条目仅剩 name 的残槽不判定命中（resource 查询按
     * text/image 非空返回），clear/析构统一回收。 */
    XFree_System(key);
}

/** @brief 进程级默认资源提供者（对标 static defaultResourceProvider；
 *         进程级单例，借用回调用同一 userData，本层不拥有）。 */
static XTDResourceProviderFunc s_defaultResourceProvider = NULL;
static void* s_defaultResourceProviderUserData = NULL;

/** @brief 仅查按名资源表（不含提供者回落；借用视图）。
 *  @details 匹配**只看传入的键**（表键唯一）：对标 Qt
 *           `d->resources.insert(name, resource)` 与 `d->resources.value(url)`
 *           （qtextdocument.cpp:2189-2194 / :2155）——QMap 键是 URL，addResource
 *           的 type 是 `Q_UNUSED`，故查询 type 不参与匹配。
 *           **登记键是 name 原值、查询键是 baseUrl 解析值**（2026-11-26
 *           对齐 Qt 的 addResource 存原值 / resource 查解析值）：调用方
 *           （resource/loadResource）传的都是解析键 ⇒ 带 baseUrl 时相对名
 *           登记项查不到（Qt 同），绝对 URL 登记项在解析后相等时能查到。
 *           命中形态由**载荷本身**决定（Qt 回的是存进去的 QVariant，与查询
 *           type 无关；C 无变体 ⇒ 图像非空回图像、否则回文本）。
 *  @return 条目带图像载荷返回 const XImage*，否则返回文本借用 const char*；
 *          未命中/残槽（载荷分配失败）返回 NULL。
 *  @param outIsImage 可选输出：命中条目是否为图像载荷（表键里没有 type，
 *         调用方要按形态解释指针时用它判形——见 XTextDocument_loadResource
 *         的形态守卫）。
 */
static const void* xtd_resourceFindTable(const XTextDocument* self,
                                         const char* name, bool* outIsImage)
{
    int i;
    int n;
    if (outIsImage) *outIsImage = false;
    if (!self || !self->m_resources || !name || !name[0]) return NULL;
    n = (int)XVector_size_base((const XContainer*)self->m_resources);
    for (i = 0; i < n; ++i) {
        const XTDResource* res = (const XTDResource*)XVector_at_base(
            self->m_resources, (int64_t)i);
        const char* rn = (res && res->name) ? XString_toUtf8(res->name) : NULL;
        if (res && rn && XStrcmp(rn, name) == 0) {
            if (res->image) {
                if (outIsImage) *outIsImage = true;
                return (const void*)res->image;
            }
            return res->text ? (const void*)XString_toUtf8(res->text) : NULL;
        }
    }
    return NULL;
}

/* ==================== 加载缓存（B5，对标 Qt d->cachedResources） ====================
 * 与按名资源表（m_resources，addResource 的登记表，同为 XVector、无上限）
 * **分立**的缓存：
 * loadResource 的读盘/抓取/解码结果只落这里，条目无上限（Qt 的
 * cachedResources 是 QMap，同样无上限）。容器用框架 XVector（值元素 +
 * DataDeinit 回调逐条释放载荷），不手写动态数组（铁律「框架有的绝不
 * 手搓」；同文件 m_formatPool 同款）。缓存键是**按 baseUrl 解析后的 URL**
 * （Qt qtextdocument.cpp:2154 的 `d->baseUrl.resolved(name)`）。
 * 生命周期：clear() 清空（Qt qtextdocument_p.cpp:239）；析构整体释放；
 * clone 不拷贝（Qt clone 同，qtextdocument.cpp:348）；
 * addResource 传 NULL 移除登记项**不动本表**（2026-11-26 对齐 Qt：无效
 * 登记项在 resources.value 判无效后继续查 cachedResources）。 */

/** @brief 释放单个加载缓存条目载荷（不移动数组）。 */
static void xtd_loadCacheEntryClear(XTDLoadCacheEntry* e)
{
    if (!e) return;
    if (e->url) {
        XClassDelete(e->url);
        e->url = NULL;
    }
    if (e->image) {
        XClassDelete((XClass*)e->image);
        e->image = NULL;
    }
    if (e->text) {
        XClassDelete((XClass*)e->text);
        e->text = NULL;
    }
    if (e->rawBytes) {
        XFree_System(e->rawBytes);
        e->rawBytes = NULL;
    }
    e->rawSize = 0;
    e->type = 0;
}

/** @brief XVector 元素析构回调（容器 clear/remove/析构时逐条调用）。 */
static void xtd_loadCacheElemDeinit(void* p)
{
    xtd_loadCacheEntryClear((XTDLoadCacheEntry*)p);
}

/** @brief 惰性建缓存容器（元素 = XTDLoadCacheEntry 值；useCow=false——
 *         元素含堆资源，禁止共享块）。
 *  @note 只注册 DataDeinit，**不注册 DataCopy/DataMove**：缓存容器只在
 *        本层用 push_back（无 CreatMethod ⇒ memcpy 转移语义）/remove/clear，
 *        从不 create_copy 或 push_move；若注册 copy 回调，push 会先深拷贝
 *        一份、局部值再无人释放（B5 返工实测每插入一条漏 160~336 字节）。
 *        DataDeinit 在 remove/clear/析构三路都会调用，载荷释放完整。 */
static XVector* xtd_loadCacheEnsure(XTextDocument* self)
{
    if (!self) return NULL;
    if (self->m_loadCache) return self->m_loadCache;
    self->m_loadCache = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                          sizeof(XTDLoadCacheEntry), false);
    if (!self->m_loadCache) return NULL;
    XContainerSetDataDeinitMethod(self->m_loadCache,
                                  xtd_loadCacheElemDeinit);
    return self->m_loadCache;
}

/** @brief 清空加载缓存条目（容器与容量保留——clear 后同 URL 重读但免重建；
 *         析构走 xtd_loadCacheFree 一并释放容器）。 */
static void xtd_loadCacheClear(XTextDocument* self)
{
    if (!self || !self->m_loadCache) return;
    XVector_clear_base((XContainer*)self->m_loadCache);
}

/** @brief 释放加载缓存全部载荷与容器（析构专用）。 */
static void xtd_loadCacheFree(XTextDocument* self)
{
    if (!self || !self->m_loadCache) return;
    /* 堆容器：析构（逐条 DataDeinit）+ free。 */
    XClassDelete((XClass*)self->m_loadCache);
    self->m_loadCache = NULL;
}

/** @brief 查加载缓存条目（借用视图；同 type+url 第一条）。
 *  @return 条目指针（只读借用）；未命中 NULL。 */
static const XTDLoadCacheEntry* xtd_loadCacheFind(const XTextDocument* self,
                                                  int type, const char* name)
{
    int i;
    int n;
    if (!self || !self->m_loadCache || !name || !name[0]) return NULL;
    n = (int)XVector_size_base((const XContainer*)self->m_loadCache);
    for (i = 0; i < n; ++i) {
        const XTDLoadCacheEntry* e =
            (const XTDLoadCacheEntry*)XVector_at_base(self->m_loadCache, i);
        const char* eu = (e && e->url) ? XString_toUtf8(e->url) : NULL;
        if (e && e->type == type && eu && XStrcmp(eu, name) == 0)
            return e;
    }
    return NULL;
}

/** @brief 按解析后 URL 查加载缓存（**忽略 type**；resource() 的缓存步）。
 *  @details 对标 Qt `d->cachedResources.value(url)`（qtextdocument.cpp:2155；
 *           容器是 `QMap<QUrl, QVariant>`，qtextdocument_p.h:337）——Qt 的
 *           缓存键只有 URL，resource() 的缓存步与查询 type 无关。
 *           本层缓存条目仍按 (type,url) 分立存放（B5 登记差异：loadResource
 *           的二次加载判据需要 type），故本入口取**同 URL 的第一条**；
 *           Qt 侧同 URL 只有一条（后写覆盖）。
 *  @return 条目指针（只读借用）；未命中 NULL。 */
static const XTDLoadCacheEntry* xtd_loadCacheFindUrl(const XTextDocument* self,
                                                    const char* name)
{
    int i;
    int n;
    if (!self || !self->m_loadCache || !name || !name[0]) return NULL;
    n = (int)XVector_size_base((const XContainer*)self->m_loadCache);
    for (i = 0; i < n; ++i) {
        const XTDLoadCacheEntry* e =
            (const XTDLoadCacheEntry*)XVector_at_base(self->m_loadCache, i);
        const char* eu = (e && e->url) ? XString_toUtf8(e->url) : NULL;
        if (e && eu && XStrcmp(eu, name) == 0)
            return e;
    }
    return NULL;
}

/** @brief 在加载缓存追加一个条目（type+url 已设；载荷字段留空）。
 *  @return 条目指针（可写借用，下一次容器变动作废）；建容器/分配失败
 *          返回 NULL（该条不缓存，同 URL 会重试加载——与 Qt 缓存写入
 *          失败降级口径一致）。
 *  @note url 先建在局部值里，push 成功后所有权随元素转移；push 失败时
 *        局部值仍需自行释放（不半途）。 */
static XTDLoadCacheEntry* xtd_loadCacheAppend(XTextDocument* self, int type,
                                              const char* name)
{
    XVector* vec;
    XTDLoadCacheEntry entry;
    int64_t idx;
    if (!self || !name || !name[0]) return NULL;
    vec = xtd_loadCacheEnsure(self);
    if (!vec) return NULL;
    XMemset(&entry, 0, sizeof(entry));
    entry.type = type;
    entry.url = XString_create_utf8(name);
    if (!entry.url) return NULL;
    /* push_back_1 无 CreatMethod ⇒ memcpy 取值：所有权转给容器元素，
     * 局部 entry 不再清理（浅转语义）；失败则就地释放。 */
    if (!XVector_push_back_1_base(vec, &entry)) {
        xtd_loadCacheEntryClear(&entry);
        return NULL;
    }
    idx = (int64_t)XVector_size_base((const XContainer*)vec) - 1;
    return (XTDLoadCacheEntry*)XVector_at_base(vec, idx);
}

/** @brief 从加载缓存移除同 type+name 条目（未命中无操作）。
 *  @note XVector_remove_base 会先调元素 DataDeinit 再左移尾部，载荷
 *        由回调释放，调用方无需手动清。 */
static void xtd_loadCacheRemove(XTextDocument* self, int type,
                                const char* name)
{
    int i;
    int n;
    if (!self || !self->m_loadCache || !name || !name[0]) return;
    n = (int)XVector_size_base((const XContainer*)self->m_loadCache);
    for (i = 0; i < n; ++i) {
        const XTDLoadCacheEntry* e =
            (const XTDLoadCacheEntry*)XVector_at_base(self->m_loadCache, i);
        const char* eu = (e && e->url) ? XString_toUtf8(e->url) : NULL;
        if (e && e->type == type && eu && XStrcmp(eu, name) == 0) {
            XVector_remove_base(self->m_loadCache, i, 1);
            return;
        }
    }
}

/** @brief 写入一条「已尝试但解码失败」备忘录（对标 Qt 在
 *         qtextdocument.cpp:2334-2352 无条件 cachedResources.insert：
 *         解码失败时缓存的就是那份非空原始 QByteArray）。
 *  @details image/text 皆留空 ⇒ loadResource/resource 查询仍判未命中
 *           （占位），但同 URL 不再重复加载。
 *  @return 成功缓存返回 true；分配失败/载荷为空返回 false（此时同 URL
 *          会重试加载——与无缓存口径一致）。 */
static bool xtd_loadCacheStoreMemo(XTextDocument* self, int type,
                                   const char* name, const uint8_t* data,
                                   int size)
{
    XTDLoadCacheEntry* slot;
    if (!self || !name || !name[0] || !data || size <= 0) return false;
    slot = xtd_loadCacheAppend(self, type, name);
    if (!slot) return false;
    slot->rawBytes = (uint8_t*)XMalloc_System((size_t)size);
    if (!slot->rawBytes) {
        xtd_loadCacheDropLast(self); /* 按「未缓存」撤回（走 DataDeinit）。 */
        return false;
    }
    XMemcpy(slot->rawBytes, data, (size_t)size);
    slot->rawSize = size;
    return true;
}

int XTextDocument_loadCacheCount(const XTextDocument* self)
{
    if (!self || !self->m_loadCache) return 0;
    return (int)XVector_size_base((const XContainer*)self->m_loadCache);
}

/** @brief 取缓存条目的文本借用视图（**命中/缺失可区分**）。
 *  @details 文本载荷可能为空（例如 data: 载荷首字节是 NUL，XString 按
 *           UTF-8 转出来是空串；`XString_toUtf8` 对空串返回 NULL）。
 *           此时返回**静态空串**而不是 NULL——条目确实存在、载荷确实
 *           取到了，Qt 侧对应的是非空 QByteArray（探针
 *           `data:text/plain,%00abc,def` 返回 8 字节）；若返回 NULL 会与
 *           「缺资源」混淆（B5 复核项）。C 串视图无法表达内嵌 NUL 之后
 *           的内容（既有口径：按首个 NUL 截断）。
 *  @return 借用文本；条目无文本载荷返回 NULL。 */
static const char* xtd_loadCacheTextBorrow(const XTDLoadCacheEntry* e)
{
    const char* text;
    if (!e || !e->text) return NULL;
    text = XString_toUtf8(e->text);
    return text ? text : "";
}

/** @brief 仅问资源提供者链（文档级 → 进程级默认；借用视图）。
 *  @details 对标 QTextDocument::resource 的回落段（qtextdocument.cpp:
 *           2156-2165）：文档级存在时**不再问**默认级（哪怕回 NULL）。
 *
 *           [B25-② 2026-11-21] 进程级默认者改走**公开只读入口**
 *           `XTextDocument_defaultResourceProvider`（XTextDocument.h:1243，
 *           对标 Qt 的 static `defaultResourceProvider()`）——此前这里
 *           直读静态变量 `s_defaultResourceProvider`，公开 API 生产
 *           零消费（只有测试在读）。取值语义不变（同一进程级单例），
 *           但「查询入口」成为唯一事实源：设置器
 *           `XTextDocument_setDefaultResourceProvider` 写、公开 getter
 *           读、生产回落段也读，三处同源。 */
static const void* xtd_resourceAskProvider(const XTextDocument* self,
                                           int type, const char* name)
{
    if (!self || !name || !name[0]) return NULL;
    if (self->m_resourceProvider) {
        return self->m_resourceProvider(self->m_resourceProviderUserData,
                                        type, name);
    }
    {
        void* userData = NULL;
        XTDResourceProviderFunc provider =
            XTextDocument_defaultResourceProvider(&userData);
        if (provider)
            return provider(userData, type, name);
    }
    return NULL;
}

const void* XTextDocument_resource(const XTextDocument* self, int type,
                                   const char* name)
{
    const void* hit;
    char* key = NULL;
    const char* useName;
    if (!self || !name || !name[0]) return NULL;
    /* 查询键按 baseUrl 解析（对标 Qt `d->baseUrl.resolved(name)`，
     * qtextdocument.cpp:2154——Qt 的 resource() 先解析再查两张表）。 */
    key = xtd_urlResolveKey(self, name);
    useName = key ? key : name;
    /* ① 按名资源表（addResource 登记项）：**只按 URL 命中，type 不参与**
     *    （Qt 的 resources 是 `QMap<QUrl, QVariant>`，addResource 的 type
     *    是 Q_UNUSED，qtextdocument.cpp:2189-2194 / :2155）。
     *    注意**登记键是 name 原值**（Qt 的 insert 存原值），本处传的是
     *    baseUrl 解析键 ⇒ 带 baseUrl 时相对名登记项查不到，绝对 URL 登记
     *    项在解析后相等时命中（qtextdocument.cpp:2154 对齐）。 */
    hit = xtd_resourceFindTable(self, useName, NULL);
    if (!hit) {
        /* [B5] 加载缓存命中（对标 Qt resource() 的第二步：
         * d->cachedResources，qtextdocument.cpp:2155-2157）。与表同口径：
         * **只按 URL 命中**（Qt 缓存键只有 URL，qtextdocument_p.h:337）——
         * 查询 type 不回退匹配。命中形态由条目载荷本身决定（Qt 回的是
         * 存进去的 QVariant）：图像非空回图像，否则回文本。
         * 注意 cachedResources 里「已尝试但解码失败」的条目（image/text
         * 皆空、仅 rawBytes 备忘录）在此判未命中 ⇒ 继续回落 provider。 */
        const XTDLoadCacheEntry* cached =
            xtd_loadCacheFindUrl(self, useName);
        if (cached) {
            if (cached->image)
                hit = (const void*)cached->image;
            else
                hit = (const void*)xtd_loadCacheTextBorrow(cached);
        }
    }
    if (!hit) {
        /* 查表未命中 ⇒ 回落资源提供者（对标 QTextDocument::resource，
           qtextdocument.cpp:2156-2165）：
           `if (d->resourceProvider) r = d->resourceProvider(url);
            else if (auto defaultProvider = defaultResourceProvider()) ...`
           ——文档级提供者存在时**不再问**进程级默认提供者（哪怕它回了
           空值）；只有本文档没设提供者才落到默认提供者。提供者返回的
           镜像/文本只是**借用**视图：不写入资源表、不转移所有权
           （见 XTDResourceProviderFunc）。 */
        hit = xtd_resourceAskProvider(self, type, useName);
    }
    if (key) XFree_System(key);
    return hit;
}

/* ==================== 资源提供者（对标 resourceProvider 族） ==================== */

XTDResourceProviderFunc XTextDocument_resourceProvider(
    const XTextDocument* self, void** outUserData)
{
    if (outUserData) *outUserData = NULL;
    if (!self || !self->m_resourceProvider) return NULL;
    if (outUserData) *outUserData = self->m_resourceProviderUserData;
    return self->m_resourceProvider;
}

void XTextDocument_setResourceProvider(XTextDocument* self,
                                       XTDResourceProviderFunc provider,
                                       void* userData)
{
    if (!self) return;
    /* Qt 的 setResourceProvider 同值不重设；C 侧以函数指针+userData 对
       比较（同值早退避免无意义的状态变更；本属性无 NOTIFY 信号）。 */
    if (self->m_resourceProvider == provider &&
        self->m_resourceProviderUserData == userData)
        return;
    self->m_resourceProvider = provider;
    self->m_resourceProviderUserData = userData;
}

XTDResourceProviderFunc XTextDocument_defaultResourceProvider(
    void** outUserData)
{
    if (outUserData) *outUserData = s_defaultResourceProviderUserData;
    return s_defaultResourceProvider;
}

void XTextDocument_setDefaultResourceProvider(XTDResourceProviderFunc provider,
                                              void* userData)
{
    s_defaultResourceProvider = provider;
    s_defaultResourceProviderUserData = userData;
}

/* ==================== 文档级资源加载（对标 QTextDocument::loadResource） ==================== */

/** @brief 资源文件读取上限（512 MiB；Qt 的 QFile::readAll **无业务上限**，
 *         仅受 QByteArray::maxSize() 约束——qtextbrowser.cpp:1146 的
 *         `data = f.readAll()`、qtextdocument.cpp:2328 的 `r = f.readAll()`、
 *         qiodevice.cpp:1226-1271 的 readAll 唯一 guard 是 maxSize()，其值
 *         = MaxAllocSize(=qsizetype max≈2^63)-头开销，属「先撑爆内存才会
 *         撞」的理论上限，不是 4 MiB 级别的业务限制）。旧版此值 4 MiB 是
 *         X 自加偏差（Qt 无此限制），现提高到 512 MiB 对齐 Qt「可读大资源」
 *         语义。仍保留有界护栏：本层载荷长度以 int 计（*outSize），512 MiB
 *         远小于 INT_MAX，既避免整数溢出也防止单文件把内存撑爆；
 *         与 XTextBrowser 的 XTB_RESOURCE_MAX_BYTES 同口径。 */
#define XTD_RESOURCE_MAX_BYTES (512u * 1024u * 1024u)

#if XDEVICE_ON && XDEVICE_FILE_ON

/** @brief 读取整个文件为堆字节块（调用方 XFree_System(data)）。
 *  @return 读满且非空返回 true；不可读/空/超限返回 false。 */
static bool xtd_readFileBytes(const char* path, uint8_t** outData,
                              int* outSize)
{
    XDeviceOpenOptions options;
    XString* target;
    XFd fd;
    int err = 0;
    int64_t size;
    int64_t got = 0;
    uint8_t* buf;
    if (outData) *outData = NULL;
    if (outSize) *outSize = 0;
    if (!path || !path[0] || !outData || !outSize) return false;
    target = XString_create_utf8(path);
    if (!target) return false;
    XMemset(&options, 0, sizeof(options));
    options.m_openMode = (uint32_t)XIODevice_ReadOnly;
    options.m_target = target;
    fd = XDevice_open(XDeviceType_File, &options, &err);
    XClassDelete((XClass*)target);
    if (fd == XFD_INVALID) return false;
    size = XDevice_seek(fd, 0, XDeviceSeekWhence_End);
    if (size <= 0 || (uint64_t)size > (uint64_t)XTD_RESOURCE_MAX_BYTES ||
        XDevice_seek(fd, 0, XDeviceSeekWhence_Begin) < 0) {
        XDevice_close(fd);
        return false;
    }
    buf = (uint8_t*)XMalloc_System((size_t)size + 1);
    if (!buf) {
        XDevice_close(fd);
        return false;
    }
    while (got < size) {
        int64_t n = XDevice_read(fd, buf + got, size - got);
        if (n <= 0) break;
        got += n;
    }
    XDevice_close(fd);
    if (got <= 0) {
        XFree_System(buf);
        return false;
    }
    buf[got] = 0;
    *outData = buf;
    *outSize = (int)got;
    return true;
}

#endif /* XDEVICE_ON && XDEVICE_FILE_ON —— 仅文件读取依赖设备；
        * 下列纯字符串辅助（UTF-8 拷贝/路径判定/scheme/目录前缀/
        * URL 键解析）与设备无关，供缓存键归一化共用。 */

/** @brief 堆拷贝 UTF-8 串（调用方 XFree_System）。 */
static char* xtd_cloneUtf8(const char* text)
{
    size_t len;
    char* copy;
    if (!text) return NULL;
    len = XStrlen(text);
    copy = (char*)XMalloc_System(len + 1);
    if (!copy) return NULL;
    XMemcpy(copy, text, len + 1);
    return copy;
}

/** @brief 判断路径是否绝对（POSIX '/' 与 Windows 盘符/UNC）。 */
static bool xtd_pathIsAbsolute(const char* path)
{
    if (!path || !path[0]) return false;
    if (path[0] == '/' || path[0] == '\\') return true;
    if (((path[0] >= 'A' && path[0] <= 'Z') ||
         (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':')
        return true;
    return false;
}

/** @brief 小写化后比较「://」前 scheme 是否为 file。
 *  @return 1=file scheme（out 指向 scheme 之后的路径）；0=其它 scheme
 *          （http/https/data/…，本地文件加载一律不认）；-1=无 scheme
 *          （纯路径，out 指向原串）。 */
static int xtd_urlScheme(const char* url, const char** out)
{
    const char* p = url;
    if (out) *out = url;
    if (!url) return -1;
    while (*p) {
        if (*p == ':') {
            if (p[1] == '/' && p[2] == '/') {
                size_t len = (size_t)(p - url);
                if (len == 4 &&
                    (url[0] == 'f' || url[0] == 'F') &&
                    (url[1] == 'i' || url[1] == 'I') &&
                    (url[2] == 'l' || url[2] == 'L') &&
                    (url[3] == 'e' || url[3] == 'E')) {
                    const char* rest = p + 3; /* 跳过 "://" */
                    /* file://localhost/… 的 localhost 视同省略。 */
                    if (XStrncmp(rest, "localhost/", 10) == 0) rest += 9;
                    if (out) *out = rest;
                    return 1;
                }
                return 0;
            }
            return -1; /* 盘符 ':' 或无 "//"：按纯路径处理。 */
        }
        if (*p == '/' || *p == '\\') break;
        ++p;
    }
    return -1;
}

/** @brief 按 QUrl::resolved 的口径求 baseUrl 的「目录前缀」。
 *  @details Qt 6.8 `QUrl("X").resolved(relative)` 对相对名的合并规则
 *           （本机 Qt 6.8.0 探针实测）：
 *           - base 以 '/' 结尾 ⇒ 当目录，直接拼：`/tmp/` + `x.png` =
 *             `/tmp/x.png`；
 *           - base 不以 '/' 结尾 ⇒ 当**文件**，先去掉最后一段再拼：
 *             `/tmp` + `x.png` = `/x.png`、`file:///tmp/doc.md` + `x.png` =
 *             `file:///tmp/x.png`（去文件名）、`docs` + `x.png` = `x.png`。
 *  @param basePath 已剥 scheme 的 base 路径（非空）。
 *  @param outCap 输出缓冲容量（须 > 0）。
 *  @return 写入缓冲的目录前缀长度（可能为 0，表示「无目录」）。 */
static size_t xtd_baseDirPrefix(const char* basePath, char* out, size_t outCap)
{
    size_t blen;
    size_t cut;
    if (!basePath || !out || outCap == 0) return 0;
    blen = XStrlen(basePath);
    if (blen > 0 && (basePath[blen - 1] == '/' || basePath[blen - 1] == '\\'))
        cut = blen; /* 目录型 base：原样保留（含尾斜杠）。 */
    else {
        /* 文件型 base：截到最后一个路径分隔符（含该分隔符）。 */
        const char* slash = XStrrchr(basePath, '/');
        const char* backslash = XStrrchr(basePath, '\\');
        if (backslash && (!slash || backslash > slash)) slash = backslash;
        cut = slash ? (size_t)(slash - basePath) + 1 : 0;
    }
    if (cut >= outCap) cut = outCap - 1;
    if (cut > 0) XMemcpy(out, basePath, cut);
    out[cut] = '\0';
    return cut;
}

/** @brief 判断名字是否带 URL scheme（`scheme:` 形式；盘符 `C:` 不算）。
 *  @details RFC 3986 scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." )。
 *           QUrl 的 scheme() 同规则且小写归一；单字母 + `:` 后接 `/`/`\`
 *           按 Windows 盘符当纯路径（Qt 在非 Windows 上会当 scheme，但本
 *           层路径口径已按盘符处理，见 xtd_pathIsAbsolute）。
 *  @return 带 scheme 返回 true。 */
static bool xtd_nameHasScheme(const char* s)
{
    const char* p;
    if (!s || !s[0]) return false;
    if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')))
        return false;
    p = s + 1;
    while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
           (*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.')
        ++p;
    if (*p != ':') return false;
    if ((p - s) == 1 && (p[1] == '/' || p[1] == '\\')) return false; /* 盘符。 */
    return true;
}

/** @brief 求资源缓存键：相对名按本文档 baseUrl 解析（对标 Qt
 *         `d->baseUrl.resolved(name)`，qtextdocument.cpp:2154）。
 *  @details 口径（本机 Qt 6.8.0 探针逐条实测 QUrl::resolved）：
 *           - 名字自带 scheme 或为无 scheme 绝对路径 ⇒ 原样作键；
 *             （Qt 对无 scheme 的绝对路径会继承 base 的 scheme：
 *             `file:///tmp/a/ + /x.png` = `file:///x.png`；本层不继承——
 *             同一文件用 `/x.png` 与 `file:///x.png` 引用会各占一条缓存，
 *             只多一条、不会错误命中，差异已登记在 openNotes）；
 *           - base 为空 ⇒ 原样作键（QUrl 空 base 的 resolved 返回相对名）；
 *           - base 带 scheme（`file:///tmp/a/`、`http://h/d/`）⇒
 *             scheme 前缀（含 `://`）原样保留，路径部分按「目录型 base
 *             直接拼、文件型 base 去末段」求前缀后接名字；
 *           - base 不带 scheme（`/tmp/a/`、`docs`）⇒ 同上规则只作用于路径
 *             （`/tmp/a/ + x.png` = `/tmp/a/x.png`；`docs + x.png` =
 *             `x.png`——Qt 探针：无斜杠的相对 base 当文件，文件名被丢弃）。
 *  @param self 目标文档（取 m_baseUrl；可 NULL）。
 *  @param name 资源名（非 NULL）。
 *  @return 堆键串（调用方 XFree_System）；分配失败返回 NULL（调用方回落
 *          原始 name，不崩、不缓存错误键）。
 *  @note 与 Qt 的另一处已知差异：Qt 对 base 与相对名的合并还会处理
 *        `?query`/`#fragment` 与 `..` 归一；本层按字面拼接（路径段归一
 *        在文件系统打开时由 OS 语义兜底）。 */
static char* xtd_urlResolveKey(const XTextDocument* self, const char* name)
{
    const char* base;
    size_t schemeLen = 0;
    size_t blen;
    size_t plen;
    size_t cut;
    char* out;
    if (!name) return NULL;
    if (!name[0]) return xtd_cloneUtf8(name);
    if (xtd_nameHasScheme(name)) return xtd_cloneUtf8(name);
    if (xtd_pathIsAbsolute(name)) return xtd_cloneUtf8(name);
    base = (self && self->m_baseUrl) ? XString_toUtf8(self->m_baseUrl) : NULL;
    if (!base || !base[0]) return xtd_cloneUtf8(name);
    /* base 的 scheme 前缀（"xxx://" 或 "xxx:"；后者如 data: 不常见，按
     * 「冒号后整体进路径」处理，与 QUrl 探针 `data:text/plain,x + x.png`
     * = `data:text/x.png` 同构）。 */
    {
        const char* p = base;
        if (((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) {
            ++p;
            while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                   (*p >= '0' && *p <= '9') || *p == '+' || *p == '-' ||
                   *p == '.')
                ++p;
            if (*p == ':') {
                schemeLen = (size_t)(p - base) + 1;
                if (p[1] == '/' && p[2] == '/') schemeLen += 2;
            }
        }
    }
    blen = XStrlen(base + schemeLen);
    plen = XStrlen(name);
    out = (char*)XMalloc_System(schemeLen + blen + plen + 2);
    if (!out) return NULL;
    if (schemeLen > 0) XMemcpy(out, base, schemeLen);
    /* 目录前缀只对「路径部分」求（scheme:// 之后）。 */
    cut = xtd_baseDirPrefix(base + schemeLen, out + schemeLen, blen + 1);
    XMemcpy(out + schemeLen + cut, name, plen + 1);
    return out;
}

#if XDEVICE_ON && XDEVICE_FILE_ON

/** @brief 把资源 URL 解析成本地候选路径（堆串，调用方 XFree_System）。
 *  @details 只认 file:// 与纯路径；其它 scheme 返回 NULL（Qt 的
 *           loadResource 文件分支同样不处理远程 URL，远程由抓取回调/
 *           provider 承担）。
 *  @param self 目标文档（取 baseUrl 解析相对路径；可 NULL）。
 *  @param url 资源名。
 *  @param alreadyResolved true = url 已是 xtd_urlResolveKey 的解析结果，
 *         **不再**拼一次 baseUrl（否则 `docs/` + `x.png` 解析成
 *         `docs/x.png` 后被二次拼接成 `docs/docs/x.png`）。
 *  @return 候选路径；非本地可解析返回 NULL。 */
static char* xtd_resolveLocalPath(const XTextDocument* self, const char* url,
                                  bool alreadyResolved)
{
    const char* path = NULL;
    if (!url || !url[0]) return NULL;
    if (xtd_urlScheme(url, &path) == 0) return NULL; /* 远程 scheme 不落本地。 */
    if (!path || !path[0]) return NULL;
    if (xtd_pathIsAbsolute(path)) return xtd_cloneUtf8(path);
    if (alreadyResolved) return xtd_cloneUtf8(path);
    /* 相对路径：先按 baseUrl 的目录解析（Qt：name 相对时以 baseUrl 解，
     * qtextdocument.cpp:2306-2327 的合并口径 + QUrl::resolved 的去文件名
     * 规则，见 xtd_baseDirPrefix），baseUrl 为空则按 **文档 URL** 解析
     * ——Qt 的 loadResource 以 `d->url` 作相对基准（qtextdocument.cpp:2304
     * `QUrl currentURL = d->url;`），而 `d->url` 正是 setMetaInformation
     * (DocumentUrl) 写入的那个值 ⇒ 本库此前只看 baseUrl ⇒
     * setMetaInformation(DocumentUrl) 写了从不读（死开关）。baseUrl 与
     * 文档 URL 都为空时按 CWD（同 Qt 的 last-resort）。 */
    if (self) {
        const XString* baseStr = self->m_baseUrl ? self->m_baseUrl
                                                  : self->m_url;
        const char* base = baseStr ? XString_toUtf8(baseStr) : NULL;
        const char* basePath = NULL;
        if (base && base[0] && xtd_urlScheme(base, &basePath) != 0 &&
            basePath && basePath[0]) {
            size_t blen = XStrlen(basePath);
            size_t plen = XStrlen(path);
            char* joined = (char*)XMalloc_System(blen + plen + 2);
            if (joined) {
                size_t cut = xtd_baseDirPrefix(basePath, joined,
                                              blen + plen + 2);
                XMemcpy(joined + cut, path, plen + 1);
                return joined;
            }
        }
    }
    return xtd_cloneUtf8(path);
}

#endif /* XDEVICE_ON && XDEVICE_FILE_ON */

/* ---- data: URL 解码（B5；对标 Qt qdataurl.cpp qDecodeDataUrl + ----
 * ---- qtextdocument.cpp:2291-2299 的 data: 分支） ---------------------- */

/** @brief ASCII hex 值（0-15；非法 -1）。 */
static int xtd_hexVal(uint8_t c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/** @brief ASCII 空白判定（data: 头段 trim / base64 预剥离共用）。
 *  @note  对齐 Qt QByteArray::trimmed 的字符集（空格/制表/回车/换行/
 *         换页/纵向制表）。 */
static bool xtd_isWs(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '\f' || c == '\v';
}

/** @brief 判断是否 data: URL（scheme 大小写不敏感；**host 非空**的
 *         data://host/… 不接受——Qt qdataurl.cpp:20 的判据是
 *         `!uri.host().isEmpty()`，空 host 的 `data:///x` 仍受理）。
 *  @details 带 `//` 时按 QUrl 的 authority 口径取 host：`//` 之后到下一个
 *           `/`、`?`、`#` 或串尾之间那段；为空即「空 host」（`data:///x`）
 *           ⇒ 受理，*out 跳过 `//` 指向路径段（Qt 侧 `url(RemoveScheme)`
 *           会把这段当 data 串，逗号切分只看载荷，多出的前导 `/` 不影响）。
 *  @return 1=data: URL（*out 指向冒号之后的载荷段）；0=其它 scheme 或
 *          带 host 的 data URL；-1=无 scheme（纯路径）。 */
static int xtd_dataUrlSplit(const char* url, const char** out)
{
    const char* p = url;
    if (out) *out = url;
    if (!url) return -1;
    while (*p) {
        if (*p == ':') {
            /* scheme 长度必为 4 且逐字符大小写不敏感等于 "data"（QUrl 的
             * scheme() 本身已小写归一，等价大小写不敏感比较）。 */
            if ((size_t)(p - url) == 4 &&
                (url[0] == 'd' || url[0] == 'D') &&
                (url[1] == 'a' || url[1] == 'A') &&
                (url[2] == 't' || url[2] == 'T') &&
                (url[3] == 'a' || url[3] == 'A')) {
                const char* rest = p + 1;
                if (rest[0] == '/' && rest[1] == '/') {
                    const char* host = rest + 2;
                    const char* q = host;
                    while (*q && *q != '/' && *q != '?' && *q != '#') ++q;
                    if (q != host) return 0; /* host 非空：拒（qdataurl.cpp:20）。 */
                    rest = host;             /* 空 host（data:///x）：受理。 */
                }
                if (out) *out = rest;
                return 1;
            }
            return 0;
        }
        if (*p == '/' || *p == '\\') break; /* 先遇路径分隔 ⇒ 无 scheme。 */
        ++p;
    }
    return -1;
}

/** @brief percent 解码（data: URL 载荷段）。
 *  @details 语义对标 Qt q_fromPercentEncoding（qbytearray.cpp:4682-4713）
 *           的 `%XX` 分支，**不复用**框架 XByteArray_fromPercentEncoding：
 *           其实现带 '+'→' ' 的 form 语义（XByteArray.c fromPercentEncoding
 *           的 '+' 分支），而 Qt 原文 q_fromPercentEncoding **无 '+' 分支**、
 *           逐字节原样拷贝——data: 的 base64 载荷里 '+' 是字母表字符
 *           （值 62），经 form 语义解码会被毁掉。
 *           非法 % 序列（% 后不足两位或非 hex）按原样拷贝：Qt 6.4+
 *           percentDecoded 文档对非法输入「输出同样非法」，本层取可预期的
 *           原样拷贝（与框架 fromPercentEncoding 的非法分支同）。
 *  @param src 源字节（非 NULL）；len 字节数。
 *  @param out 输出缓冲（容量 ≥ len+1；解码只收缩不增长）。
 *  @param outLen 输出解码后长度（不含 '\0'）。 */
static void xtd_percentDecode(const char* src, size_t len,
                              char* out, size_t* outLen)
{
    size_t i = 0;
    size_t j = 0;
    if (!src || !out || !outLen) return;
    while (i < len) {
        char c = src[i];
        if (c == '%' && i + 2 < len) {
            int hi = xtd_hexVal((uint8_t)src[i + 1]);
            int lo = xtd_hexVal((uint8_t)src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out[j++] = (char)((hi << 4) | lo);
                i += 3;
                continue;
            }
        }
        out[j++] = c;
        ++i;
    }
    out[j] = '\0';
    *outLen = j;
}

/** @brief Base64 载荷解码（data: URL；复用框架 XBase64_decode）。
 *  @details 预处理两步（皆为「让框架解码器的长度口径成立」，不是重写
 *           解码器）：① 剥离 ASCII 空白（Qt 缺省
 *           `IgnoreBase64DecodingErrors`（qbytearray.h:78 的枚举；
 *           解码实现 fromBase64_helper 在 qbytearray.cpp:4457 起）的
 *           fromBase64 会跳过空白；markdown 目的地本身无空白，来源是
 *           percent 解码（如 %0A 换行）的空白由此覆盖）；② 长度补 '=' 到
 *           4 的倍数（RFC 4648 允许省略填充；XBase64_decoded_size 按
 *           「长度+填充」估长，不补齐则 2/3 字符尾组估长为 0）。
 *           解码本体 = 框架 XBase64_decode（严格档：非法字符 -3 整块判
 *           失败）。**与 Qt 有意差异**：Qt 缺省 IgnoreBase64DecodingErrors
 *           尽力解码（跳过非法字符），本层严格判失败——「非法 base64」的
 *           可观察结果两者一致（图像解码不出 ⇒ 缺资源占位、不崩），严格档
 *           还避免把半截损坏字节当真图渲染。
 *  @return 成功返回堆缓冲（调用方 XFree_System）+ *outSize；失败 NULL。 */
static uint8_t* xtd_base64Decode(const char* src, size_t len, int* outSize)
{
#if XBase64_ON
    char* clean = NULL;
    size_t clen = 0;
    size_t pad = 0;
    size_t i = 0;
    size_t decodedCap = 0;
    size_t decodedLen = 0;
    uint8_t* decoded = NULL;
    int rc = 0;
    if (!src || !outSize || len == 0) return NULL;
    *outSize = 0;
    clean = (char*)XMalloc_System(len + 4); /* 最多补 3 个 '=' 与 '\0'。 */
    if (!clean) return NULL;
    for (i = 0; i < len; ++i) {
        if (xtd_isWs(src[i])) continue;
        clean[clen++] = src[i];
    }
    /* 余 1 的长度不是合法 base64（4 基分组不可能余 1）；余 2/3 补填充。 */
    if (clen == 0 || (clen % 4) == 1) {
        XFree_System(clean);
        return NULL;
    }
    pad = (4 - (clen % 4)) % 4;
    for (i = 0; i < pad; ++i) clean[clen++] = '=';
    clean[clen] = '\0';
    decodedCap = XBase64_decoded_size(clean, clen);
    if (decodedCap == 0) {
        XFree_System(clean);
        return NULL;
    }
    decoded = (uint8_t*)XMalloc_System(decodedCap + 1);
    if (!decoded) {
        XFree_System(clean);
        return NULL;
    }
    decodedLen = decodedCap;
    rc = XBase64_decode(clean, clen, decoded, &decodedLen);
    XFree_System(clean);
    if (rc != 0 || decodedLen == 0) {
        XFree_System(decoded);
        return NULL;
    }
    decoded[decodedLen] = 0;
    *outSize = (int)decodedLen;
    return decoded;
#else
    /* XBase64_ON=0 的裁剪构型：无 Base64 解码器 ⇒ `;base64` 载荷按
     * 缺资源处理（非 base64 的 data: 载荷不受影响）。 */
    (void)src;
    (void)len;
    if (outSize) *outSize = 0;
    return NULL;
#endif
}

/** @brief 解码 data: URL 为载荷字节（B5；对标 Qt qDecodeDataUrl
 *         qdataurl.cpp:18-62 与 qtextdocument.cpp:2291-2299 的 data: 分支）。
 *  @details 口径（与 Qt 逐条对应）：
 *           - scheme 大小写不敏感等于 data（qdataurl.cpp:20 的
 *             `uri.scheme() != "data"`——QUrl scheme() 已小写归一）；
 *             **host 非空**的 `data://host/…` 不接受（同处
 *             `!uri.host().isEmpty()`）；空 host 的 `data:///x` 受理
 *             （见 xtd_dataUrlSplit）；
 *           - 冒号之后**整段**（含可能存在的 ?/#——qdataurl.cpp:26-30
 *             注释明言「现实里 data: URI 常带 ? 与 #」故取
 *             url(FullyEncoded|RemoveScheme) 全串而非 path）先 percent
 *             解码；
 *           - 首个 ',' 之前是 mime 头（trim），之后是载荷；**逗号查找按
 *             字节长度**（percent 解码可产出内嵌 NUL，Qt 侧是 QByteArray
 *             indexOf）；无 ',' ⇒ mime 缺省 text/plain;charset=US-ASCII、
 *             载荷空（qdataurl.cpp:23/35），空载荷按「缺资源」处理不缓存
 *             （Qt 侧空 QByteArray 交给图像解码同样失败）；
 *           - 头以 `;base64` 结尾（大小写不敏感）⇒ 载荷按 Base64 解码、
 *             头剥去该后缀（qdataurl.cpp:41-45；trim 先于后缀判定，同
 *             原文顺序）；
 *           - mime 头本身只用于剥离头段与识别 ;base64，**不改变解码
 *             路径**——loadResource 的图像/文本分支按 type 参数取（Qt
 *             原文 qtextdocument.cpp:2334-2345 即按 type 分支，
 *             qDecodeDataUrl 的 mimetype 出参在该路径无消费方）。
 *           XUrl 类不用于本解码：data: 载荷按 Qt 实现是**平串**（绕开
 *           path/query/fragment 结构，qdataurl.cpp:25-30 注释即为此），
 *           走 XUrl 会把 ? 后内容误切到 query 段。
 *  @return 成功返回堆字节块（调用方 XFree_System）+ *outSize；非 data:
 *          URL / 带 host / 空载荷 / base64 非法返回 NULL。 */
static uint8_t* xtd_decodeDataUrl(const char* url, int* outSize)
{
    const char* rest = NULL;
    char* decoded = NULL;
    size_t decodedLen = 0;
    const char* comma = NULL;
    const char* header = NULL;
    size_t headerLen = 0;
    const char* payload = NULL;
    size_t payloadLen = 0;
    bool isBase64 = false;
    uint8_t* result = NULL;
    if (!url || !url[0] || !outSize) return NULL;
    *outSize = 0;
    if (xtd_dataUrlSplit(url, &rest) != 1 || !rest || !rest[0]) return NULL;
    /* percent 解码全串（解码只收缩不增长，缓冲按源长分配）。 */
    decoded = (char*)XMalloc_System(XStrlen(rest) + 1);
    if (!decoded) return NULL;
    xtd_percentDecode(rest, XStrlen(rest), decoded, &decodedLen);
    /* 首个 ','——**按长度找，不走 XStrchr**：percent 解码可能产出内嵌
     * NUL（如 `%00`），NUL 结尾的搜索会在它处截断（Qt 侧是 QByteArray
     * 的 indexOf，天然按长度；探针 `data:text/plain,%00abc,def` 返回
     * 8 字节 `00 61 62 63 2C 64 65 66`）。 */
    {
        size_t ci = 0;
        while (ci < decodedLen && decoded[ci] != ',') ++ci;
        if (ci < decodedLen) comma = decoded + ci;
    }
    if (comma) {
        header = decoded;
        headerLen = (size_t)(comma - decoded);
        payload = comma + 1;
        payloadLen = decodedLen - headerLen - 1;
    } else {
        /* 无 ','：mime 缺省、载荷空（qdataurl.cpp:34-59 的 pos == -1
         * 分支——qDecodeDataUrl 仍返回 true，但载荷为空）。 */
        header = decoded;
        headerLen = decodedLen;
        payload = decoded + decodedLen;
        payloadLen = 0;
    }
    /* 头段两端 trim（QByteArray::trimmed 字符集；先于后缀判定）。 */
    while (headerLen > 0 && xtd_isWs(header[0])) { ++header; --headerLen; }
    while (headerLen > 0 && xtd_isWs(header[headerLen - 1])) --headerLen;
    /* `;base64` 后缀（大小写不敏感；qdataurl.cpp:41-45）。 */
    if (headerLen >= 7) {
        const char* tail = header + headerLen - 7;
        if (tail[0] == ';' &&
            (tail[1] == 'b' || tail[1] == 'B') &&
            (tail[2] == 'a' || tail[2] == 'A') &&
            (tail[3] == 's' || tail[3] == 'S') &&
            (tail[4] == 'e' || tail[4] == 'E') &&
            tail[5] == '6' && tail[6] == '4') {
            isBase64 = true;
            headerLen -= 7;
        }
    }
    /* mime 头到此已消费完毕（识别 ;base64 + 剥离头段）；头串本身不保存
     * ——loadResource 的解码路径按 type 参数取，见 @details。 */
    (void)header;
    (void)headerLen;
    if (payloadLen == 0) {
        XFree_System(decoded);
        return NULL;
    }
    if (isBase64) {
        result = xtd_base64Decode(payload, payloadLen, outSize);
    } else {
        /* 非 base64：载荷即原始字节（拷成堆块，统一释放口径）。 */
        result = (uint8_t*)XMalloc_System(payloadLen + 1);
        if (result) {
            XMemcpy(result, payload, payloadLen);
            result[payloadLen] = 0;
            *outSize = (int)payloadLen;
        }
    }
    XFree_System(decoded);
    return result;
}

/** @brief 撤回加载缓存末位条目（append 后载荷构造失败时用；走元素
 *         DataDeinit 释放已设载荷）。 */
static void xtd_loadCacheDropLast(XTextDocument* self)
{
    int n;
    if (!self || !self->m_loadCache) return;
    n = (int)XVector_size_base((const XContainer*)self->m_loadCache);
    if (n > 0) XVector_remove_base(self->m_loadCache, n - 1, 1);
}

/** @brief 把字节块解码并**缓存**进加载缓存，返回缓存载荷借用指针。
 *  @details 对标 QTextDocument::loadResource 的解码与缓存段
 *           （qtextdocument.cpp:2334-2352）：ImageResource 的字节交给
 *           图像解码（Qt 是 QPixmap/QImage::loadFromData，本层
 *           XImage_loadFromData 自动探测格式；解码路径按 **type 参数**
 *           取——Qt 原文即按 type 分支，data: 的 mime 不参与）；文本型
 *           按 UTF-8 转换。B5 起结果只写**独立的加载缓存**
 *           （XTDLoadCacheEntry，无上限），不再占用按名资源表。
 *           **缓存口径与 Qt 一致**：Qt 在 `!r.isNull()` 时无条件
 *           `cachedResources.insert(name, r)`——解码失败时 r 仍是那份
 *           非空 QByteArray，所以**坏字节也进缓存**（同一 URL 的
 *           loader/fetcher 只调一次，本机 Qt 6.8.0 探针实测 loader 计数
 *           为 1）。本层把坏字节存进缓存条目的 rawBytes 作备忘录，查询
 *           仍判未命中（image/text 皆 NULL）。
 *  @return 命中返回借用载荷；解码失败/分配失败返回 NULL。 */
static const void* xtd_resourceAcceptBytes(XTextDocument* self, int type,
                                           const char* name,
                                           const uint8_t* data, int size)
{
    XTDLoadCacheEntry* slot;
    const XTDLoadCacheEntry* found;
    if (!self || !name || !name[0] || !data || size <= 0) return NULL;
    /* 同 (type,url) 旧缓存条目先清（Qt QMap::insert 覆盖语义；正常流程
     * 在 loadResource 里已查过缓存，这里防御性覆盖）。 */
    xtd_loadCacheRemove(self, type, name);
    if (type == (int)XTDResourceType_ImageResource) {
        XImage image;
        XImage_init(&image);
        if (!XImage_loadFromData_2(&image, data, size, NULL)) {
            /* 解码失败 ⇒ 缺资源（查询判未命中），但原始字节照 Qt 口径
             * 入加载缓存当「已尝试」备忘录 ⇒ 同 URL 不再重复抓取/读文件。 */
            XClassDeinit((XClass*)&image);
            (void)xtd_loadCacheStoreMemo(self, type, name, data, size);
            return NULL;
        }
        /* 缓存条目深拷贝持有图像 ⇒ 局部图像可立即释放。 */
        slot = xtd_loadCacheAppend(self, type, name);
        if (slot) {
            slot->image = xtd_imageDeepCopy(&image);
            if (!slot->image) xtd_loadCacheDropLast(self); /* 不半途。 */
        }
        XClassDeinit((XClass*)&image);
        found = xtd_loadCacheFind(self, type, name);
        return found ? (const void*)found->image : NULL;
    }
    /* 文本型资源：按 UTF-8 长度口径转换入缓存（允许内嵌 NUL；借用视图
     * 经 C 串返回——含 NUL 的文本按首个 NUL 截断，与既有 XTextBrowser
     * 读文件口径一致）。 */
    {
        XString* text = XString_create_with_length_utf8((const char*)data,
                                                        (size_t)size);
        if (!text) return NULL;
        slot = xtd_loadCacheAppend(self, type, name);
        if (slot) {
            slot->text = text; /* 所有权转给缓存条目。 */
        } else {
            XClassDelete((XClass*)text);
        }
    }
    found = xtd_loadCacheFind(self, type, name);
    return (const void*)xtd_loadCacheTextBorrow(found);
}

/** @brief 内置本地文件加载（file:// 与相对/绝对路径；Qt 同分支）。
 *  @details url 是**已解析键**（XTextDocument_loadResource 已按 baseUrl
 *           归一，见 xtd_urlResolveKey），故路径解析不再拼 baseUrl。
 *  @return 命中（已缓存）返回借用载荷；不可读/解码失败返回 NULL。 */
static const void* xtd_loadFromLocalFile(XTextDocument* self, int type,
                                         const char* url)
{
#if XDEVICE_ON && XDEVICE_FILE_ON
    char* path;
    uint8_t* data = NULL;
    int size = 0;
    bool ok;
    const void* hit;
    if (!self) return NULL;
    path = xtd_resolveLocalPath(self, url, true);
    if (!path) return NULL;
    ok = xtd_readFileBytes(path, &data, &size);
    if (!ok) {
        /* baseUrl 拼出的候选不可读 ⇒ 回落「按 URL 原样读」（相对路径即
         * 按当前工作目录试；Qt 的 last-resort 同精神，
         * qtextdocument.cpp:2318-2326）。 */
        const char* raw = url;
        if (xtd_urlScheme(url, &raw) != 0 && raw && XStrcmp(raw, path) != 0)
            ok = xtd_readFileBytes(raw, &data, &size);
    }
    XFree_System(path);
    if (!ok) return NULL;
    hit = xtd_resourceAcceptBytes(self, type, url, data, size);
    XFree_System(data);
    return hit;
#else
    (void)self;
    (void)type;
    (void)url;
    return NULL;
#endif
}

const void* XTextDocument_loadResource(XTextDocument* self, int type,
                                       const char* url)
{
    const void* hit = NULL;
    const uint8_t* fetched = NULL;
    int fetchedSize = 0;
    const XTDLoadCacheEntry* cached;
    uint8_t* dataUrl = NULL;
    int dataUrlSize = 0;
    char* key = NULL;
    const char* useUrl;
    if (!self || !url || !url[0] ||
        type == (int)XTDResourceType_UnknownResource)
        return NULL;
    /* 缓存/加载键按 baseUrl 解析（对标 Qt `d->baseUrl.resolved(name)`，
     * qtextdocument.cpp:2154——Qt 的 resource() 先求解析后的 url 再查
     * resources/cachedResources，并把该 url 交给 loadResource；故本入口
     * 对表/缓存/provider/fetcher/data:/文件一律用解析键）。key 分配失败
     * 时回落原始 url（不做错误键缓存，可继续加载）。 */
    key = xtd_urlResolveKey(self, url);
    useUrl = key ? key : url;
    /* ① 按名资源表（addResource 登记项）：命中即返回（对标 Qt resource()
     *    先查 resources 再问 cachedResources）。表键只有 URL，addResource
     *    的 type 不参与匹配（qtextdocument.cpp:2155 / :2189-2194）。
     *    **登记键是 name 原值、本处传解析键**（2026-11-26 对齐 Qt 的
     *    addResource 存原值 / resource 查解析值）⇒ 带 baseUrl 时相对名
     *    登记项在此查不到（Qt 的 loadResource 也从不查 resources 表）。
     *    **形态守卫**：本入口的返回指针由 type 解释（ImageResource ⇒
     *    const XImage*），而同 URL 登记的可能是另一种形态（表里没有 type
     *    键）⇒ 形态不符按「表未命中」继续走缓存/加载，绝不把文本指针当
     *    图像返回（Qt 的 loadResource 根本不查 resources 表、载荷按 type
     *    解释，qtextdocument.cpp:2275-2352；X 先查表是既有扩展）。 */
    {
        bool tableIsImage = false;
        hit = xtd_resourceFindTable(self, useUrl, &tableIsImage);
        if (hit) {
            if ((type == (int)XTDResourceType_ImageResource) != tableIsImage)
                hit = NULL;
        }
    }
    if (hit) goto done;
    /* ①b 加载缓存（B5：对标 Qt d->cachedResources，与资源表分立、无上限）
     *     ——载荷命中返回借用；「已尝试但解码失败」的备忘录条目
     *     （image/text 皆空、rawBytes 非空）在此判缺资源并返回 NULL，
     *     两者都**不再触发**重抓/重读（qtextdocument.cpp:2334-2352 的
     *     insert 在解码失败后照样执行）。 */
    cached = xtd_loadCacheFind(self, type, useUrl);
    if (cached) {
        if (type == (int)XTDResourceType_ImageResource)
            hit = cached->image ? (const void*)cached->image : NULL;
        else
            hit = (const void*)xtd_loadCacheTextBorrow(cached);
        goto done;
    }
    /* ②/③ 资源提供者链（文档级 → 进程级默认，择一）：提供者载荷是
     *    借用视图，**不入缓存**（Qt：provider 结果不自动进缓存）。 */
    hit = xtd_resourceAskProvider(self, type, useUrl);
    if (hit) goto done;
    /* ④ 抓取回调（远程/自定义 scheme 的唯一通道；本框架无 HTTP 栈）。
     *    Qt 把解析后的 url 交给父对象 loader（qtextdocument.cpp:2279
     *    的 invoke 传 name 原值，而 resource() 调用 loadResource 时传的
     *    已是解析值），本层同：回调收到解析键。 */
    if (self->m_resourceFetcher) {
        bool got = self->m_resourceFetcher(self->m_resourceFetcherUserData,
                                           type, useUrl, &fetched,
                                           &fetchedSize);
        if (got && fetched && fetchedSize > 0) {
            /* 取到字节就**不再回落 data:/文件分支**（Qt：父对象 override
             * 返回的结果非空时不走内置读取，qtextdocument.cpp:2306 的
             * `r.isNull()` 判据）；解码失败时 acceptBytes 已按 Qt 口径把
             * 坏字节记成「已尝试」。 */
            hit = xtd_resourceAcceptBytes(self, type, useUrl, fetched,
                                          fetchedSize);
            goto done;
        }
    }
    /* ⑤ `data:` URL 解码（B5 新增；Qt 的 data: 分支在本地文件之前，
     *    qtextdocument.cpp:2291-2299）。解码得到原始字节后走与文件/抓取
     *    相同的「解码 + 写加载缓存」路径；失败按缺资源占位，不崩。 */
    dataUrl = xtd_decodeDataUrl(useUrl, &dataUrlSize);
    if (dataUrl) {
        hit = dataUrlSize > 0
                  ? xtd_resourceAcceptBytes(self, type, useUrl, dataUrl,
                                            dataUrlSize)
                  : NULL;
        XFree_System(dataUrl);
        goto done;
    }
    /* ⑥ 内置本地文件加载（file:// / 绝对 / 相对）。useUrl 已是解析键，
     *    文件分支不再二次拼 baseUrl（见 xtd_resolveLocalPath 的
     *    alreadyResolved 参数）。 */
    hit = xtd_loadFromLocalFile(self, type, useUrl);
done:
    if (key) XFree_System(key);
    return hit;
}

XTDResourceFetcherFunc XTextDocument_resourceFetcher(
    const XTextDocument* self, void** outUserData)
{
    if (outUserData) *outUserData = NULL;
    if (!self || !self->m_resourceFetcher) return NULL;
    if (outUserData) *outUserData = self->m_resourceFetcherUserData;
    return self->m_resourceFetcher;
}

void XTextDocument_setResourceFetcher(XTextDocument* self,
                                      XTDResourceFetcherFunc fetcher,
                                      void* userData)
{
    if (!self) return;
    /* 同值不重设（对齐 setResourceProvider 的早退口径）。 */
    if (self->m_resourceFetcher == fetcher &&
        self->m_resourceFetcherUserData == userData)
        return;
    self->m_resourceFetcher = fetcher;
    self->m_resourceFetcherUserData = userData;
}

/* ==================== 深拷贝（对标 clone） ==================== */

XTextDocument* XTextDocument_clone(const XTextDocument* self)
{
    XTextDocument* doc;
    int i;
    int j;
    if (!self) return NULL;
    doc = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!doc) return NULL;
    /* 块+片段深拷贝（含图片深拷贝与块级格式字段）。 */
    for (i = 0; i < self->m_blockCount; ++i) {
        const XTDBlock* src = &self->m_blocks[i];
        XTDBlock* dst;
        xtd_ensureCapacity(doc, i + 1);
        if (i >= doc->m_capacity) break; /* 扩容失败：截断。 */
        if (i >= doc->m_blockCount) doc->m_blockCount = i + 1;
        dst = &doc->m_blocks[i];
        XMemset(dst, 0, sizeof(XTDBlock));
        dst->alignment = src->alignment;
        dst->indentLevel = src->indentLevel;
        dst->isListItem = src->isListItem;
        dst->isOrdered = src->isOrdered;
        dst->listFresh = src->listFresh;
        /* 列表格式三属性随深拷贝继承（clone 必须逐字段同值）。 */
        dst->listStyleCode = src->listStyleCode;
        dst->listStartSet = src->listStartSet;
        dst->listSuffixParen = src->listSuffixParen;
        dst->listStart = src->listStart;
        /* B2 表格单元格位与行列号随 clone 继承。 */
        dst->isTable = src->isTable;
        dst->tableRow = src->tableRow;
        dst->tableCol = src->tableCol;
        /* [textdoc 2026-11-26] 水平线块标记随 clone 继承（Qt clone 复制块
           格式，BlockTrailingHorizontalRulerWidth 同带）。 */
        dst->isHorizontalRule = src->isHorizontalRule;
        dst->headingLevel = src->headingLevel;
        /* [B9/SP-04 2026-12-08] CSS 盒面三属性随 clone 继承（Qt clone 复制
           块格式，Block*Margin/LineHeight 同带）。 */
        dst->marginSetMask = src->marginSetMask;
        dst->paddingSetMask = src->paddingSetMask;
        dst->lineHeightType = src->lineHeightType;
        dst->lineHeightValue = src->lineHeightValue;
        XMemcpy(dst->margin, src->margin, sizeof(dst->margin));
        XMemcpy(dst->padding, src->padding, sizeof(dst->padding));
        if (src->blockFormat)
            dst->blockFormat = XString_create_copy(src->blockFormat);
        for (j = 0; j < src->fragmentCount; ++j) {
            const XTDFragment* sf = &src->fragments[j];
            XTDFragment* df = &dst->fragments[j];
            XMemset(df, 0, sizeof(XTDFragment));
            df->m_fmtPoolIndex = -1; /* 未入池哨兵；循环后统一重建 */
            xtd_formatAssign(&df->fmt, &sf->fmt);
            if (sf->text) df->text = XString_create_copy(sf->text);
            if (sf->imageName) df->imageName = XString_create_copy(sf->imageName);
            /* [textdoc 2026-11-26] 图片 alt/title 随片段深拷贝（Qt clone
               经 QTextFormat 属性表整体复制，ImageAltText/ImageTitle 同带）。 */
            if (sf->imageAltText)
                df->imageAltText = XString_create_copy(sf->imageAltText);
            if (sf->imageTitle)
                df->imageTitle = XString_create_copy(sf->imageTitle);
            if (sf->image) df->image = xtd_imageDeepCopy(sf->image);
            dst->fragmentCount = j + 1;
        }
    }
    /* [B3] 表格容器随 clone 深拷贝（块下标 1:1 对应；越界者置空槽——
     * 截断拷贝时表格不会指向不存在的块）。 */
    if (self->m_tableCount > 0 && xtd_tableEnsureCapacity(doc, self->m_tableCount)) {
        int t;
        for (t = 0; t < self->m_tableCount; ++t) {
            const XTDTable* st = &self->m_tables[t];
            int n = st->rows * st->columns;
            int c;
            XTDTable* dt = &doc->m_tables[doc->m_tableCount];
            XMemset(dt, 0, sizeof(*dt));
            dt->cells = (XTDTableCell*)XMalloc_System(
                sizeof(XTDTableCell) * (size_t)n);
            if (!dt->cells) break;
            XMemset(dt->cells, 0, sizeof(XTDTableCell) * (size_t)n);
            dt->rows = st->rows;
            dt->columns = st->columns;
            dt->border = st->border;
            dt->cellSpacing = st->cellSpacing;
            dt->cellPadding = st->cellPadding;
            dt->alignment = st->alignment;
            /* [B9] 新表级字段 + cell 格式随 clone 深拷贝。 */
            dt->headerRowCount = st->headerRowCount;
            dt->borderCollapse = st->borderCollapse;
            for (c = 0; c < n; ++c) {
                int bi = st->cells[c].blockIndex;
                dt->cells[c].blockIndex =
                    (bi >= 0 && bi < doc->m_blockCount) ? bi : -1;
                xtd_cellFmtAssign(&dt->cells[c].fmt, &st->cells[c].fmt);
                /* [B11] 合并跨度三字段随 clone 深拷贝（块下标 1:1 对应，
                 * continued 格 bi=-1 自动落空槽）。 */
                dt->cells[c].rowSpan = st->cells[c].rowSpan;
                dt->cells[c].columnSpan = st->cells[c].columnSpan;
                dt->cells[c].continued = st->cells[c].continued;
            }
            doc->m_tableCount++;
            xtd_tableSyncBits(doc, dt);
        }
    }
    /* [B6] 锚点表随 clone 复制（Qt clone 复制片段 charFormat，
     * AnchorName 属性随内容到副本）。 */
    xtd_anchorsCopy(doc, self);
    /* 元信息/默认格式/资源表（对标 Qt clone：title/url/cssMedia/
     * resources/defaultFont；baseUrl 与 frontMatter 不拷贝——Qt 6.8
     * clone 同口径）。 */    XTextDocument_setMetaInformation(doc, (int)XTDMetaInformation_DocumentTitle,
                                     XTextDocument_metaInformation(
                                         self, (int)XTDMetaInformation_DocumentTitle));
    XTextDocument_setMetaInformation(doc, (int)XTDMetaInformation_DocumentUrl,
                                     XTextDocument_metaInformation(
                                         self, (int)XTDMetaInformation_DocumentUrl));
    XTextDocument_setMetaInformation(doc, (int)XTDMetaInformation_CssMedia,
                                     XTextDocument_metaInformation(
                                         self, (int)XTDMetaInformation_CssMedia));
    xtd_formatAssign(&doc->m_defaultFormat, &self->m_defaultFormat);
    /* 页尺寸随 clone 继承（Qt clone 拷贝 pageSize：qtextdocument.cpp:343
     * `priv->pageSize = d->pageSize`）——B4：文档页尺寸是布局器的唯一
     * 事实源，故同步到 clone 自建的布局器（否则 clone 的分页口径与
     * 源文档不一致）。 */
    doc->m_textWidth = self->m_textWidth;
    doc->m_pageHeight = self->m_pageHeight;
    xtd_syncLayoutPageSize(doc);
    /* 按名资源表随 clone 深拷贝（Qt clone：`priv->resources =
     * d->resources`，qtextdocument.cpp:347）。**加载缓存不拷贝**（Qt
     * clone 紧接着 `priv->cachedResources.clear()`，qtextdocument.cpp:348）
     * ——副本缓存为空、按需重建；B5 的 m_loadCache 在 doc 新建时即为空，
     * 无需显式清。 */
    if (self->m_resources) {
        for (i = 0;
             i < (int)XVector_size_base((const XContainer*)self->m_resources);
             ++i) {
            const XTDResource* res = (const XTDResource*)XVector_at_base(
                self->m_resources, (int64_t)i);
            const char* rn =
                (res && res->name) ? XString_toUtf8(res->name) : NULL;
            if (!rn) continue;
            if (res->image)
                XTextDocument_addResource(doc, res->type, rn, res->image);
            else if (res->text)
                XTextDocument_addResource(doc, res->type, rn,
                                          XString_toUtf8(res->text));
        }
    }
    /* 文档级标量属性随 clone 复制（Qt clone 复制文档属性；撤销历史与
     * baseUrl 不复制同 Qt）。pageSize 与 defaultTextOption 也随 clone
     * 复制（qtextdocument.cpp clone：priv->pageSize/priv->defaultTextOption；
     * 本机 Qt 6.8.0 探针：clone 后 pageSize(100,50) 与选项 design/tab/wrap
     * 原样带过去）。**基线三属性不复制**（Qt clone 只回填 defaultFont，
     * defaultTextFormat 的基线属性随 formats 集合重置为本类缺省——本机
     * 探针：源 70/20/-5，clone 50/16.6667/0）。 */
    doc->m_documentMargin = self->m_documentMargin;
    /* [textdoc 2026-11-26] 根帧格式随 clone 复制（Qt clone 复制根帧格式：
     * qtextdocument.cpp:338 `doc->rootFrame()->setFrameFormat(
     * rootFrame()->frameFormat())`）。 */
    XTextFormat_copy(&doc->m_rootFrameFormat, &self->m_rootFrameFormat);
    doc->m_indentWidth = self->m_indentWidth;
    doc->m_textWidth = self->m_textWidth;
    doc->m_pageHeight = self->m_pageHeight;
    doc->m_textOption = self->m_textOption;
    doc->m_layoutEnabled = self->m_layoutEnabled;
    doc->m_defaultCursorMoveStyle = self->m_defaultCursorMoveStyle;
    if (self->m_defaultStyleSheet && doc->m_defaultStyleSheet) {
        XString_assign(doc->m_defaultStyleSheet, self->m_defaultStyleSheet);
    }
    doc->m_maximumBlockCount = self->m_maximumBlockCount;
    /* 副本内容由上面的块/片段拷贝直接落盘（不经 xtd_changed 漏斗）⇒ 把
     * contentsChange/blockCountChanged 的去重与汇总基准同步为副本当前内容：
     * 否则副本第一次变更会拿初始的 0/1 当基准（全量汇总口径 removed=0、
     * 或对未变化的块数误发 blockCountChanged）。 */
    doc->m_emittedCharCount = XTextDocument_characterCountBytes(doc);
    doc->m_emittedBlockCount = doc->m_blockCount;
    /* 格式池重建（Qt clone 亦经 formatCollection 重登记副本格式）。 */
    xtd_poolRebuild(doc);
    return doc;
}

/* ==================== 命名空间函数子集（对标 Qt::mightBeRichText/
 *                    Qt::convertFromPlainText） ==================== */

/** @brief 已知 HTML 元素名表（mightBeRichText 判定用）：与 Qt 6.8.3
 *         QTextHtmlParser::lookupElement 的元素表**逐名相等（59 名）**
 *         （qtexthtmlparser.cpp:354-414 机械提取；Qt::mightBeRichText
 *         末步即 `lookupElement(tag) != -1`，qtextdocument.cpp:125）。
 *         无 article/section/figure/video/nav/aside（HTML5 语义标签不在
 *         Qt 表）⇒ 这类首标签两侧都判纯文本。 */
static const char* const xtd_htmlElementNames[] = {
    "html", "body", "head", "title", "meta", "style", "script", "link",
    "p", "div", "br", "hr", "span", "font", "a", "address", "img",
    "b", "strong", "i", "em", "u", "s",
    "sub", "sup", "small", "big", "code", "tt", "kbd", "samp",
    "var", "cite", "dfn", "nobr", "center", "qt",
    "h1", "h2", "h3", "h4", "h5", "h6",
    "ul", "ol", "li", "dl", "dt", "dd", "pre", "blockquote",
    "table", "thead", "tbody", "tfoot", "tr", "td", "th", "caption"
};

bool XTextDocument_mightBeRichText(const char* text)
{
    const char* p = text;
    /* 启发式子集（对标 mightBeRichTextImpl）：跳过行首空白与
     * <?xml ...?> 前缀；"<!doc" 判真；首个 '\n' 前找 '<'，'<..>' 之间
     * 为纯字母数字且命中元素名表判真；"&lt;" 实体判真。 */
    if (!p || !p[0]) return false;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (XStrncmp(p, "<?xml", 5) == 0) {
        while (*p) {
            if (p[0] == '?' && p[1] == '>') { p += 2; break; }
            ++p;
        }
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    }
    if (p[0] == '<' && p[1] == '!') {
        /* 大小写不敏感的 "<!doc" 前缀判定（对标 text.mid(start,5)
         * .compare("<!doc", CaseInsensitive)）。 */
        static const char prefix[5] = { '<', '!', 'd', 'o', 'c' };
        int i;
        bool hit = true;
        for (i = 0; i < 5; ++i) {
            char c = p[i];
            char d = prefix[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != d) { hit = false; break; }
        }
        if (hit) return true;
    }
    {
        const char* q = p;
        while (*q && *q != '<' && *q != '\n') {
            if (q[0] == '&' && XStrncmp(q + 1, "lt;", 3) == 0)
                return true; /* 用户力图显示 '<' 的转义文本。 */
            ++q;
        }
        if (*q == '<') {
            const char* close = XStrchr(q, '>');
            if (close) {
                bool haveTag = false;
                bool isTag = true;
                const char* r;
                for (r = q + 1; r < close; ++r) {
                    char c = *r;
                    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                        (c >= 'a' && c <= 'z')) {
                        haveTag = true;
                    } else if (haveTag && (c == ' ' || c == '\t')) {
                        break; /* 标签名后跟属性：名字已收齐。 */
                    } else if (haveTag && c == '/' && r + 1 == close) {
                        break; /* 自闭合尾斜杠。 */
                    } else if (c != ' ' && c != '\t' && c != '!') {
                        isTag = false; /* 非标签形态。 */
                        break;
                    }
                }
                if (isTag && haveTag) {
                    int i;
                    char name[16];
                    size_t n = 0;
                    for (r = q + 1; r < close && n + 1 < sizeof(name); ++r) {
                        char c = *r;
                        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                            (c >= 'a' && c <= 'z')) {
                            if (c >= 'A' && c <= 'Z')
                                c = (char)(c - 'A' + 'a');
                            name[n++] = c;
                        } else if (n > 0) {
                            break;
                        }
                    }
                    name[n] = '\0';
                    if (n > 0) {
                        for (i = 0;
                             i < (int)(sizeof(xtd_htmlElementNames) /
                                       sizeof(xtd_htmlElementNames[0]));
                             ++i) {
                            if (XStrcmp(name, xtd_htmlElementNames[i]) == 0)
                                return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

/** @brief convertFromPlainText 输出槽（counting=true 仅统计字节数）。 */
typedef struct XTDCfptBuffer
{
    size_t size;  /**< 目标总字节数（含 NUL）。 */
    size_t pos;   /**< 已写字节数。 */
    char* data;   /**< 写入目标；NULL=仅统计。 */
} XTDCfptBuffer;

static void xtd_cfptPut(XTDCfptBuffer* b, const char* s, size_t n)
{
    if (!b) return;
    if (!b->data) { b->size += n; return; }
    if (b->pos + n > b->size - 1) n = b->size - 1 - b->pos; /* 防御钳位。 */
    if (n > 0) {
        XMemcpy(b->data + b->pos, s, n);
        b->pos += n;
    }
}

static void xtd_cfptPutStr(XTDCfptBuffer* b, const char* s)
{
    if (s) xtd_cfptPut(b, s, XStrlen(s));
}

char* XTextDocument_convertFromPlainText(const char* plain, int mode)
{
    /* 逐字符移植 Qt::convertFromPlainText（两遍式：先统计后填充）：
     * "<p>" 起；'\n' 单个转 "<br>\n"、连串折叠为段落分隔；Pre 模式
     * 空白以 &nbsp; 承载、制表符展开到 8 列（与 Qt 同口径的列计数，
     * 含制表符二次 ++col 的既有行为）；& < > 转义；col!=0 时 "</p>" 收尾。 */
    XTDCfptBuffer buf;
    int pass;
    if (!plain) return NULL;
    buf.size = 0;
    buf.pos = 0;
    buf.data = NULL;
    for (pass = 0; pass < 2; ++pass) {
        int col = 0;
        const char* p;
        if (pass == 1) {
            buf.size += 1; /* NUL。 */
            buf.data = (char*)XMalloc_System(buf.size);
            if (!buf.data) return NULL;
            buf.pos = 0;
        }
        xtd_cfptPutStr(&buf, "<p>");
        p = plain;
        while (*p) {
            if (*p == '\n') {
                int c = 1;
                while (p[1] == '\n') { ++p; ++c; }
                if (c == 1) {
                    xtd_cfptPutStr(&buf, "<br>\n");
                } else {
                    xtd_cfptPutStr(&buf, "</p>\n");
                    while (--c > 1) xtd_cfptPutStr(&buf, "<br>\n");
                    xtd_cfptPutStr(&buf, "<p>");
                }
                col = 0;
            } else {
                if (mode == (int)XTDWhiteSpaceMode_Pre && *p == '\t') {
                    xtd_cfptPutStr(&buf, "&nbsp;");
                    ++col;
                    while (col % 8) {
                        xtd_cfptPutStr(&buf, "&nbsp;");
                        ++col;
                    }
                } else if (mode == (int)XTDWhiteSpaceMode_Pre &&
                           (*p == ' ' || *p == '\r' || *p == '\v' ||
                            *p == '\f')) {
                    xtd_cfptPutStr(&buf, "&nbsp;");
                } else if (*p == '<') {
                    xtd_cfptPutStr(&buf, "&lt;");
                } else if (*p == '>') {
                    xtd_cfptPutStr(&buf, "&gt;");
                } else if (*p == '&') {
                    xtd_cfptPutStr(&buf, "&amp;");
                } else {
                    /* 非 ASCII UTF-8 序列整段透传（多字节不拆散）。 */
                    int seq = xtd_utf8SeqLen(p);
                    xtd_cfptPut(&buf, p, (size_t)seq);
                    p += seq - 1;
                }
                ++col;
            }
            ++p;
        }
        if (col != 0) xtd_cfptPutStr(&buf, "</p>");
    }
    buf.data[buf.pos < buf.size ? buf.pos : buf.size - 1] = '\0';
    return buf.data;
}

/* ========================================================================== */
/*        [B4 2026-11-18] 文档级入口（布局器/分页/打印/几何/Markdown/帧对象）    */
/* ========================================================================== */

/* ---- 布局器持有（Qt: QTextDocumentPrivate::setLayout / d->lout） ---- */

/** @brief 页尺寸转发到布局器（Qt：布局器的页尺寸取自 document->pageSize()，
 *         qtextdocumentlayout.cpp:864/1092/2015/2909/3965 多处直读）。 */
static void xtd_syncLayoutPageSize(XTextDocument* self)
{
    XSizeF ps;
    if (!self || !self->m_layout) return;
    ps.width = (float)self->m_textWidth;
    ps.height = (float)self->m_pageHeight;
    XTextDocumentLayout_setPageSize(self->m_layout, ps);
}

/** @brief 释放/解绑文档当前布局器（拥有档释放；借用档仅解绑）。
 * @details 借用档解绑（setDocument(NULL)）是**必须**的：否则布局器仍
 *          持有已释放文档的 m_document，之后任何
 *          XTextDocumentLayout_ensureLayout（读
 *          XTextDocument_revision(self->m_document)）即 UAF 读。
 *          解绑后该布局器仍可安全使用（无文档 ⇒ 行表为空、页数 1）。
 */
static void xtd_layoutRelease(XTextDocument* self)
{
    if (!self) return;
    if (self->m_layout) {
        if (self->m_layoutOwned) {
            XClassDelete((XClass*)self->m_layout);
        } else {
            XTextDocumentLayout_setDocument(self->m_layout, NULL);
        }
    }
    self->m_layout = NULL;
    self->m_layoutOwned = 0u;
}

/** @brief 挂接布局器（绑定文档 + 继承页尺寸/文本选项 + 发信号）。 */
static void xtd_layoutAttach(XTextDocument* self, XTextDocumentLayout* layout,
                             bool owned)
{
    if (!self) return;
    xtd_layoutRelease(self);
    self->m_layout = layout;
    self->m_layoutOwned = owned ? 1u : 0u;
    if (self->m_layout) {
        XTextDocumentLayout_setDocument(self->m_layout, self);
        XTextDocumentLayout_setTextOption(self->m_layout, &self->m_textOption);
        /* 页尺寸归属：Qt 的布局器**没有自己的页尺寸**——页尺寸取自
         * document->pageSize()（qtextdocumentlayout.cpp 多处直读）⇒
         * 文档页尺寸优先。本类布局器可独立使用（自带页尺寸），故补一条
         * 兜底：**文档页尺寸未设（缺省 -1,-1）时采纳新布局器的页尺寸**
         * （换入外部布局器的常见用法：布局器已配好页面）。 */
        if (self->m_textWidth < 0.0 && self->m_pageHeight < 0.0) {
            XSizeF layPs = XTextDocumentLayout_pageSize(self->m_layout);
            if (layPs.width > 0.0f || layPs.height > 0.0f) {
                self->m_textWidth = (double)layPs.width;
                self->m_pageHeight = (double)layPs.height;
            }
        }
        xtd_syncLayoutPageSize(self);
    }
    /* Qt：setDocumentLayout → documentLayoutChanged（qtextdocument.cpp:
     * 1129-1136 setLayout → emit documentLayoutChanged）。 */
    xtd_emitVoid(self, (size_t)XTextDocument_documentLayoutChanged_signal);
    /* Qt setLayout 的收尾两步（qtextdocument_p.cpp:280-286）：换布局器还发
     * contentsChange(0, 0, length())——length() 即本库 characterCount 的
     * UTF-16 口径（同单位，见 XTextDocument_characterCount 注），订阅
     * contentsChange 的调用方按「整篇换血」口径收到通知（Qt 的
     * inContentsChange 只是内部递归防护，信号对外照发）；随后对**新**
     * 布局器调 documentChanged(0, 0, length()) ⇒ 旧行表作废、下次查询
     * 整篇重排（新布局器为 NULL 时只发信号，与 Qt 的 if (lout) 同）。 */
    xtd_emitContentsChange(self, 0, 0, XTextDocument_characterCount(self));
    if (self->m_layout) {
        XTextDocumentLayout_documentChanged(self->m_layout, 0, 0,
                                            XTextDocument_characterCount(self));
    }
}

void XTextDocument_setDocumentLayout_ref(XTextDocument* self,
                                         XTextDocumentLayout* layout)
{
    if (!self) return;
    /* Qt setDocumentLayout：接管新布局器 + **旧布局器被删除**
     * （qtextdocument.cpp:1129-1136 → QTextDocumentPrivate::setLayout：
     * 旧 lout deleteLater、新 lout 绑定文档、发 documentLayoutChanged）。
     * NULL 入参不接管任何对象：仅释放旧布局器并清空。 */
    xtd_layoutAttach(self, layout, layout != NULL);
}

void XTextDocument_setDocumentLayout_borrow(XTextDocument* self,
                                            XTextDocumentLayout* layout)
{
    if (!self) return;
    /* 借用档：不接管所有权 ⇒ 文档析构时不释放（m_layoutOwned=0）。 */
    xtd_layoutAttach(self, layout, false);
}

XTextDocumentLayout* XTextDocument_documentLayout(const XTextDocument* self)
{
    return self ? self->m_layout : NULL;
}

int XTextDocument_pageCount(const XTextDocument* self)
{
    XTextDocumentLayout* lay;
    if (!self) return 0;
    lay = self->m_layout;
    if (!lay) return 1; /* 无布局器 ⇒ 单页（Qt：未分页文档 pageCount==1）。 */
    return XTextDocumentLayout_pageCount(lay);
}

XSizeF XTextDocument_size(const XTextDocument* self)
{
    XSizeF s;
    s.width = 0.0f;
    s.height = 0.0f;
    if (!self || !self->m_layout) return s;
    return XTextDocumentLayout_documentSize(self->m_layout);
}

double XTextDocument_idealWidth(const XTextDocument* self)
{
    if (!self || !self->m_layout) return 0.0;
    return XTextDocumentLayout_idealWidth(self->m_layout);
}

void XTextDocument_adjustSize(XTextDocument* self)
{
    XFont font;
    XSizeF size;
    double mw;
    double w;
    if (!self || !self->m_layout) return;
    /* Qt adjustSize（qtextdocument.cpp:839-861）逐条移植：
     *   mw = fm.horizontalAdvance('x') * 80；setTextWidth(mw)；
     *   size = documentSize(); 若宽非 0：
     *     w = sqrt(5*h*w/3); setTextWidth(min(w, mw));
     *     size = documentSize(); 若 w*3 < 5*h：
     *       w = sqrt(2*h*w); setTextWidth(min(w, mw));
     *   setTextWidth(idealWidth())。
     * 「x」字宽按布局器基础字体实测（Qt 用 defaultFont 的 QFontMetrics）。 */
    XTextDocumentLayout_font(self->m_layout, &font);
    mw = (double)XPainter_textWidth(&font, "x") * 80.0;
    XClassDeinit((XClass*)&font);
    if (mw <= 0.0) mw = 80.0;
    XTextDocument_setTextWidth(self, mw);
    size = XTextDocument_size(self);
    if (size.width != 0.0f) {
        w = sqrt(5.0 * (double)size.height * (double)size.width / 3.0);
        XTextDocument_setTextWidth(self, (w < mw) ? w : mw);
        size = XTextDocument_size(self);
        if (w * 3.0 < 5.0 * (double)size.height) {
            w = sqrt(2.0 * (double)size.height * (double)size.width);
            XTextDocument_setTextWidth(self, (w < mw) ? w : mw);
        }
    }
    XTextDocument_setTextWidth(self, XTextDocument_idealWidth(self));
}

void XTextDocument_drawContents(XTextDocument* self, XPainter* painter,
                                const XRect* rect)
{
    if (!self || !painter || !self->m_layout) return;
    /* Qt drawContents（qtextdocument.cpp:699-711）：save → 可选裁剪 →
     * documentLayout()->draw → restore。本类经布局器绘制（不复制第二套
     * 排版）；裁剪矩形在**文档坐标系**（布局器行表同源），另叠加画笔
     * 裁剪（Qt setClipRect 同款）。 */
    XPainter_save(painter);
    if (rect) {
        XPainter_setClipRect(painter, rect, XPainterClipOperation_ReplaceClip);
        XTextDocumentLayout_draw(self->m_layout, painter, rect);
    } else {
        XTextDocumentLayout_draw(self->m_layout, painter, NULL);
    }
    XPainter_restore(painter);
}

/* ---- 打印（对标 QTextDocument::print，qtextdocument.cpp:1973-2070） ---- */

/** @brief 2cm 边距换算（Qt 用 2cm @ 源 DPI 96：int((2/2.54)*96)=75px，
 *         qtextdocument.cpp:2036-2038）。 */
#define XTD_PRINT_MARGIN_PX 75

/**
 * @brief      打印设备指针有效性守卫（**尽力而为的判别**，非类型安全）。
 * @details    打印设备参数是 `void*`（与 XTextEdit_print/XPlainTextEdit_print
 *             的既有签名同款），调用方可能传入**非设备指针**（历史契约测试
 *             曾以控件指针充当 printer）。本守卫**读取**该指针的前若干
 *             字段（XPaintDevice 的 devType/metric/engine/userData/
 *             beginPainter）并逐项校验：设备类型码 ∈ [Widget, Picture]、
 *             度量回调非空、引擎类型码 ∈ [X11, User]、接入对象非空、
 *             绘制入口回调非空。
 *             **必须如实登记的局限（勿写成「不解引用」）**：
 *             ① 本守卫**确实解引用**了传入指针——若该指针并非
 *                XPaintDevice，读到的是**无关内存**（实测：传入控件指针
 *                时读到的是 XClass/XObject 的字段，devType=192＝虚表指针
 *                低位字节、metric=0x1＝XClass.m_is_heap 位、
 *                engine.m_type=0＝XObject.m_posted_events）；
 *             ② 判据因此**不是类型安全的**：非设备指针**可能**因字段
 *                恰好落在合法区间而被**误放行**（实测中拦下控件指针靠的
 *                是「beginPainter 槽恰为 NULL」这一偶然条件）；
 *             ③ 本守卫能保证的只是：**不放行 ⇒ 不调用设备的绘制入口**
 *                （不发生野函数指针调用）；放行后由 XPainter_begin 按
 *                设备契约调用 m_beginPainter。
 *             **调用方责任**：必须传入真实 XPaintDevice*（如
 *             `XImage_paintDevice(img)`）。
 * @return     看起来像有效设备返回 true；否则 false（打印跳过）。
 */
static bool xtd_printDeviceUsable(const XPaintDevice* dev)
{
    int type;
    int eng;
    if (!dev) return false;
    type = (int)dev->m_devType;
    if (type < (int)XPaintDeviceType_Widget ||
        type > (int)XPaintDeviceType_Picture)
        return false;
    if (!dev->m_metric) return false;
    if (!dev->m_userData) return false;
    if (!dev->m_beginPainter) return false;
    eng = (int)dev->m_engine.m_type;
    if (eng < (int)XPaintEngineType_X11 || eng > (int)XPaintEngineType_User)
        return false;
    return true;
}

void XTextDocument_print(XTextDocument* self, void* pagedDevice)
{
    XPaintDevice* dev = (XPaintDevice*)pagedDevice;
    XTextDocumentLayout* lay;
    XPainter painter;
    XSizeF docPage;
    XSizeF savedPage;
    double savedL;
    double savedT;
    double savedR;
    double savedB;
    bool paginated;
    int pageCount;
    int k;
    double pageW;
    double pageH;
    double rightMargin;
    XFont font;

    if (!self || !dev || !self->m_layout) return;
    /* 设备守卫（尽力而为，见 xtd_printDeviceUsable 的局限登记）：不放行
     * ⇒ 跳过打印（**不调用设备的绘制入口**）。 */
    if (!xtd_printDeviceUsable(dev)) return;
    lay = self->m_layout;

    /* 页尺寸来源：已分页文档按文档 pageSize 原样打印（Qt
     * documentPaginated 判定：pageSize 有效且高 != INT_MAX）；未分页文档
     * 按**设备像素尺寸**分页（Qt：按纸张 rect + 2cm 边距）。 */
    docPage = XTextDocument_pageSize(self);
    paginated = (docPage.height > 0.0f);
    savedPage = XTextDocumentLayout_pageSize(lay);
    XTextDocumentLayout_pageMargins(lay, &savedL, &savedT, &savedR, &savedB);

    if (paginated) {
        XTextDocumentLayout_setPageSize(lay, docPage);
        pageW = (double)docPage.width;
        pageH = (double)docPage.height;
        rightMargin = savedR;
    } else {
        int dw = XPaintDevice_width(dev);
        int dh = XPaintDevice_height(dev);
        XSizeF ps;
        if (dw <= 0 || dh <= 0) return; /* 设备无有效尺寸 ⇒ 无可打印面。 */
        ps.width = (float)dw;
        ps.height = (float)dh;
        XTextDocumentLayout_setPageSize(lay, ps);
        XTextDocumentLayout_setPageMargins(lay, XTD_PRINT_MARGIN_PX,
                                           XTD_PRINT_MARGIN_PX,
                                           XTD_PRINT_MARGIN_PX,
                                           XTD_PRINT_MARGIN_PX);
        pageW = (double)dw;
        pageH = (double)dh;
        rightMargin = (double)XTD_PRINT_MARGIN_PX;
    }

    pageCount = XTextDocumentLayout_pageCount(lay);
    if (pageCount < 1) pageCount = 1;
    XTextDocumentLayout_font(lay, &font);

    XPainter_init(&painter, NULL);
    if (XPainter_begin(&painter, dev)) {
        for (k = 0; k < pageCount; ++k) {
            char numBuf[16];
            int numW;
            XPainter_save(&painter);
            /* 连续页面流：第 k 页落到设备 y = k*页高（Qt printPage 的
             * translate(body.top - (k-1)*body.height()) + clip 等价形——
             * 本类 drawPage 以**页内坐标**绘制，故此处整体下移一页高）。 */
            XPainter_translate(&painter, 0.0f, (float)((double)k * pageH));
            XTextDocumentLayout_drawPage(lay, k, &painter);
            /* 页码（Qt print 恒画纯数字页码于底边距区右侧，
             * qtextdocument.cpp:1935-1944 + :2055-2059）：本类画在**纸张
             * 内**（页右下角、基线距纸底 2px）——Qt 的位置在纸张的
             * 下边距区内（页码落在正文底边之下、纸张之内）；本框架的
             * 布局器页脚通道画在「正文底边之下」（下边距区），下边距为
             * 0 时会溢出纸张 ⇒ 页码改由打印侧直接画（恒在纸内）。 */
            XSnprintf(numBuf, sizeof(numBuf), "%d", k + 1);
            numW = XPainter_textWidth(&font, numBuf);
            XPainter_setFont(&painter, &font);
            XPainter_drawText(&painter, (int)(pageW - rightMargin) - numW,
                              (int)pageH - 2, numBuf, 0xFF000000u);
            XPainter_restore(&painter);
        }
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&font);

    /* 还原（打印不得改文档的排版状态）。 */
    XTextDocumentLayout_setPageSize(lay, savedPage);
    XTextDocumentLayout_setPageMargins(lay, savedL, savedT, savedR, savedB);
}

/* ---- Markdown：文档级 setMarkdown / toMarkdown（真序列化） ---- */

/* ---- Markdown 导入的模型侧承载（水平线 / 图片 alt-title） ----
 *
 * Qt 把这两项落在**格式属性**上（块格式的 BlockTrailingHorizontalRulerWidth、
 * 图片格式的 ImageAltText/ImageTitle），由 QTextMarkdownImporter 在解析时
 * 直接设到 QTextFormat 上（qtextmarkdownimporter.cpp:300 / :413,:539-543）。
 * 本框架的解析器（Src/XGui/Text/XMarkdownParser.c）只落块/片段的值字段，
 * 没有块级属性表，故在**文档导入入口**（XTextDocument_setMarkdown）做两步：
 *   ① 解析前把「独立主题分隔行」换成哨兵段文本，解析后把哨兵块回填成
 *      `XTDBlock::isHorizontalRule`（哨兵用 Unicode 私用区字符，正常正文
 *      不会整块相等）；
 *   ② 解析后在源文里按顺序扫 `![alt](url "title")`，按 URL 匹配图片片段并
 *      写入 `imageAltText`/`imageTitle`（解析器只在资源命中时建图片片段，
 *      故按 URL 对齐而非按序号盲配）。
 * 边界（登记）：列表项内嵌主题分隔（`- ---`）与紧贴段落的 Setext 歧义行
 * 不做替换（沿用旧「空块」承载）；图片 alt/title 不做反斜杠反转义
 * （Qt 经 md4c 反转义——有界差异）。 */

/** @brief 水平线哨兵段文本（U+E000 + "XTDHR" + U+E001，UTF-8 11 字节）。
 *  @details 用 Unicode 私用区字符而**不用 C0 控制字符**：文本落盘链路会把
 *           控制字符（实测 \x01）归一成空格 ⇒ 哨兵不再逐字节可比。
 *           私用区在正常中文/英文正文里不会出现（含语义边界见 setMarkdown
 *           文档）。 */
#define XTDMd_HR_SENTINEL "\xEE\x80\x80" "XTDHR" "\xEE\x80\x81"
#define XTDMd_HR_SENTINEL_LEN 11

/** @brief 源文切片深拷贝（NULL/负长按空串）。 */
static char* xtdMdSliceAlloc(const char* s, int len)
{
    char* out;
    if (!s || len <= 0) return NULL;
    out = (char*)XMalloc_System((size_t)len + 1);
    if (!out) return NULL;
    XMemcpy(out, s, (size_t)len);
    out[len] = '\0';
    return out;
}

/** @brief 前置元材料区间终点（含闭标记整行 + LF）；0 = 无前置段。
 *  @details 与 XMarkdownParser.c 的 xmd_tryFrontMatter 同判定：文首恰
 *           `---\n`（CRLF 不认）、闭行恰 `---` 且后随 LF、行首 > 4
 *           （零内容拒绝）。前置段里的 `---` 不能被换成哨兵（否则 YAML
 *           变成正文）。 */
static int xtdMdFrontMatterEnd(const char* md, int len)
{
    int i;
    if (!md || len < 4) return 0;
    if (XStrncmp(md, "---", 3) != 0 || md[3] != '\n') return 0;
    i = 4;
    while (i < len) {
        int ls = i;
        int le = ls;
        while (le < len && md[le] != '\n' && md[le] != '\r') ++le;
        if (le - ls == 3 && ls > 4 && le < len && md[le] == '\n' &&
            XStrncmp(md + ls, "---", 3) == 0)
            return le + 1;
        i = le;
        while (i < len && (md[i] == '\n' || md[i] == '\r')) ++i;
    }
    return 0;
}

/** @brief 行是否全空白。 */
static bool xtdMdLineBlank(const char* line, int len)
{
    int i;
    for (i = 0; i < len; ++i) {
        if (line[i] != ' ' && line[i] != '\t') return false;
    }
    return true;
}

/** @brief 行是否独立主题分隔（CommonMark thematic break）。
 *  @details ≤3 空格缩进、任意层 blockquote 前缀、前缀后再 ≤3 空格；正文只
 *           由**同一种** '-'/'_'/'*' 与空白组成且标记数 ≥3（`- - -`、
 *           `***`、`___` 等）；`- -` 之类两项是列表项、不算。 */
static bool xtdMdThematicLine(const char* line, int len, int* outMarker)
{
    int i = 0;
    int marker = 0;
    int count = 0;
    if (outMarker) *outMarker = 0;
    if (!line || len <= 0) return false;
    while (i < len && i < 3 && line[i] == ' ') ++i;
    /* ≥4 列缩进（或行首 tab）是缩进代码块，不是主题分隔。 */
    if (i < len && (line[i] == ' ' || line[i] == '\t')) return false;
    for (;;) {
        int sp = 0;
        if (i < len && line[i] == '>') {
            ++i;
            if (i < len && line[i] == ' ') ++i;
            while (i < len && sp < 3 && line[i] == ' ') {
                ++i;
                ++sp;
            }
            if (i < len && (line[i] == ' ' || line[i] == '\t'))
                return false;
        } else {
            break;
        }
    }
    while (i < len) {
        char c = line[i];
        if (c == ' ' || c == '\t') {
            ++i;
            continue;
        }
        if (c != '-' && c != '_' && c != '*') return false;
        if (marker == 0)
            marker = c;
        else if (c != marker)
            return false;
        ++count;
        ++i;
    }
    if (outMarker) *outMarker = marker;
    return marker != 0 && count >= 3;
}

/** @brief 围栏行判定（可选引用前缀 + ≤3 空格 + 3 个以上 '`'/'~'）。
 *  @param outCloseCand 输出「其余只有空白」（闭栏候选；开栏可带 info）。 */
static bool xtdMdFenceLine(const char* line, int len, char* outCh,
                           int* outLen, bool* outCloseCand)
{
    int i = 0;
    int n = 0;
    char c;
    if (!line || len <= 0) return false;
    while (i < len && i < 3 && line[i] == ' ') ++i;
    /* ≥4 列缩进/行首 tab 是缩进代码，不是围栏（CommonMark）。 */
    if (i < len && (line[i] == ' ' || line[i] == '\t')) return false;
    for (;;) {
        int sp = 0;
        if (i < len && line[i] == '>') {
            ++i;
            if (i < len && line[i] == ' ') ++i;
            while (i < len && sp < 3 && line[i] == ' ') {
                ++i;
                ++sp;
            }
            if (i < len && (line[i] == ' ' || line[i] == '\t'))
                return false;
        } else {
            break;
        }
    }
    /* 列表项内的围栏（`- ``` `）：跳过项标记与其后空白。 */
    {
        int sp = 0;
        while (i < len && sp < 3 && line[i] == ' ') {
            ++i;
            ++sp;
        }
        if (i + 1 < len &&
            (line[i] == '-' || line[i] == '+' || line[i] == '*') &&
            (line[i + 1] == ' ' || line[i + 1] == '\t')) {
            ++i;
            while (i < len && (line[i] == ' ' || line[i] == '\t')) ++i;
        } else {
            int d = i;
            while (d < len && line[d] >= '0' && line[d] <= '9') ++d;
            if (d > i && d + 1 < len && (line[d] == '.' || line[d] == ')') &&
                (line[d + 1] == ' ' || line[d + 1] == '\t')) {
                i = d + 1;
                while (i < len && (line[i] == ' ' || line[i] == '\t')) ++i;
            }
        }
        while (i < len && sp < 6 && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
            ++sp;
        }
    }
    if (i >= len) return false;
    c = line[i];
    if (c != '`' && c != '~') return false;
    while (i < len && line[i] == c) {
        ++n;
        ++i;
    }
    if (n < 3) return false;
    if (outCh) *outCh = c;
    if (outLen) *outLen = n;
    if (outCloseCand) {
        int k = i;
        while (k < len && (line[k] == ' ' || line[k] == '\t')) ++k;
        *outCloseCand = (k == len);
    }
    return true;
}

/** @brief 缓冲扩容（need = 需要的总字节数；失败 false）。 */
static bool xtdMdEnsureCap(char** buf, size_t* cap, size_t need)
{
    char* grown;
    size_t ncap;
    if (!buf || !cap) return false;
    if (*cap >= need) return true;
    ncap = *cap ? *cap : 256;
    while (ncap < need) ncap *= 2;
    grown = (char*)XRealloc_System(*buf, ncap);
    if (!grown) return false;
    *buf = grown;
    *cap = ncap;
    return true;
}

/**
 * @brief 预处理：把独立主题分隔行换成哨兵段（保留行首缩进与引用前缀）。
 * @details 只在「上一行为空行 / 文首 / 上一行本身也是主题分隔」时替换
 *          —— Setext 下划线（紧贴段落行的 `---`）不换，避免把标题变成
 *          哨兵段；围栏代码内不换；前置元材料整段不换。
 * @param md 源文；len 字节数。
 * @param outLen [out] 产出字节数。
 * @return 堆分配的新源文（调用方 XFree_System）；**无需替换时 NULL**。
 */
static char* xtdMdPreprocessHr(const char* md, int len, int* outLen)
{
    int fmEnd;
    int i = 0;
    bool prevBlank = true;
    bool prevThematic = false;
    bool inFence = false;
    char fenceCh = 0;
    int fenceLen = 0;
    bool changed = false;
    char* buf = NULL;
    size_t o = 0;
    size_t cap = 0;
    if (outLen) *outLen = len;
    if (!md || len <= 0) return NULL;
    fmEnd = xtdMdFrontMatterEnd(md, len);
    while (i < len) {
        int le = i;
        int next;
        int plen = 0;
        bool blank;
        bool thematic = false;
        bool needLeadingBlank = false;
        int markerCh = 0;
        bool fence;
        char lfch = 0;
        int lflen = 0;
        bool closeCand = false;
        while (le < len && md[le] != '\n' && md[le] != '\r') ++le;
        /* **只消费本行的一个行尾**（CRLF 算一个）：连续换行里空行也是
         * 独立行——否则 "before\n\n- - -" 会把空行并进上一行，
         * prevBlank 判据失效、水平线漏检（实测）。 */
        next = le;
        if (next < len && md[next] == '\r') ++next;
        if (next < len && md[next] == '\n') ++next;
        blank = xtdMdLineBlank(md + i, le - i);
        fence = !blank && xtdMdFenceLine(md + i, le - i, &lfch, &lflen,
                                         &closeCand);
        if (blank) {
            /* 空行不改。 */
        } else if (inFence) {
            if (fence && closeCand && lfch == fenceCh && lflen >= fenceLen)
                inFence = false;
        } else if (fence) {
            /* 开栏（"```" 单独一行也是开栏——closeCand 同时为真不排斥）。 */
            inFence = true;
            fenceCh = lfch;
            fenceLen = lflen;
        } else if (i >= fmEnd &&
                   xtdMdThematicLine(md + i, le - i, &markerCh)) {
            if (prevBlank || prevThematic) {
                thematic = true;
            } else if (markerCh != '-') {
                /* `***`/`___` 不可能是 Setext 下划线（Setext 只有 = 与 -）
                 * ⇒ 紧贴段落行也是水平线（Qt 探针 "para\n***\nafter" ⇒
                 * 3 块、HR 居中）。补一个空行避免被并进上一段。 */
                thematic = true;
                needLeadingBlank = true;
            }
            /* `---` 紧贴段落行：Setext 歧义（Qt：h2），留给解析器。 */
        }
        if (thematic) {
            /* 保留 ≤3 空格缩进 + 任意层 "> " 前缀（令块带上引用深度）。 */
            int p = 0;
            while (p < le && p < 3 && md[i + p] == ' ') ++p;
            for (;;) {
                if (p < le && md[i + p] == '>') {
                    ++p;
                    if (p < le && md[i + p] == ' ') ++p;
                } else {
                    break;
                }
            }
            plen = p;
            if (!xtdMdEnsureCap(&buf, &cap,
                                o + (size_t)plen + XTDMd_HR_SENTINEL_LEN + 2 +
                                    (size_t)(next - le) + 1)) {
                if (buf) XFree_System(buf);
                return NULL;
            }
            if (needLeadingBlank) buf[o++] = '\n';
            if (plen > 0) {
                XMemcpy(buf + o, md + i, (size_t)plen);
                o += (size_t)plen;
            }
            XMemcpy(buf + o, XTDMd_HR_SENTINEL, XTDMd_HR_SENTINEL_LEN);
            o += XTDMd_HR_SENTINEL_LEN;
            /* 补一个空行把哨兵段与下一行强制分段（否则 "---\nafter" 会把
             * after 接进同一段 ⇒ 哨兵文本混进正文；空行不建块，不改变
             * Qt 的块结构，只终结段落/Setext 判定）。 */
            buf[o++] = '\n';
            if (next > le) {
                XMemcpy(buf + o, md + le, (size_t)(next - le));
                o += (size_t)(next - le);
            }
            changed = true;
        } else {
            if (!xtdMdEnsureCap(&buf, &cap, o + (size_t)(next - i) + 1)) {
                if (buf) XFree_System(buf);
                return NULL;
            }
            XMemcpy(buf + o, md + i, (size_t)(next - i));
            o += (size_t)(next - i);
        }
        prevBlank = blank;
        prevThematic = thematic;
        i = next;
    }
    if (!changed) {
        if (buf) XFree_System(buf);
        return NULL;
    }
    buf[o] = '\0';
    if (outLen) *outLen = (int)o;
    return buf;
}

/** @brief 把哨兵段回填成水平线块（清片段、置 isHorizontalRule）。
 *  @details 哨兵段是「单片段且文本恰为哨兵」的块；表格格/列表项不会命中。
 *           直接改模型（解析器已发过 contentsChange；此处不另压撤销步）。
 *  @note  **信号口径的有界差异**：解析器在结束编辑块时已按带哨兵的文本发过
 *         contentsChange，本回填紧随其后 ⇒ 该条信号的 added 长度含哨兵
 *         （11 字节/条水平线）；模型/撤销/位置读的最终状态正确（Qt 导入
 *         无中间态）。 */
static void xtdMdStripSentinel(XTextDocument* self);

static void xtdMdApplyHrSentinels(XTextDocument* self)
{
    int bi;
    if (!self || !self->m_blocks) return;
    for (bi = 0; bi < self->m_blockCount; ++bi) {
        XTDBlock* blk = &self->m_blocks[bi];
        if (blk->isTable || blk->fragmentCount != 1) continue;
        if (XStrcmp(xtd_fragText(&blk->fragments[0]), XTDMd_HR_SENTINEL) != 0)
            continue;
        xtd_fragClear(&blk->fragments[0]);
        XMemset(&blk->fragments[0], 0, sizeof(XTDFragment));
        blk->fragments[0].m_fmtPoolIndex = -1; /* 未入池哨兵（同建块口径）。 */
        blk->fragmentCount = 0;
        blk->isHorizontalRule = 1;
        blk->headingLevel = 0;
    }
    xtdMdStripSentinel(self);
}

/** @brief 兜底：从任何残留片段文本里删掉哨兵子串。
 *  @details 正常路径哨兵段都是「单片段整块等于哨兵」（上一函数清成水平线
 *           块）；本函数只兜**误判围栏/容器**的极端边界——若哨兵被并进
 *           代码行或其它段落，删掉哨兵子串（它来自本层预处理，原文此处
 *           本来就是水平线行），绝不把哨兵字符漏进正文。 */
static void xtdMdStripSentinel(XTextDocument* self)
{
    int bi;
    if (!self || !self->m_blocks) return;
    for (bi = 0; bi < self->m_blockCount; ++bi) {
        XTDBlock* blk = &self->m_blocks[bi];
        int fi;
        for (fi = 0; fi < (int)blk->fragmentCount; ++fi) {
            XTDFragment* f = &blk->fragments[fi];
            const char* t;
            const char* hit;
            char* cleaned;
            size_t tlen;
            size_t o = 0;
            if (!f->text) continue;
            t = XString_toUtf8(f->text);
            if (!t || !XStrstr(t, XTDMd_HR_SENTINEL)) continue;
            tlen = XStrlen(t);
            cleaned = (char*)XMalloc_System(tlen + 1);
            if (!cleaned) continue;
            hit = t;
            for (;;) {
                const char* p = XStrstr(hit, XTDMd_HR_SENTINEL);
                size_t seg;
                if (!p) break;
                seg = (size_t)(p - hit);
                if (seg > 0) XMemcpy(cleaned + o, hit, seg);
                o += seg;
                hit = p + XTDMd_HR_SENTINEL_LEN;
            }
            {
                size_t seg = XStrlen(hit);
                if (seg > 0) XMemcpy(cleaned + o, hit, seg);
                o += seg;
            }
            cleaned[o] = '\0';
            XString_assign_with_length_utf8(f->text, cleaned, o);
            XFree_System(cleaned);
        }
    }
}

/** @brief 一张 Markdown 图片规格的源文切片。 */
typedef struct XTDMdImageSpec
{
    int altStart;   /**< alt 切片起点。 */
    int altLen;     /**< alt 切片长度。 */
    int titleStart; /**< title 切片起点（-1=无标题）。 */
    int titleLen;   /**< title 切片长度。 */
    int urlStart;   /**< 目的地切片起点。 */
    int urlLen;     /**< 目的地切片长度。 */
} XTDMdImageSpec;

/** @brief 行首判定（pos 0 或前一字节为换行）。 */
static bool xtdMdAtLineStart(const char* md, int i)
{
    return i == 0 || (i > 0 && md[i - 1] == '\n');
}

/** @brief 若 i 落在代码区（围栏/缩进代码块、行内代码），返回跳过后的位置。
 *  @details 图片 alt/title 回填必须与解析器同视界：围栏/缩进代码块与行内
 *           代码里的 `![a](u)` 不产生图片片段（md4c 按 verbatim 处理，
 *           md4c.c:4767；Qt qtextmarkdownimporter.cpp:409-413 只在
 *           MD_SPAN_IMG 时设 alt/title），若扫描器不跳过，会把同名伪规格
 *           配给后面真正的图片（2026-11-27 T 批终审实测）。 */
static int xtdMdSkipCodeAt(const char* md, int len, int i)
{
    if (!md || i < 0 || i >= len) return i;
    if (xtdMdAtLineStart(md, i)) {
        int p = i;
        int spaces = 0;
        while (p < len && md[p] == ' ' && spaces < 4) { ++p; ++spaces; }
        /* 围栏代码块：<=3 空格 + 3 个以上 ` 或 ~。 */
        if (spaces <= 3 && p + 2 < len && (md[p] == '`' || md[p] == '~')) {
            char fence = md[p];
            int fn = 0;
            int q = p;
            while (q < len && md[q] == fence) { ++fn; ++q; }
            if (fn >= 3) {
                int ls = q;
                while (ls < len) {
                    int le = ls;
                    int s = ls;
                    int sp = 0;
                    int m = 0;
                    int r;
                    while (le < len && md[le] != '\n') ++le;
                    while (s < le && md[s] == ' ' && sp < 4) { ++s; ++sp; }
                    r = s;
                    while (r < le && md[r] == fence) { ++m; ++r; }
                    if (sp <= 3 && m >= fn)
                        return le < len ? le + 1 : len;
                    ls = le < len ? le + 1 : len;
                }
                return len;
            }
        }
        /* 缩进代码块：行首 >=4 空格且前一行为空行/文首。 */
        if (spaces >= 4) {
            bool prevBlank = true;
            if (i > 0) {
                int e = i - 1; /* md[e] == '\n' */
                int s = e - 1;
                int k;
                while (s >= 0 && md[s] != '\n') --s;
                prevBlank = true;
                for (k = s + 1; k < e; ++k) {
                    if (md[k] != ' ' && md[k] != '\t') { prevBlank = false; break; }
                }
            }
            if (prevBlank) {
                int ls = i;
                while (ls < len) {
                    int le = ls;
                    int sp = 0;
                    while (le < len && md[le] != '\n') ++le;
                    while (ls + sp < le && md[ls + sp] == ' ') ++sp;
                    if (sp >= 4 || ls + sp >= le) { /* 缩进行或空行：继续 */
                        ls = le < len ? le + 1 : len;
                        continue;
                    }
                    return ls;
                }
                return len;
            }
        }
        /* 行首但不是围栏/缩进代码：继续走下面的行内代码判定
         * （行首的单反引号行内代码也必须跳过，2026-11-27 实测）。 */
    }
    /* 行内代码：成对反引号（不跨行；单行 span）。 */
    if (md[i] == '`') {
        int n = 1;
        int p = i + n;
        while (i + n < len && md[i + n] == '`') ++n;
        while (p < len) {
            if (md[p] == '`') {
                int m = 1;
                while (p + m < len && md[p + m] == '`') ++m;
                if (m == n) return p + m;
                p += m;
                continue;
            }
            if (md[p] == '\n') return p;
            ++p;
        }
        return len;
    }
    return i;
}

/**
 * @brief 从 pos 起找下一张 `![alt](url "title")` 规格。
 * @details 与解析器同款的简化扫描：alt 跳过 `\\` 转义与反引号串；目的地
 *          支持 `<...>` 包裹与嵌套括号；引号标题 `"…"`/`'…'` 可选。
 * @param pos [in/out] 扫描位置（命中后移到右括号之后）。
 * @return 命中 true。
 */
static bool xtdMdNextImageSpec(const char* md, int len, int* pos,
                               XTDMdImageSpec* out)
{
    int i;
    if (!md || !pos || !out) return false;
    i = *pos;
    while (i + 1 < len) {
        int altStart;
        int j;
        int k;
        int us;
        int ue;
        int ts = -1;
        int tl = 0;
        int t;
        {
            int skip = xtdMdSkipCodeAt(md, len, i);
            if (skip != i) { i = skip; continue; }
        }
        if (md[i] != '!' || md[i + 1] != '[') {
            ++i;
            continue;
        }
        /* 反斜杠转义的 `\!` 不是图片（Qt/md4c 同：转义字符不入图片语法）。 */
        {
            int bs = 0;
            int k = i - 1;
            while (k >= 0 && md[k] == '\\') {
                ++bs;
                --k;
            }
            if ((bs % 2) != 0) {
                ++i;
                continue;
            }
        }
        altStart = i + 2;
        j = altStart;
        while (j < len && md[j] != ']') {
            if (md[j] == '\\' && j + 1 < len) {
                j += 2;
                continue;
            }
            if (md[j] == '`') {
                int m = 0;
                while (j + m < len && md[j + m] == '`') ++m;
                j += m;
                continue;
            }
            ++j;
        }
        if (j >= len) return false;
        if (j + 1 >= len || md[j + 1] != '(') {
            i = j + 1;
            continue;
        }
        k = j + 2;
        while (k < len && (md[k] == ' ' || md[k] == '\t')) ++k;
        if (k < len && md[k] == '<') {
            us = ++k;
            while (k < len && md[k] != '>') ++k;
            ue = k;
            if (k < len) ++k;
        } else {
            int depth = 0;
            us = k;
            while (k < len) {
                char c = md[k];
                if (c == '(') {
                    ++depth;
                } else if (c == ')') {
                    if (depth == 0) break;
                    --depth;
                } else if (c == ' ' || c == '\t') {
                    break;
                } else if (c == '\\' && k + 1 < len) {
                    ++k;
                }
                ++k;
            }
            ue = k;
        }
        t = k;
        while (t < len && (md[t] == ' ' || md[t] == '\t')) ++t;
        if (t < len && (md[t] == '"' || md[t] == '\'')) {
            char q = md[t];
            int u = t + 1;
            int tstart = u;
            while (u < len && md[u] != q) {
                if (md[u] == '\\' && u + 1 < len) ++u;
                ++u;
            }
            if (u < len) {
                ts = tstart;
                tl = u - tstart;
                t = u + 1;
            }
        }
        while (t < len && (md[t] == ' ' || md[t] == '\t')) ++t;
        if (t >= len || md[t] != ')') {
            i = j + 1;
            continue;
        }
        out->altStart = altStart;
        out->altLen = j - altStart;
        out->urlStart = us;
        out->urlLen = ue > us ? ue - us : 0;
        out->titleStart = ts;
        out->titleLen = tl;
        *pos = t + 1;
        return true;
    }
    return false;
}

/** @brief 按 URL 顺序把源文里的图片 alt/title 回填到图片片段。
 *  @details 解析器只在资源命中时建图片片段 ⇒ 用「源文顺序 + URL 相等」
 *           对齐（跳过错过的规格），不会把 alt 配给别的图。 */
static void xtdMdApplyImageMeta(XTextDocument* self, const char* md)
{
    int len;
    int pos = 0;
    int bi;
    if (!self || !md || !self->m_blocks) return;
    len = (int)XStrlen(md);
    if (len <= 0) return;
    for (bi = 0; bi < self->m_blockCount; ++bi) {
        XTDBlock* blk = &self->m_blocks[bi];
        int fi;
        for (fi = 0; fi < (int)blk->fragmentCount; ++fi) {
            XTDFragment* f = &blk->fragments[fi];
            const char* name;
            XTDMdImageSpec spec;
            if (!f->image) continue;
            name = f->imageName ? XString_toUtf8(f->imageName) : NULL;
            if (!name) name = "";
            while (xtdMdNextImageSpec(md, len, &pos, &spec)) {
                if (spec.urlLen == (int)XStrlen(name) &&
                    (spec.urlLen == 0 ||
                     XStrncmp(md + spec.urlStart, name, (size_t)spec.urlLen) ==
                         0)) {
                    char* alt = xtdMdSliceAlloc(md + spec.altStart,
                                                spec.altLen);
                    char* title =
                        spec.titleStart >= 0
                            ? xtdMdSliceAlloc(md + spec.titleStart,
                                              spec.titleLen)
                            : NULL;
                    xtd_fragAssignText(&f->imageAltText, alt);
                    xtd_fragAssignText(&f->imageTitle, title);
                    if (alt) XFree_System(alt);
                    if (title) XFree_System(title);
                    break;
                }
            }
        }
    }
}

void XTextDocument_setMarkdown(XTextDocument* self, const char* markdown,
                                int features)
{
    int parserFeatures;
    char* prepared = NULL;
    int preparedLen = 0;
    if (!self) return;
    /* **位透传**（[NoHTML 位消费 2026-11-30]）：Qt setMarkdown 的 features
     * 原样传给导入器（qtextdocument.cpp:3725-3727
     * `QTextMarkdownImporter(this, features).import(markdown)`——位组合
     * 不折叠）；本框架解析器消费同一组位（XMarkdownFeature 与
     * XTextDocumentMarkdownFeature 数值同源，见 XMarkdownParser.h:323-346）：
     * - GitHub 档位本身 = Tables/StrikeThrough/宽容自动链接/Tasklists/
     *   Underline/FrontMatter 的位组合，CommonMark=0——档位语义由解析器
     *   按位判定，入口无需再折算；
     * - **档外位（NoHTML 0x60、NoIndentedCodeBlocks 0x10、
     *   PermissiveATXHeaders 0x2、CollapseWhitespace 0x1 等）原样透传**。
     *   原实现把 features 折叠成两档位之一 ⇒ 档外位在文档入口零消费
     *   （AC15 L4302 确认的可施工点；分野锁
     *   XTextDocumentApi.markdownNoHtmlInlineSpanDivide /
     *   markdownNoHtmlBlockDivide / markdownFeatureBitsPassThrough）。 */
    parserFeatures = features;
    /* 解析器内部：先 clear（清撤销史）→ 单编辑块内逐块写入 ⇒ 整次导入
     * 恰好一步撤销（Qt setMarkdown 同口径，探针见 XMarkdownParser.h）。 */
    /* [textdoc 2026-11-26] 水平线：解析前把独立主题分隔行换成哨兵段，
     * 解析后回填 isHorizontalRule（模型无块属性表，见上方注释）。
     * 无替换时 prepared==NULL，直接解析原文。 */
    if (markdown && markdown[0])
        prepared = xtdMdPreprocessHr(markdown, (int)XStrlen(markdown),
                                     &preparedLen);
    XMarkdownParser_parse_utf8(prepared ? prepared : markdown, self,
                               parserFeatures);
    if (prepared) {
        xtdMdApplyHrSentinels(self);
        XFree_System(prepared);
    }
    /* [textdoc 2026-11-26] 图片 alt/title：解析后按 URL 回填片段槽位。 */
    if (markdown) xtdMdApplyImageMeta(self, markdown);
}

/* ---- Markdown 序列化器（对标 QTextMarkdownWriter，qtextmarkdownwriter.cpp） */

/** @brief 输出缓冲（线性增长；失败即停写，不半途产出坏串）。 */
typedef struct XTDMdBuf
{
    char*  m_data;
    size_t m_len;
    size_t m_cap;
} XTDMdBuf;

static bool xtdMdReserve(XTDMdBuf* b, size_t extra)
{
    size_t need;
    size_t cap;
    char* grown;
    if (!b) return false;
    need = b->m_len + extra + 1;
    if (need <= b->m_cap) return true;
    cap = b->m_cap ? b->m_cap : 256;
    while (cap < need) cap *= 2;
    grown = (char*)XRealloc_System(b->m_data, cap);
    if (!grown) return false;
    b->m_data = grown;
    b->m_cap = cap;
    return true;
}

static void xtdMdPut(XTDMdBuf* b, const char* s, size_t n)
{
    if (!b || !s || n == 0) return;
    if (!xtdMdReserve(b, n)) return;
    XMemcpy(b->m_data + b->m_len, s, n);
    b->m_len += n;
    b->m_data[b->m_len] = '\0';
}

static void xtdMdPutStr(XTDMdBuf* b, const char* s)
{
    if (!s) return;
    xtdMdPut(b, s, XStrlen(s));
}

static void xtdMdPutChar(XTDMdBuf* b, char c)
{
    xtdMdPut(b, &c, 1);
}

static void xtdMdPutRepeat(XTDMdBuf* b, char c, int n)
{
    int i;
    for (i = 0; i < n; ++i) xtdMdPutChar(b, c);
}

/** @brief Qt 正则 [/\w] 的等价判定（字母/数字/下划线/斜杠）。 */
static bool xtdMdIsWordChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '/';
}

/** @brief 是否 Markdown 特殊字符（Qt 的 [<![`&*] 集合）。 */
static bool xtdMdIsSpecialChar(char c)
{
    return c == '<' || c == '!' || c == '[' || c == '`' || c == '&' ||
           c == '*';
}

/**
 * @brief 转义片段文本（Qt escapeSpecialCharacters +
 *        maybeEscapeFirstChar，qtextmarkdownwriter.cpp:346-393）。
 * @details ① 反斜杠先加倍；② 特殊字符串（[<![`&]*）后紧跟 [/\w] 时，
 *          在整串前加一个反斜杠（Qt 正则 [<![`&]+[/\w]，一次匹配加一
 *          个反斜杠）；③ 行首特殊字符（#*+-）或数字列表模式
 *          （\d+[.)]\s）在其位置加反斜杠（Qt maybeEscapeFirstChar）。
 * @param     raw 原始文本（借用）。
 * @param     outLen 输出转义后字节数（可为 NULL）。
 * @return    堆分配转义串（调用方 XFree_System 释放）；失败 NULL。
 */
static char* xtdMdEscapeAlloc(const char* raw, int* outLen)
{
    size_t n = raw ? XStrlen(raw) : 0;
    size_t cap = n * 2 + 16;
    char* buf = (char*)XMalloc_System(cap);
    size_t o = 0;
    size_t i = 0;
    if (!buf) return NULL;
    /* ③ 行首转义先行判定（Qt：对 trimmed 后的首字符判定，转义位置用
     *    原串索引）。 */
    {
        size_t t = 0;
        while (t < n && (raw[t] == ' ' || raw[t] == '\t')) t++;
        if (t < n && (raw[t] == '#' || raw[t] == '*' || raw[t] == '+' ||
                       raw[t] == '-')) {
            XMemcpy(buf + o, raw, t); o += t;
            buf[o++] = '\\';
            XMemcpy(buf + o, raw + t + 1, n - t - 1); o += n - t - 1;
            buf[o] = '\0';
            if (outLen) *outLen = (int)o;
            return buf;
        }
        {
            size_t j = t;
            while (j < n && raw[j] >= '0' && raw[j] <= '9') j++;
            if (j > t && j + 1 < n && (raw[j] == '.' || raw[j] == ')') &&
                (raw[j + 1] == ' ' || raw[j + 1] == '\t')) {
                XMemcpy(buf + o, raw, j); o += j;
                buf[o++] = '\\';
                XMemcpy(buf + o, raw + j, n - j); o += n - j;
                buf[o] = '\0';
                if (outLen) *outLen = (int)o;
                return buf;
            }
        }
    }
    /* ① + ② */
    while (i < n) {
        char c = raw[i];
        if (c == '\\') {
            buf[o++] = '\\'; buf[o++] = '\\';
            ++i;
            continue;
        }
        if (xtdMdIsSpecialChar(c)) {
            size_t k = i;
            while (k < n && xtdMdIsSpecialChar(raw[k])) k++;
            if (k < n && xtdMdIsWordChar(raw[k])) {
                buf[o++] = '\\';
                XMemcpy(buf + o, raw + i, k - i); o += k - i;
                i = k;
                continue;
            }
        }
        buf[o++] = c;
        ++i;
    }
    buf[o] = '\0';
    if (outLen) *outLen = (int)o;
    return buf;
}

/** @brief 片段等宽判定（Qt: fontInfo.fixedPitch() ||
 *         fmt.fontFixedPitch()，qtextmarkdownwriter.cpp:508）。 */
static bool xtdMdFragIsMono(const XTDFragment* f)
{
    const char* fam;
    size_t i;
    if (!f) return false;
    fam = f->fmt.fontFamily ? XString_toUtf8(f->fmt.fontFamily) : NULL;
    if (!fam || !fam[0]) return false;
    /* 本框架的等宽字族承载：Markdown 导入器写 "monospace"
     * （qtmi.cpp:607 QFontDatabase::systemFont(FixedFont) 同族）。 */
    {
        static const char* const kMono[] = { "monospace", "courier",
                                            "courier new", "fixed",
                                            "monaco" };
        size_t k;
        for (k = 0; k < sizeof(kMono) / sizeof(kMono[0]); ++k) {
            const char* m = kMono[k];
            size_t ml = XStrlen(m);
            if (XStrlen(fam) != ml) continue;
            for (i = 0; i < ml; ++i) {
                char a = fam[i];
                char b = m[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                if (a != b) break;
            }
            if (i == ml) return true;
        }
    }
    return false;
}

/** @brief 相邻反引号数（Qt adjacentBackticksCount，
 *         qtextmarkdownwriter.cpp:311-327）。 */
static int xtdMdAdjacentBackticks(const char* s, int len)
{
    int start = -1;
    int ret = 0;
    int i;
    if (!s || len <= 0) return 0;
    for (i = 0; i < len; ++i) {
        if (s[i] == '`') {
            if (start < 0) start = i;
        } else if (start >= 0) {
            if (i - start > ret) ret = i - start;
            start = -1;
        }
    }
    if (s[len - 1] == '`') {
        int n = len - start;
        if (n > ret) ret = n;
    }
    return ret;
}

/** @brief 块纯文本长度（字节；不含块分隔符；图片片段计 0）。 */
static int xtdMdBlockTextLen(const XTDBlock* blk)
{
    int total = 0;
    int j;
    if (!blk) return 0;
    for (j = 0; j < (int)blk->fragmentCount; ++j) {
        const XTDFragment* f = &blk->fragments[j];
        if (f->image) continue;
        total += (int)XStrlen(xtd_fragText(f));
    }
    return total;
}

/** @brief 块是否整块等宽（围栏代码块判定：全部片段等宽）。 */
static bool xtdMdBlockIsCode(const XTDBlock* blk)
{
    int j;
    if (!blk || blk->fragmentCount == 0) return false;
    for (j = 0; j < (int)blk->fragmentCount; ++j) {
        if (!xtdMdFragIsMono(&blk->fragments[j])) return false;
    }
    return true;
}

/** @brief 链接是否为「文本 == href 且带协议」（Qt 的 <href> 简写分支）。 */
static bool xtdMdHrefHasScheme(const char* href)
{
    if (!href) return false;
    if (XStrncmp(href, "mailto:", 7) == 0) return true;
    return XStrstr(href, "://") != NULL;
}

/** @brief 行内标记缓冲容量（反引号数随文本相邻反引号增长 → 有界截断）。 */
#define XTDMd_MARKER_MAX 64

/**
 * @brief      向行内标记缓冲追加一个字符（**越界即丢**，不越界写）。
 * @details    反引号包裹数 = 文本内相邻反引号数 + 1（Qt
 *             adjacentBackticksCount + 1，qtextmarkdownwriter.cpp:551-553）
 *             ——文本里的反引号可以任意多，故标记缓冲必须有界。
 * @param      buf  标记缓冲（容量 XTDMd_MARKER_MAX）。
 * @param      len  当前长度（原地推进）。
 * @param      c    待追加字符。
 */
static void xtdMdMarkerPut(char* buf, int* len, char c)
{
    if (!buf || !len) return;
    if (*len >= XTDMd_MARKER_MAX - 1) return; /* 满 ⇒ 丢弃（不越界）。 */
    buf[(*len)++] = c;
}

/** @brief Qt QTextMarkdownWriter 的折行列宽常量（qtextmarkdownwriter.cpp:412）。 */
#define XTDMd_COLUMN_LIMIT 80

/** @brief UTF-8 码点起始字节 → 该码点字节数（非法/截断按 1 计）。 */
static int xtdMdUtf8Step(const char* s, int len, int b)
{
    unsigned char c;
    int n;
    if (!s || b < 0 || b >= len) return 1;
    c = (unsigned char)s[b];
    if (c < 0x80) return 1;
    else if ((c & 0xE0) == 0xC0) n = 2;
    else if ((c & 0xF0) == 0xE0) n = 3;
    else if ((c & 0xF8) == 0xF0) n = 4;
    else return 1;
    if (b + n > len) return 1;
    return n;
}

/** @brief 统计 [b,e) 的 UTF-8 码点数（**折行列宽单位**）。
 *  @note Qt 的 col 按 QString（UTF-16 码元）计数；本层按码点计数——
 *        BMP 内逐一相等，增补平面字符 Qt 计 2 本层计 1（登记差异）。 */
static int xtdMdColsIn(const char* s, int b, int e)
{
    int n = 0;
    if (!s || e > (int)XStrlen(s)) e = s ? (int)XStrlen(s) : 0;
    while (b < e) {
        b += xtdMdUtf8Step(s, e, b);
        ++n;
    }
    return n;
}

/** @brief 从字节 b 起前进 cols 个码点后的字节下标（越界返回 len）。 */
static int xtdMdAdvanceCols(const char* s, int len, int b, int cols)
{
    while (b < len && cols > 0) {
        b += xtdMdUtf8Step(s, len, b);
        --cols;
    }
    return b;
}

/**
 * @brief 解码 b 处 UTF-8 码点（校验续字节；非法/截断序列回退 U+FFFD）。
 * @details 80 列折行的空白判定必须以**码点**为单位：Qt 在 QString 的
 *          UTF-16 码元上跑 `QChar::isSpace()`（qtextmarkdownwriter.cpp:265），
 *          而 UTF-8 里 NBSP(0xA0)/EN QUAD(0x2000)/IDEOGRAPHIC SPACE(0x3000)
 *          都是多字节序列——逐字节与 ' '/'\t' 比较永远匹配不到（本函数
 *          补的就是这一层解码）。
 * @param s 文本。
 * @param len 文本字节数。
 * @param b 码点起始字节下标。
 * @param step 出参：该码点占用的字节数（>=1；非法序列按 1）。
 * @return 码点值；非法/截断序列返回 U+FFFD——**不**返回原始字节值，否则
 *         孤立字节 0x85 会被误判成 NEL(U+0085) 空白。
 */
static unsigned int xtdMdUtf8Code(const char* s, int len, int b, int* step)
{
    unsigned char c0;
    unsigned int cp;
    int n;
    int i;
    if (!s || b < 0 || b >= len) {
        if (step) *step = 1;
        return 0xFFFDu;
    }
    c0 = (unsigned char)s[b];
    n = xtdMdUtf8Step(s, len, b);
    if (n > 1) {
        for (i = 1; i < n; ++i) {
            if (((unsigned char)s[b + i] & 0xC0u) != 0x80u) break;
        }
        if (i < n) n = 1; /* 续字节非法 ⇒ 回退单字节（且不当码点用）。 */
    }
    if (n == 1) {
        if (step) *step = 1;
        return (c0 < 0x80u) ? (unsigned int)c0 : 0xFFFDu;
    }
    if (step) *step = n;
    if (n == 2) {
        cp = ((unsigned int)(c0 & 0x1Fu) << 6) |
             (unsigned int)((unsigned char)s[b + 1] & 0x3Fu);
    } else if (n == 3) {
        cp = ((unsigned int)(c0 & 0x0Fu) << 12) |
             ((unsigned int)((unsigned char)s[b + 1] & 0x3Fu) << 6) |
             (unsigned int)((unsigned char)s[b + 2] & 0x3Fu);
    } else {
        cp = ((unsigned int)(c0 & 0x07u) << 18) |
             ((unsigned int)((unsigned char)s[b + 1] & 0x3Fu) << 12) |
             ((unsigned int)((unsigned char)s[b + 2] & 0x3Fu) << 6) |
             (unsigned int)((unsigned char)s[b + 3] & 0x3Fu);
    }
    /* 拒绝过长编码/代理区/越界码点（同样回退单字节，不参与空白判定）。 */
    if ((n == 2 && cp < 0x80u) || (n == 3 && cp < 0x800u) ||
        (n == 4 && cp < 0x10000u) || cp > 0x10FFFFu ||
        (cp >= 0xD800u && cp <= 0xDFFFu)) {
        if (step) *step = 1;
        return 0xFFFDu;
    }
    return cp;
}

/**
 * @brief 码点是否 Qt `QChar::isSpace()`（qchar.h:554-559 的全集）。
 * @details Qt 判据 = `0x20 ∨ [0x09,0x0D] ∨ (0x85 ∨ 0xA0 ∨ 类别 Zs/Zl/Zp)`
 *          （qchar.h:554-559）⇒ 除 ASCII 空白外还含 NBSP(0xA0)、
 *          OGHAM SPACE MARK(0x1680)、EN QUAD..HAIR SPACE(0x2000..0x200A)、
 *          NARROW NO-BREAK(0x202F)、MEDIUM MATHEMATICAL(0x205F)、
 *          IDEOGRAPHIC SPACE(0x3000) 与 NEL(0x85)/LINE SEP(0x2028)/
 *          PARA SEP(0x2029)。
 *          本层委托框架 `XChar_isSpace_2`（uint32 口径 ⇒ 增补平面恒 false，
 *          与 Qt 无增补平面空白一致）；该框架实现（XChar.c:552-558）相对
 *          Qt 缺 NEL/OGHAM/LINE SEP/PARA SEP 四个码点 ⇒ 在此补齐（XChar.c
 *          不在本流可改文件内，登记为框架侧待补）。
 */
static bool xtdMdIsQtSpace(unsigned int cp)
{
    if (cp == 0x0085u || cp == 0x1680u || cp == 0x2028u || cp == 0x2029u)
        return true;
    return XChar_isSpace_2((uint32_t)cp);
}

/**
 * @brief 行首需转义的字节插入点（无需要返回 -1）。
 * @details 对标 Qt `maybeEscapeFirstChar`（qtextmarkdownwriter.cpp:299-317）：
 *          ① 去掉行首空白后首字符 ∈ "#*+-" ⇒ 在该位置插反斜杠；
 *          ② 否则 `\d+[.)]\s` 起于行首 ⇒ 在 '.'/')' 之前插反斜杠。
 */
static int xtdMdLineStartEscapePos(const char* s, int len)
{
    int t = 0;
    int j;
    if (!s || len <= 0) return -1;
    while (t < len && (s[t] == ' ' || s[t] == '\t')) ++t;
    if (t < len && (s[t] == '#' || s[t] == '*' || s[t] == '+' ||
                    s[t] == '-'))
        return t;
    j = t;
    while (j < len && s[j] >= '0' && s[j] <= '9') ++j;
    if (j > t && j + 1 < len && (s[j] == '.' || s[j] == ')') &&
        (s[j + 1] == ' ' || s[j + 1] == '\t'))
        return j;
    return -1;
}

/** @brief 按行首转义规则写一段文本（对标 Qt 折行续段的
 *         `maybeEscapeFirstChar(subfrag)`，qtextmarkdownwriter.cpp:683-684）。 */
static void xtdMdPutLineStart(XTDMdBuf* out, const char* s, int len)
{
    int pos;
    if (!out || !s || len <= 0) return;
    pos = xtdMdLineStartEscapePos(s, len);
    if (pos < 0) {
        xtdMdPut(out, s, (size_t)len);
        return;
    }
    if (pos > 0) xtdMdPut(out, s, (size_t)pos);
    xtdMdPutChar(out, '\\');
    xtdMdPut(out, s + pos, (size_t)(len - pos));
}

/**
 * @brief 折行写一段已转义文本（Qt writeBlock 的逐片段折行子集，
 *        qtextmarkdownwriter.cpp:646-695）。
 * @details 与 Qt 同款的三个分支：
 *          ① 行首已到 80 列 ⇒ 重写标记 + 换行 + 续行前缀 + 跳过行首空白
 *             （空白判据 = Qt `QChar::isSpace()` 全集，不是只有 ASCII
 *             空格/制表；qtextmarkdownwriter.cpp:265/655）；
 *          ② 向后 80-col 列内无空白（nearestWordWrapIndex<0）⇒ 在**整段
 *             之前**换行再整段输出（Qt 的 wi<0 分支；纯数字/长单词段落
 *             因此输出以换行开头）；
 *          ③ 否则折在最近的空白处，**该空白被丢弃**（Qt `i = j + 1`）。
 *          另外复刻 Qt 的一个边界：若最近空白落在本段起点之前（`wi < i`），
 *          则不折行、写完 80-col 列的切片后跳过断点处一个码点
 *          （qtextmarkdownwriter.cpp:665-695 的 `i = j + 1` 直接前进）。
 * @param out 输出缓冲。
 * @param text 片段文本（已转义，非 NUL 结尾时以 len 为准）。
 * @param len 文本字节数。
 * @param markers 行首标记串（可为空串；首段/行首重写用）。
 * @param markerLen 标记串字节数。
 * @param endingMarkers [in/out] 块内「已有格式收口」标志（Qt 同名局部量：
 *        收口发生在别的片段时，wi<0 分支要先把标记落盘再换行）。
 * @param col 当前列（进入时已含已写的行首前缀）。
 * @param wrapIndent 续行前缀串（引用 "> " 等；可为 NULL）。
 * @param indentCols 续行前缀中**空格部分**的列数（Qt m_wrappedLineIndent——
 *        折行后 Qt 把 col 置为该值，不含引用前缀；此处同口径）。
 * @return 写完后的列。
 */
static int xtdMdWriteWrappedText(XTDMdBuf* out, const char* text, int len,
                                 const char* markers, int markerLen,
                                 bool* endingMarkers, int col,
                                 const char* wrapIndent, int indentCols)
{
    int iB = 0;
    int mLen = markerLen;
    bool first = true;
    int wrapLen = wrapIndent ? (int)XStrlen(wrapIndent) : 0;
    if (!out || !text || len <= 0) return col;
    while (iB < len) {
        int target;
        int lastSp = -1;
        int jByte;
        bool breaking = false;
        bool unbreakable = false;
        int k;
        if (col >= XTDMd_COLUMN_LIMIT) {
            if (mLen > 0) xtdMdPut(out, markers, (size_t)mLen);
            mLen = 0;
            xtdMdPutChar(out, '\n');
            if (wrapLen > 0) xtdMdPutStr(out, wrapIndent);
            col = indentCols;
            /* 行首空白按 Qt `QChar::isSpace()` 跳过
             * （qtextmarkdownwriter.cpp:655 `fragmentText[i].isSpace()`）：
             * NBSP/EN QUAD/…/IDEOGRAPHIC SPACE 都是空白，不是只有 ASCII
             * 空格/制表（UTF-8 多字节 ⇒ 按码点解码前进）。 */
            while (iB < len) {
                int spStep = 1;
                unsigned int sp = xtdMdUtf8Code(text, len, iB, &spStep);
                if (!xtdMdIsQtSpace(sp)) break;
                iB += spStep;
            }
            if (iB >= len) break;
        }
        target = xtdMdAdvanceCols(text, len, iB,
                                  XTDMd_COLUMN_LIMIT - col);
        if (target >= len) {
            jByte = len;
        } else {
            /* Qt `nearestWordWrapIndex`（qtextmarkdownwriter.cpp:255-272）
             * 在 80 列窗口内回扫 `QChar::isSpace()`：UTF-8 下必须按码点
             * 解码判定（NBSP/EN QUAD/IDEOGRAPHIC SPACE 是多字节，逐字节
             * 比 ' '/'\t' 永远匹配不到），并记录码点**起始字节**——折点
             * 之后 `i = j + 1` 由 xtdMdAdvanceCols 跳整个码点，空白丢弃
             * 语义不变。target 是码点边界，扫描上界即窗口内码点起点。 */
            for (k = 0; k < target; ) {
                int spStep = 1;
                unsigned int sp = xtdMdUtf8Code(text, len, k, &spStep);
                if (xtdMdIsQtSpace(sp)) lastSp = k;
                k += spStep;
            }
            if (lastSp < 0) {
                /* ② 无空白可折：整段前换行（Qt：`j = fragLen`）。 */
                unbreakable = true;
                jByte = len;
            } else if (lastSp >= iB) {
                /* ③ 折在空白处；空白丢弃。 */
                jByte = lastSp;
                breaking = true;
            } else {
                jByte = target;
            }
        }
        if (unbreakable) {
            if (endingMarkers && *endingMarkers && mLen > 0) {
                xtdMdPut(out, markers, (size_t)mLen);
                mLen = 0;
            }
            xtdMdPutChar(out, '\n');
            if (wrapLen > 0) xtdMdPutStr(out, wrapIndent);
            col = indentCols;
        }
        if (first) {
            if (mLen > 0) {
                xtdMdPut(out, markers, (size_t)mLen);
                col += mLen;
            }
            first = false;
        }
        if (col == indentCols) {
            xtdMdPutLineStart(out, text + iB, jByte - iB);
        } else {
            xtdMdPut(out, text + iB, (size_t)(jByte - iB));
        }
        if (breaking) {
            xtdMdPutChar(out, '\n');
            if (wrapLen > 0) xtdMdPutStr(out, wrapIndent);
            col = indentCols;
        } else {
            col += xtdMdColsIn(text, iB, jByte);
        }
        if (jByte >= len) break;
        iB = xtdMdAdvanceCols(text, len, jByte, 1); /* Qt：`i = j + 1`。 */
    }
    return col;
}

/**
 * @brief 写块内联内容（Qt QTextMarkdownWriter::writeBlock 的片段循环子集，
 *        qtextmarkdownwriter.cpp:474-700）。
 * @details 标记状态机与 Qt 同款：粗 **、斜 *、下划线 _、删除线 ~~、
 *          等宽 `；**按片段格式变化开/闭**（变化即切换标记），块尾统一
 *          收口（等宽 → 粗 → 斜 → 下划线 → 删除线，Qt 收口顺序）。
 *          链接片段按 Qt 的两分支：文本 == href 且 href 带协议 ⇒
 *          `<href>`；否则 `[text](href)`。图片片段 ⇒
 *          `![alt](name "title")`（alt 空 ⇒ "image"；title 非空才写，
 *          qtextmarkdownwriter.cpp:562-575）。
 *          **折行**（wrap=true）：图片/链接按整串长度、文本按标记 + 文本
 *          长度参与 80 列判定（Qt 同段）。
 * @param     out 输出缓冲。
 * @param     blk 块。
 * @param     ignoreFormat 忽略行内格式（表头行；Qt 表格分支同款）。
 * @param     inHeading 标题块（Qt：标题内不写粗/斜标记）。
 * @param     wrap 是否折行（Qt writeBlock 的 wrap 实参：表格格内 false）。
 * @param     startCol 进入时的列（= 已写出的行首前缀长度）。
 * @param     wrapIndent 续行前缀串（引用块 "> " 等；NULL=空）。
 * @param     indentCols 续行前缀空格列数（Qt m_wrappedLineIndent）。
 * @return    写入的字符数（Qt 的 col 口径：标记 + 文本）。
 */
static int xtdMdWriteInline(XTDMdBuf* out, const XTDBlock* blk,
                             bool ignoreFormat, bool inHeading, bool wrap,
                             int startCol, const char* wrapIndent,
                             int indentCols)
{
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strikeOut = false;
    bool mono = false;
    bool startsOrEndsWithBacktick = false;
    bool endingMarkers = false;
    int backticks = 1;
    int col = startCol;
    int j;
    if (!blk) return 0;
    for (j = 0; j < (int)blk->fragmentCount; ++j) {
        const XTDFragment* f = &blk->fragments[j];
        const char* raw;
        char* esc;
        int escLen = 0;
        const char* text;
        bool monoFrag;
        char markers[XTDMd_MARKER_MAX];
        int markerLen = 0;
        const char* href;

        raw = f->text ? XString_toUtf8(f->text) : NULL;
        if (!raw) raw = "";
        if (f->image) {
            /* 图片：![alt](name "title")（Qt qtextmarkdownwriter.cpp:562-575）。 */
            const char* name = f->imageName ? XString_toUtf8(f->imageName)
                                            : NULL;
            const char* alt = f->imageAltText ? XString_toUtf8(f->imageAltText)
                                              : NULL;
            const char* title = f->imageTitle ? XString_toUtf8(f->imageTitle)
                                              : NULL;
            int sCols;
            if (!alt || !alt[0]) alt = "image"; /* Qt：desc.isEmpty() ⇒ "image"。 */
            sCols = 2 + xtdMdColsIn(alt, 0, (int)XStrlen(alt)) + 2 +
                    (name ? xtdMdColsIn(name, 0, (int)XStrlen(name)) : 0);
            if (title && title[0])
                sCols += 1 + 1 + xtdMdColsIn(title, 0, (int)XStrlen(title)) + 1;
            sCols += 1; /* ')'。 */
            if (wrap && col + sCols > XTDMd_COLUMN_LIMIT) {
                xtdMdPutChar(out, '\n');
                if (wrapIndent && wrapIndent[0]) xtdMdPutStr(out, wrapIndent);
                col = indentCols;
            }
            xtdMdPutStr(out, "![");
            xtdMdPutStr(out, alt);
            xtdMdPutStr(out, "](");
            if (name) xtdMdPutStr(out, name);
            if (title && title[0]) {
                xtdMdPutChar(out, ' ');
                xtdMdPutChar(out, '"');
                xtdMdPutStr(out, title);
                xtdMdPutChar(out, '"');
            }
            xtdMdPutChar(out, ')');
            col += sCols;
            continue;
        }
        href = f->fmt.anchorHref ? XString_toUtf8(f->fmt.anchorHref) : NULL;
        if (href && href[0]) {
            /* 链接片段：文本单独转义（Qt：escapeSpecialCharacters 作用于
             * fragmentText，链接文本另走 [text](href) 拼接）。 */
            esc = xtdMdEscapeAlloc(raw, &escLen);
            text = esc ? esc : raw;
            /* Qt：href == fragmentText 且带协议 ⇒ <href>。 */
            if (XStrlen(text) == XStrlen(href) &&
                XStrncmp(text, href, XStrlen(href)) == 0 &&
                xtdMdHrefHasScheme(href)) {
                int sCols = xtdMdColsIn(href, 0, (int)XStrlen(href)) + 2;
                if (wrap && col + sCols > XTDMd_COLUMN_LIMIT) {
                    xtdMdPutChar(out, '\n');
                    if (wrapIndent && wrapIndent[0])
                        xtdMdPutStr(out, wrapIndent);
                    col = indentCols;
                }
                xtdMdPutChar(out, '<');
                xtdMdPutStr(out, href);
                xtdMdPutChar(out, '>');
                col += sCols;
            } else {
                int sCols = 1 + xtdMdColsIn(text, 0, escLen) + 2 +
                            xtdMdColsIn(href, 0, (int)XStrlen(href)) + 1;
                if (wrap && col + sCols > XTDMd_COLUMN_LIMIT) {
                    xtdMdPutChar(out, '\n');
                    if (wrapIndent && wrapIndent[0])
                        xtdMdPutStr(out, wrapIndent);
                    col = indentCols;
                }
                xtdMdPutChar(out, '[');
                xtdMdPut(out, text, (size_t)escLen);
                xtdMdPutStr(out, "](");
                xtdMdPutStr(out, href);
                xtdMdPutChar(out, ')');
                col += sCols;
            }
            if (esc) XFree_System(esc);
            continue;
        }
        esc = xtdMdEscapeAlloc(raw, &escLen);
        text = esc ? esc : raw;
        monoFrag = xtdMdFragIsMono(f);
        if (escLen > 0 && (text[0] == '`' || text[escLen - 1] == '`'))
            startsOrEndsWithBacktick = true;
        if (!ignoreFormat) {
            if (monoFrag != mono) {
                if (monoFrag) {
                    backticks = xtdMdAdjacentBackticks(text, escLen) + 1;
                } else {
                    backticks = 1;
                    endingMarkers = true; /* Qt：关等宽 ⇒ endingMarkers。 */
                }
                {
                    int k;
                    for (k = 0; k < backticks; ++k)
                        xtdMdMarkerPut(markers, &markerLen, '`');
                }
                if (startsOrEndsWithBacktick)
                    xtdMdMarkerPut(markers, &markerLen, ' ');
                mono = monoFrag;
            }
            if (!inHeading && !mono) {
                if ((f->fmt.bold != 0) != bold) {
                    xtdMdMarkerPut(markers, &markerLen, '*');
                    xtdMdMarkerPut(markers, &markerLen, '*');
                    bold = (f->fmt.bold != 0);
                    if (!bold) endingMarkers = true;
                }
                if ((f->fmt.italic != 0) != italic) {
                    xtdMdMarkerPut(markers, &markerLen, '*');
                    italic = (f->fmt.italic != 0);
                    if (!italic) endingMarkers = true;
                }
                if ((f->fmt.strikeOut != 0) != strikeOut) {
                    xtdMdMarkerPut(markers, &markerLen, '~');
                    xtdMdMarkerPut(markers, &markerLen, '~');
                    strikeOut = (f->fmt.strikeOut != 0);
                    if (!strikeOut) endingMarkers = true;
                }
                if ((f->fmt.underline != 0) != underline) {
                    xtdMdMarkerPut(markers, &markerLen, '_');
                    underline = (f->fmt.underline != 0);
                    if (!underline) endingMarkers = true;
                }
            }
        }
        markers[markerLen] = '\0';
        {
            int textCols = xtdMdColsIn(text, 0, escLen);
            if (!wrap ||
                col + markerLen * 2 + textCols <= XTDMd_COLUMN_LIMIT) {
                if (markerLen > 0) {
                    xtdMdPut(out, markers, (size_t)markerLen);
                    col += markerLen;
                }
                xtdMdPut(out, text, (size_t)escLen);
                col += textCols;
            } else {
                col = xtdMdWriteWrappedText(out, text, escLen, markers,
                                            markerLen, &endingMarkers, col,
                                            wrapIndent, indentCols);
            }
        }
        if (esc) XFree_System(esc);
    }
    /* 块尾收口（Qt 顺序：等宽 → 粗 → 斜 → 下划线 → 删除线）。 */
    if (mono) {
        if (startsOrEndsWithBacktick) {
            xtdMdPutChar(out, ' ');
            col += 1;
        }
        {
            int k;
            for (k = 0; k < backticks; ++k) xtdMdPutChar(out, '`');
        }
        col += backticks;
    }
    if (bold) { xtdMdPutStr(out, "**"); col += 2; }
    if (italic) { xtdMdPutChar(out, '*'); col += 1; }
    if (underline) { xtdMdPutChar(out, '_'); col += 1; }
    if (strikeOut) { xtdMdPutStr(out, "~~"); col += 2; }
    return col;
}

/** @brief 写表格（Qt QTextMarkdownWriter::writeFrame 的表格分支，
 *         qtextmarkdownwriter.cpp:145-240 + :246-330）。
 * @details 形态：首个格前写 "\n|"；表头行之后写分隔行（"|-"×列宽）；
 *         每格内容后按列宽补空格再补 "|"；表尾写 "\n\n"。
 *         列宽 = 该列各格**纯文本**长度最大值（Qt 用 block.text().size()
 *         ——不含行内标记）。 */
static void xtdMdWriteTable(XTDMdBuf* out, const XTextDocument* doc,
                            int tableIndex)
{
    const XTDTable* t;
    int widths[XTD_MAX_TABLE_ROWS];
    int prevRow = -1;
    int r;
    int c;
    if (!doc || tableIndex < 0 || tableIndex >= doc->m_tableCount) return;
    t = &doc->m_tables[tableIndex];
    for (c = 0; c < XTD_MAX_TABLE_ROWS; ++c) widths[c] = 0;
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < t->columns && c < XTD_MAX_TABLE_ROWS; ++c) {
            int bi = t->cells[r * t->columns + c].blockIndex;
            int len;
            if (bi < 0 || bi >= doc->m_blockCount) continue;
            len = xtdMdBlockTextLen(&doc->m_blocks[bi]);
            if (len > widths[c]) widths[c] = len;
        }
    }
    for (r = 0; r < t->rows; ++r) {
        for (c = 0; c < t->columns; ++c) {
            int bi = t->cells[r * t->columns + c].blockIndex;
            const XTDBlock* blk =
                (bi >= 0 && bi < doc->m_blockCount) ? &doc->m_blocks[bi]
                                                    : NULL;
            int cellLen = blk ? xtdMdBlockTextLen(blk) : 0;
            int col = 0;
            int pad;
            if (r != prevRow) {
                if (prevRow == 0) {
                    /* 表头行之后：分隔行（Qt：tableRow==0 分支）。 */
                    int c2;
                    xtdMdPutChar(out, '\n');
                    for (c2 = 0; c2 < t->columns && c2 < XTD_MAX_TABLE_ROWS;
                         ++c2) {
                        xtdMdPutChar(out, '|');
                        xtdMdPutRepeat(out, '-', widths[c2]);
                    }
                    xtdMdPutChar(out, '|');
                }
                xtdMdPutChar(out, '\n');
                xtdMdPutChar(out, '|');
                prevRow = r;
            }
            if (blk) {
                /* Qt：表格格内 writeBlock(wrap=false, ignoreFormat=r==0)。 */
                col = xtdMdWriteInline(out, blk, (r == 0) /*ignoreFormat*/,
                                       false, false /*wrap*/, 0, NULL, 0);
            }
            (void)col;
            pad = widths[c] - cellLen;
            if (pad > 0) xtdMdPutRepeat(out, ' ', pad);
            xtdMdPutChar(out, '|');
        }
    }
    xtdMdPutStr(out, "\n\n");
}

char* XTextDocument_toMarkdown(const XTextDocument* self, int features)
{
    XTDMdBuf out;
    int listCount[16];
    bool inCode = false;
    bool lastWasList = false;
    int bi;
    int k;

    if (!self) return NULL;
    XMemset(&out, 0, sizeof(out));
    for (k = 0; k < 16; ++k) listCount[k] = 0;

    /* [L4310 2026-12-01] features 消费（Qt writer 的唯一输出效应位）：
       FrontMatter 位（0x100000 = XMarkdownFeature_FrontMatter，GitHub 档
       含它）且 metaInformation(FrontMatter) 非空 ⇒ 正文前输出
       `---\n` + fm（缺尾换行补）+ `---\n`。形态照
       qtextmarkdownwriter.cpp:82-92 writeFrontMatter（`fm.isEmpty() ||
       !featureEnabled` 早退；qtmw_Newline='\n' :28）；writeAll :37-44
       **先** FrontMatter 后正文。NoHTML 0x20|0x40 是读取端位，writer 不
       消费（Qt m_features 全文件仅 ctor 存储 + 该 testFlag :84-85 同）。 */
    if (features & (int)XMarkdownFeature_FrontMatter) {
        const char* fm = self->m_frontMatter
                             ? XString_toUtf8(self->m_frontMatter) : NULL;
        if (fm && fm[0]) {
            size_t n = XStrlen(fm);
            xtdMdPutStr(&out, "---\n");
            xtdMdPutStr(&out, fm);
            if (n > 0 && fm[n - 1] != '\n') xtdMdPutStr(&out, "\n");
            xtdMdPutStr(&out, "---\n");
        }
    }

    for (bi = 0; bi < self->m_blockCount; ++bi) {
        const XTDBlock* blk = &self->m_blocks[bi];
        bool isList;
        int curQuote = 0;
        int nextQuote = 0;
        int textLen;
        size_t lineStart = 0;      /**< 本块行首在输出里的起点（折行进入列）。 */
        int prefixCols = 0;        /**< 行首前缀列数（Qt col 的初值）。 */
        int indentCols = 0;        /**< 续行缩进列数（Qt m_wrappedLineIndent）。 */
        char wrapIndent[72];       /**< 续行前缀串（引用 "> " + 列表对齐空格）。 */
        int wrapLen = 0;

        /* 表格：整表消费（Qt：writeFrame 遇表格帧递归写表）。 */
        if (blk->isTable) {
            int tIndex = XTextDocument_tableAtBlock(self, bi, NULL, NULL);
            int lastCell = bi;
            if (inCode) {
                xtdMdPutStr(&out, "```\n");
                inCode = false;
            }
            if (tIndex >= 0) {
                const XTDTable* t = &self->m_tables[tIndex];
                int r;
                int c;
                for (r = 0; r < t->rows; ++r) {
                    for (c = 0; c < t->columns; ++c) {
                        int cb = t->cells[r * t->columns + c].blockIndex;
                        if (cb > lastCell) lastCell = cb;
                    }
                }
                xtdMdWriteTable(&out, self, tIndex);
                bi = lastCell;
            }
            lastWasList = false;
            continue;
        }

        textLen = xtdMdBlockTextLen(blk);

        /* 围栏代码块：连续等宽块合并为一个围栏（Qt 同款：连续代码块
         * 合并进同一围栏，围栏内的空行保留为空白行）。 */
        if (xtdMdBlockIsCode(blk)) {
            if (!inCode) {
                xtdMdPutStr(&out, "```\n");
                inCode = true;
            }
            {
                int j;
                for (j = 0; j < (int)blk->fragmentCount; ++j) {
                    const XTDFragment* f = &blk->fragments[j];
                    if (f->image) continue;
                    xtdMdPutStr(&out, xtd_fragText(f));
                }
            }
            xtdMdPutChar(&out, '\n');
            continue;
        }
        if (inCode) {
            if (textLen == 0 && !blk->isHorizontalRule) {
                /* 围栏内的空行：保留为空白行（Qt：代码块内空行必须保留）。 */
                xtdMdPutChar(&out, '\n');
                continue;
            }
            /* 非代码块（含水平线块）⇒ 先收围栏再写本块（Qt writeBlock 开头
             * 的 m_fencedCodeBlock 收口分支，qtextmarkdownwriter.cpp:416-421）。 */
            xtdMdPutStr(&out, "```\n");
            inCode = false;
        }

        isList = (blk->isListItem != 0);
        if (!isList) curQuote = (blk->indentLevel > 0) ? blk->indentLevel : 0;
        /* 下一块的引用深度（Qt：nextBlockQuoteIndent）。 */
        if (bi + 1 < self->m_blockCount) {
            const XTDBlock* nb = &self->m_blocks[bi + 1];
            if (!nb->isListItem && !nb->isTable)
                nextQuote = (nb->indentLevel > 0) ? nb->indentLevel : 0;
        }
        /* 列表块之后跟非列表块 ⇒ 补一个换行（Qt writeFrame 的
         * lastWasList 分支）。 */
        if (lastWasList && !isList) xtdMdPutChar(&out, '\n');

        /* 水平线块（Qt writeBlock 的 BlockTrailingHorizontalRulerWidth
         * 分支，qtextmarkdownwriter.cpp:491-493）：写规范形态 "- - -\n"
         * （与标题下划线的 "---" 区分）并跳过块文本。
         * **末块不输出**：Qt writeBlock 开头 `if (block.text().isEmpty() &&
         * ignoreEmpty) return 0;`——末块的 ignoreEmpty 恒真、而水平线块
         * 文本恒空（探针 hr-only ⇒ 空串、hr-end ⇒ 只余前文）。 */
        if (blk->isHorizontalRule) {
            /* 末块**空文本**才整块跳过（Qt ignoreEmpty = 末块 && 文本空）；
             * 末块带文本时仍按属性写 "- - -"（文本丢弃）。 */
            if (bi + 1 >= self->m_blockCount && textLen == 0) {
                lastWasList = false;
                continue;
            }
            if (curQuote > 0) {
                xtdMdPutRepeat(&out, '>', curQuote);
                xtdMdPutChar(&out, ' ');
            }
            xtdMdPutStr(&out, "- - -\n");
            lastWasList = false;
            continue;
        }

        /* 引用前缀（Qt：setLinePrefixForBlockQuote(level)）。
         * `lineStart` 取在前缀**之前**：进入列 = 整段行首前缀长度（Qt 的
         * `col = wrapIndentString.size()` 含 m_linePrefix）。 */
        lineStart = out.m_len;
        if (curQuote > 0) {
            xtdMdPutRepeat(&out, '>', curQuote);
            xtdMdPutChar(&out, ' ');
        }
        /* 折行续行前缀（Qt writeBlock：`wrapIndentString = m_linePrefix +
         * QString(m_wrappedLineIndent, qtmw_Space)`）。列表续行缩进取前缀
         * **实际宽度**（Qt 用 2/4 列常数 + 层级缩进），引用续行取同形
         * "> " 前缀。 */
        wrapLen = 0;
        if (curQuote > 0) {
            int q;
            for (q = 0; q < curQuote && wrapLen < (int)sizeof(wrapIndent) - 2;
                 ++q) {
                wrapIndent[wrapLen++] = '>';
            }
            if (wrapLen < (int)sizeof(wrapIndent) - 1)
                wrapIndent[wrapLen++] = ' ';
        }
        wrapIndent[wrapLen] = '\0';
        /* 列表前缀（Qt writeBlock 列表分支）。 */
        if (isList) {
            int lvl = blk->indentLevel;
            int style;
            bool numeric = false;
            int indentFirst;
            if (lvl < 1) lvl = 1;
            if (lvl > 16) lvl = 16;
            for (k = lvl; k < 16; ++k) listCount[k] = 0;
            if (blk->listFresh) listCount[lvl - 1] = 0;
            ++listCount[lvl - 1];
            style = XTextDocument_blockListStyle(self, bi);
            if (blk->isOrdered) {
                if (style > (int)XTDListStyle_Decimal ||
                    style < (int)XTDListStyle_UpperRoman)
                    style = (int)XTDListStyle_Decimal;
                numeric = true;
            } else if (style != (int)XTDListStyle_Disc &&
                       style != (int)XTDListStyle_Circle &&
                       style != (int)XTDListStyle_Square) {
                style = (int)XTDListStyle_Disc;
            }
            indentFirst = (lvl - 1) * (numeric ? 4 : 2);
            xtdMdPutRepeat(&out, ' ', indentFirst);
            if (numeric) {
                char numBuf[32];
                int numLen;
                XTextDocument_listItemText(self, bi, listCount[lvl - 1],
                                           numBuf, (int)sizeof(numBuf));
                numLen = (int)XStrlen(numBuf);
                xtdMdPutStr(&out, numBuf);
                xtdMdPutChar(&out, ' ');
                /* Qt：numberStr = 序号+后缀+" "，长度恰为 3 时再补一个
                 * 空格（"1. " → "1.  "，qtextmarkdownwriter.cpp:576-579）。 */
                if (numLen + 1 == 3) xtdMdPutChar(&out, ' ');
            } else {
                const char* bullet =
                    (style == (int)XTDListStyle_Circle)
                        ? "*"
                        : ((style == (int)XTDListStyle_Square) ? "+" : "-");
                xtdMdPutStr(&out, bullet);
                xtdMdPutChar(&out, ' ');
            }
        }
        /* 标题前缀（Qt：'#'×level + ' '）。 */
        if (blk->headingLevel > 0) {
            xtdMdPutRepeat(&out, '#', (int)blk->headingLevel);
            xtdMdPutChar(&out, ' ');
        }
        /* 折行进入列 / 续行缩进：Qt 对列表用固定 2/4 列 + 层级缩进，
         * 本层用**已写前缀的实际宽度**（更贴近本层的前缀形态）；
         * 非列表续行只重复引用前缀（Qt m_linePrefix）。 */
        prefixCols = (int)(out.m_len - lineStart);
        if (isList) {
            int sp;
            indentCols = prefixCols;
            for (sp = 0; sp < indentCols &&
                         wrapLen < (int)sizeof(wrapIndent) - 1; ++sp) {
                wrapIndent[wrapLen++] = ' ';
            }
            wrapIndent[wrapLen] = '\0';
        }
        /* 内容（Qt：标题不折行 `wrap = false`；表格格内也不折行）。 */
        {
            int col = xtdMdWriteInline(&out, blk, false /*ignoreFormat*/,
                                       blk->headingLevel > 0,
                                       blk->headingLevel == 0 /*wrap*/,
                                       prefixCols, wrapIndent, indentCols);
            if (isList) {
                xtdMdPutChar(&out, '\n');
            } else if (col > 0) {
                int prefixDepth = curQuote;
                xtdMdPutChar(&out, '\n');
                if (nextQuote < curQuote) prefixDepth = nextQuote;
                if (prefixDepth > 0) {
                    xtdMdPutRepeat(&out, '>', prefixDepth);
                    xtdMdPutChar(&out, ' ');
                }
                xtdMdPutChar(&out, '\n');
            }
        }
        lastWasList = isList;
    }
    if (inCode) {
        /* 文档末尾的围栏：闭栏 + 空行（Qt：ending 分支的尾部形态）。 */
        xtdMdPutStr(&out, "```\n\n");
    }
    if (!out.m_data) {
        out.m_data = (char*)XMalloc_System(1);
        if (!out.m_data) return NULL;
        out.m_data[0] = '\0';
        out.m_cap = 1;
    }
    return out.m_data;
}

/* ---- 帧与对象（对标 QTextFrame / QTextObject） ---- */

/** @brief 文档全文纯文本长度（不含块分隔符；根帧长度口径）。 */
static int xtd_totalTextLen(const XTextDocument* self)
{
    int total = 0;
    int i;
    if (!self) return 0;
    for (i = 0; i < self->m_blockCount; ++i)
        total += xtd_blockCharCount(&self->m_blocks[i]);
    return total;
}

bool XTextDocument_rootFrame(const XTextDocument* self, XTextFrame* out)
{
    XTextFrame f;
    if (!self) return false;
    f.m_position = 0;
    f.m_length = xtd_totalTextLen(self);
    f.m_tableIndex = -1;
    if (out) *out = f;
    return true;
}

bool XTextDocument_frameAt(const XTextDocument* self, int pos, XTextFrame* out)
{
    const XTDBlock* blk;
    int blockIndex;
    int tIndex = -1;
    XTextFrame f;
    if (!self) return false;
    blk = XTextDocument_findBlock(self, pos);
    if (!blk) return false;
    blockIndex = (int)(blk - self->m_blocks);
    if (blk->isTable)
        tIndex = XTextDocument_tableAtBlock(self, blockIndex, NULL, NULL);
    if (tIndex >= 0 && tIndex < self->m_tableCount) {
        const XTDTable* t = &self->m_tables[tIndex];
        int first = -1;
        int last = -1;
        int r;
        int c;
        for (r = 0; r < t->rows; ++r) {
            for (c = 0; c < t->columns; ++c) {
                int cb = t->cells[r * t->columns + c].blockIndex;
                if (cb < 0 || cb >= self->m_blockCount) continue;
                if (first < 0 || cb < first) first = cb;
                if (cb > last) last = cb;
            }
        }
        f.m_position = (first >= 0) ? xtd_blockTextStart(self, first) : 0;
        f.m_length = 0;
        if (first >= 0 && last >= first) {
            f.m_length = xtd_blockTextStart(self, last) +
                         xtd_blockCharCount(&self->m_blocks[last]) -
                         f.m_position;
        }
        f.m_tableIndex = tIndex;
    } else {
        f.m_position = 0;
        f.m_length = xtd_totalTextLen(self);
        f.m_tableIndex = -1;
    }
    if (out) *out = f;
    return true;
}

/* ---- [T1 2026-12-03] 对象索引缓存（对齐 Qt6.8 QTextDocumentPrivate 的
 *      对象注册表）：把原来 object()/objectForFormat() 每次 O(n) 重建的
 *      xtd_collectObjects 结果缓存为文档级 XVector，变更时统一失效。
 *      **精确片段位置**：图片对象 m_position 由「块起点」改为
 *      「块起点 + 块内前序片段文本字节长」——同一块里图片在文本之后时
 *      给出真实片段偏移（旧口径把块内所有对象都记为块起点）。 ---- */

/** @brief 缓存条目 = 对外 XTextObject 值 + 来源片段借用指针。
 *  @details 图片对象记 frag（供 ImageName 查询读 imageName）；表格单元格
 *           对象 frag=NULL。**frag 是借用指针**：缓存只在未失效期间有效，
 *           任何块增删/重排在 xtd_invalidateObjectCache 里先失效缓存，
 *           故不会出现悬垂访问。XVector 按值 memcpy 存本条目（无堆载荷、
 *           无需 DataDeinit）。 */
typedef struct XTDCachedObject
{
    XTextObject obj;          /**< 对外投影值。 */
    const XTDFragment* frag;  /**< 图片来源片段（借用；表格对象为 NULL）。 */
} XTDCachedObject;

/** @brief 对象缓存失效（有效⇒失效：代数 +1；已失效幂等 no-op）。
 *  @details 所有文本/格式变更路径（xtd_editBeforeChange / xtd_changedCore /
 *           xtd_clearContentEx）都调本函数；重复调用在已失效态直接返回，
 *           不会虚增代数。容器整体释放（缓存命中率低时无常驻开销）。 */
static void xtd_invalidateObjectCache(XTextDocument* self)
{
    if (!self || !self->m_objCache) return;
    XClassDelete((XClass*)self->m_objCache);
    self->m_objCache = NULL;
    ++self->m_objCacheGen;
}

/** @brief 惰性建/取对象索引缓存（命中 O(1) 直接返回）。
 *  @details 枚举顺序与旧 xtd_collectObjects 逐项一致（块序 → 块内图片片段
 *           → 表格单元格块），对象索引连续自 0 起；差异仅在图片对象
 *           m_position 改为精确片段偏移。const getter 内惰性建缓存是
 *           「派生数据不改文档语义」的既有口径（同 xtd_urlResolveKey）。 */
static XVector* xtd_ensureObjectCache(const XTextDocument* self)
{
    XVector* vec;
    int bi;
    if (!self) return NULL;
    if (self->m_objCache) return self->m_objCache; /* 命中：零重建。 */
    vec = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                            sizeof(XTDCachedObject), false);
    if (!vec) return NULL;
    for (bi = 0; bi < self->m_blockCount; ++bi) {
        const XTDBlock* blk = &self->m_blocks[bi];
        int base = xtd_blockTextStart(self, bi);
        int fragOffset = 0; /* 块内前序片段文本字节长 ⇒ 精确片段位置。 */
        int j;
        for (j = 0; j < (int)blk->fragmentCount; ++j) {
            const XTDFragment* f = &blk->fragments[j];
            if (f->image) {
                XTDCachedObject entry;
                XMemset(&entry, 0, sizeof(entry));
                entry.obj.m_objectIndex =
                    (int)XVector_size_base((const XContainer*)vec);
                entry.obj.m_type = 1; /* Qt QTextFormat::ImageObject。 */
                entry.obj.m_position = base + fragOffset;
                entry.obj.m_length = 0;
                entry.obj.m_tableIndex = -1;
                entry.obj.m_row = -1;
                entry.obj.m_col = -1;
                entry.frag = f;
                if (!XVector_push_back_1_base(vec, &entry)) break;
            }
            fragOffset += (int)XStrlen(xtd_fragText(f));
        }
        if (blk->isTable) {
            int row = 0;
            int col = 0;
            int tIndex = XTextDocument_tableAtBlock(self, bi, &row, &col);
            XTDCachedObject entry;
            XMemset(&entry, 0, sizeof(entry));
            entry.obj.m_objectIndex =
                (int)XVector_size_base((const XContainer*)vec);
            entry.obj.m_type = 3; /* 表格单元格（近似 Qt TableCell）。 */
            entry.obj.m_position = base;
            entry.obj.m_length = xtd_blockCharCount(blk);
            entry.obj.m_tableIndex = tIndex;
            entry.obj.m_row = row;
            entry.obj.m_col = col;
            entry.frag = NULL;
            if (!XVector_push_back_1_base(vec, &entry)) break;
        }
    }
    ((XTextDocument*)self)->m_objCache = vec; /* 派生数据，逻辑 const。 */
    return vec;
}

/** @brief 按索引取缓存对象（借用指针；越界返回 NULL）。 */
static const XTextObject* xtd_objectAt(const XTextDocument* self, int index)
{
    XVector* vec = xtd_ensureObjectCache(self);
    if (!vec || index < 0 ||
        index >= (int)XVector_size_base((const XContainer*)vec)) return NULL;
    return &((const XTDCachedObject*)XVector_at_base(vec, (int64_t)index))->obj;
}

bool XTextDocument_object(const XTextDocument* self, int objectIndex,
                          XTextObject* out)
{
    const XTextObject* obj;
    if (!self || objectIndex < 0) return false;
    obj = xtd_objectAt(self, objectIndex);
    if (!obj) return false;
    if (out) *out = *obj;
    return true;
}

int XTextDocument_objectCacheGeneration(const XTextDocument* self)
{
    return self ? self->m_objCacheGen : -1;
}

int XTextDocument_objectCacheCount(const XTextDocument* self)
{
    if (!self || !self->m_objCache) return 0;
    return (int)XVector_size_base((const XContainer*)self->m_objCache);
}

bool XTextDocument_objectForFormat(const XTextDocument* self,
                                   const XTextFormat* fmt, XTextObject* out)
{
    /* [Q68 对齐 2026-12-11] 严格按 Qt 6.8 语义：objectForFormat(f)
     * ≡ objectForIndex(f.objectIndex())（qtextdocument_p.cpp:1600-1603），
     * 只有 **ObjectIndex** 一个判据；Qt 的 objectIndex() 无该属性/非 int
     * 时返回 -1（qtextformat.cpp:1277-1285），objectForIndex(-1) 返回
     * nullptr（:1580-1583）⇒ 无 ObjectIndex 必未命中。
     * 删去旧实现的 ObjectType→首个图片/单元格、ImageName→同名/首个图片
     * 两条回落：那会让同一入参在 X 与 Qt 得到不同对象（行为差距）。
     * 底层查询经 XTextDocument_object（对象索引缓存按索引 O(1)）；对象
     * m_position 为精确片段位置（见缓存构建注）。 */
    if (!self || !fmt) return false;
    if (XTextFormat_hasProperty(fmt, XTextFormatProperty_ObjectIndex)) {
        int idx = XTextFormat_intProperty(fmt, XTextFormatProperty_ObjectIndex);
        if (idx >= 0) return XTextDocument_object(self, idx, out);
    }
    return false;
}

#endif /* XTEXTDOCUMENT_ON */

#endif /* XGUI_ON */
