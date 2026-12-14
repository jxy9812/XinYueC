/**
 * @file       XAbstractItemModel.c
 * @brief      XAbstractItemModel 条目模型实现（内存二维模型）。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XAbstractItemModel.h"
/* GAP-06：sort 本体落标准模型（XStandardItemModel.c）⇒ 内部工具经保护头
   导出（typedef 与结构也随迁，本文件不再本地定义）。 */
#include "XAbstractItemModel_Protected.h"

#include "XAlgorithm.h"
#include "XMemory.h"
#include "XStringUtils.h"
#include "XVarList.h"
#include "XVector.h"
#include "XEventType.h"
#include "XMap.h"
#include "XDataStream.h"
#include "XMimeData.h"
#include "XModelIndex.h"
#include "XItemSelection.h"
#include "XStringList.h"
#include "XAbstractItemView.h"
#include "XCompare.h"
#include "XPlatformDrag.h"
#include "XRegularExpression.h" /* match 的正则/通配分支复用框架正则引擎。 */
#include <limits.h>

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 内部工具 ==================== */

/** @brief 单元格/表头元素深拷贝（XString* 元素的复制回调）。 */
static void xaim_cellCopy(void* data, const void* sData)
{
    XString* const* src = (XString* const*)sData;
    *(XString**)data = *src ? XString_create_copy(*src) : NULL;
}

/** @brief 单元格/表头元素释放（XString* 元素的清理回调）。 */
static void xaim_cellDeinit(void* data)
{
    XString** cell = (XString**)data;
    if (cell && *cell) {
        XClassDelete(*cell);
        *cell = NULL;
    }
}

/** @brief 初始化对象拥有的 XString* 元素向量（单元格/表头共用）。 */
static void xaim_vectorInit(XVector* vec)
{
    XVector_init(vec, sizeof(XString*), false);
    XContainerSetDataCopyMethod(vec, xaim_cellCopy);
    XContainerSetDataDeinitMethod(vec, xaim_cellDeinit);
}

/** @brief 定位单元格槽位（行主序；越界或 self 为空返回 NULL）。
 *  @note GAP-06：经 XAbstractItemModel_Protected.h 导出给标准模型
 *        （XStandardItemModel.c 的排序本体）复用，故去 static。 */
XString** xaim_cellSlot(const XAbstractItemModel* self, int row,
                        int col)
{
    if (!self || row < 0 || row >= self->m_rows ||
        col < 0 || col >= self->m_cols)
        return NULL;
    return (XString**)XVector_at_base(&self->m_cells,
                                      (int64_t)row * self->m_cols + col);
}

/** @brief 定位表头槽位（orientation 0=列头 1=行头；越界返回 NULL）。 */
static XString** xaim_headerSlot(const XAbstractItemModel* self,
                                 int section, int orientation)
{
    const XVector* vec;
    if (!self) return NULL;
    vec = (orientation == 0) ? &self->m_hHeader : &self->m_vHeader;
    if (section < 0 || (size_t)section >= XVector_size_base(vec))
        return NULL;
    return (XString**)XVector_at_base(vec, section);
}

/* ==================== GAP-05 逐角色数据槽（m_roleCells） ====================
 * 稀疏表：key=int64 打包 ((row<<40)|(col<<16)|role)，value=XString*（对象
 * 拥有，经登记的值侧析构回调释放）。打包边界（本仓定案非 Qt 口径）：
 * row<2^23 / col<2^24 / role<2^16 三段不重叠、不触符号位 ⇒ key 恒为正
 * int64；越界格/负值/超边界一律拒（fail-closed，与 setData 经
 * xaim_cellSlot 的越界口径一致）。比较器复用框架现成的 Xint64_t_compare
 * （XCompare.h:117 / XCompare.c XCompare_Come(int64_t)，全仓唯一 int64
 * 比较器；XVariantMap 便捷构造的 key+value 双登记 XClass_deinit_base
 * （XMap.c:752-756）不可照抄——本表 key 是 POD，只登记值侧析构）。
 * ======================================================================== */

/** @brief 前置声明（本块在信号发射器定义之前；dataChanged 载荷形状见下）。 */
static void xaim_emitDataChanged(XAbstractItemModel* self, int topRow,
                                 int topCol, int bottomRow, int bottomCol,
                                 int roles);
#define XAIM_ROLECELL_ROW_MAX  ((int64_t)1 << 23)
#define XAIM_ROLECELL_COL_MAX  ((int64_t)1 << 24)
#define XAIM_ROLECELL_ROLE_MAX ((int64_t)1 << 16)

/** @brief 逐角色值释放（XMap 值侧回调：元素 XString*，对象拥有）。 */
static void xaim_roleCellDeinit(void* data)
{
    XString** cell = (XString**)data;
    if (cell && *cell) {
        XClassDelete((XClass*)*cell);
        *cell = NULL;
    }
}

/** @brief 建逐角色稀疏表（创建即登记值侧析构；key 为 POD 不登记键侧）。 */
static XMap* xaim_roleCellsCreate(void)
{
    XMap* map = XMap_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(int64_t),
                               sizeof(XString*), Xint64_t_compare, false);
    if (map) XContainerSetDataDeinitMethod(map, xaim_roleCellDeinit);
    return map;
}

/** @brief key 打包（入表前已校验三段边界 ⇒ 恒正数、位不混叠）。 */
static int64_t xaim_roleCellKey(int row, int col, int role)
{
    return ((int64_t)row << 40) | ((int64_t)col << 16) | (int64_t)role;
}

/** @brief key 解包（重排/枚举路径）。 */
static void xaim_roleCellUnpack(int64_t key, int* row, int* col, int* role)
{
    if (role) *role = (int)(key & 0xFFFF);
    if (col) *col = (int)((key >> 16) & 0xFFFFFF);
    if (row) *row = (int)(key >> 40);
}

/** @brief 接管所有权写入逐角色表（owned 归本函数；NULL=擦除该条）。
 *  @note 插入覆盖路径的旧值经登记析构释放（XMap.c:365-366），无泄漏；
 *        init 期建表失败的兜底在此懒建（只读路径零分配、不建表）。 */
static bool xaim_roleCellAdopt(XAbstractItemModel* self, int row, int col,
                               int role, XString* owned)
{
    XMap* map;
    int64_t key;
    if (!self) {
        if (owned) XClassDelete((XClass*)owned);
        return false;
    }
    map = self->m_roleCells;
    if (!map) {
        map = xaim_roleCellsCreate();
        if (!map) {
            if (owned) XClassDelete((XClass*)owned);
            return false;
        }
        self->m_roleCells = map;
    }
    key = xaim_roleCellKey(row, col, role);
    if (!owned) {
        XMap_remove_base((XMapBase*)map, &key);  /* 旧值经登记析构释放。 */
        return true;
    }
    if (!XMap_insert_base((XMapBase*)map, &key, &owned)) {
        XClassDelete((XClass*)owned);
        return false;
    }
    return true;
}

/* ==================== §SP-03 树节点逐角色数据槽（m_nodeCells） ====================
 * 仅**子节点索引**（parentId>=0）使用：key=int64 打包
 * ((internalId<<16)|role)，value=XString*（对象拥有，值侧析构回调释放）。
 * 顶层节点/未登记坐标的索引仍回落 m_cells/m_roleCells 平面通道（既有
 * (row,col) API 兼容）。语义对标 Qt `model->data(index,role)` 经
 * index.internalPointer() 定位节点：子节点的 m_row 是父内行号，绝不能再
 * 拿它当平面格行号读（根下子行从 (5,0) 起时会读到顶层第 5 行）。
 * ======================================================================== */
#define XAIM_NODECELL_ID_MAX   ((int64_t)1 << 47)
#define XAIM_NODECELL_ROLE_MAX ((int64_t)1 << 16)

/** @brief 节点角色值释放（XMap 值侧回调：元素 XString*，对象拥有）。 */
static void xaim_nodeCellDeinit(void* data)
{
    XString** cell = (XString**)data;
    if (cell && *cell) {
        XClassDelete((XClass*)*cell);
        *cell = NULL;
    }
}

/** @brief 建节点角色稀疏表（创建即登记值侧析构；key 为 POD 不登记键侧）。 */
static XMap* xaim_nodeCellsCreate(void)
{
    XMap* map = XMap_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(int64_t),
                               sizeof(XString*),
                               (XCompare)Xint64_t_compare, false);
    if (map) XContainerSetDataDeinitMethod(map, xaim_nodeCellDeinit);
    return map;
}

/** @brief 节点角色 key 打包（调用方已校验 id/role 边界）。 */
static int64_t xaim_nodeCellKey(int64_t internalId, int role)
{
    return (internalId << 16) | (int64_t)role;
}

/** @brief 读节点角色条目（无表/越界返回 NULL）。 */
static const XString* xaim_nodeCellLookup(const XAbstractItemModel* self,
                                          int64_t internalId, int role)
{
    XMap* map;
    int64_t key;
    XString* const* val;
    if (!self || !self->m_nodeCells) return NULL;
    if (internalId < 0 || internalId >= XAIM_NODECELL_ID_MAX ||
        role < 0 || (int64_t)role >= XAIM_NODECELL_ROLE_MAX)
        return NULL;
    map = self->m_nodeCells;
    if (XContainer_size_base((const XContainer*)map) == 0) return NULL;
    key = xaim_nodeCellKey(internalId, role);
    val = (XString* const*)XMap_value_base((XMapBase*)map, &key);
    return (val && *val) ? *val : NULL;
}

/** @brief 接管所有权写节点角色条目（owned 归本函数；NULL=擦除该条）。
 *  @note 插入覆盖路径的旧值经登记析构释放（同 m_roleCells，无泄漏）；
 *        init 期建表失败的兜底在此懒建。 */
static bool xaim_nodeCellAdopt(XAbstractItemModel* self, int64_t internalId,
                               int role, XString* owned)
{
    XMap* map;
    int64_t key;
    if (!self || internalId < 0 || internalId >= XAIM_NODECELL_ID_MAX ||
        role < 0 || (int64_t)role >= XAIM_NODECELL_ROLE_MAX) {
        if (owned) XClassDelete((XClass*)owned);
        return false;
    }
    map = self->m_nodeCells;
    if (!map) {
        map = xaim_nodeCellsCreate();
        if (!map) {
            if (owned) XClassDelete((XClass*)owned);
            return false;
        }
        self->m_nodeCells = map;
    }
    key = xaim_nodeCellKey(internalId, role);
    if (!owned) {
        XMap_remove_base((XMapBase*)map, &key);  /* 旧值经登记析构释放。 */
        return true;
    }
    if (!XMap_insert_base((XMapBase*)map, &key, &owned)) {
        XClassDelete((XClass*)owned);
        return false;
    }
    return true;
}

/** @brief 索引 → 所属模型树节点（internalId 命中 m_nodes 且 row/col 一致）。
 *  @details 子节点判定不能只看 internalId 范围：XModelIndex_sibling /
 *           选择范围会保留基底 internalId 构造合成索引，必须同时校验
 *           节点记录的 (m_row,m_col) 与索引一致，避免把合成索引误当节点。
 */
static const XAbstractItemNode* xaim_nodeForIndex(
    const XAbstractItemModel* self, const XModelIndex* index)
{
    const XAbstractItemNode* node;
    int64_t id;
    if (!self || !index || !XModelIndex_isValid(index)) return NULL;
    if (XModelIndex_model(index) != self) return NULL;
    id = (int64_t)XModelIndex_internalId(index);
    if (id < 0 || id >= (int64_t)XContainer_size_base(
                             (const XContainer*)&self->m_nodes))
        return NULL;
    node = (const XAbstractItemNode*)XVector_at_base(&self->m_nodes, id);
    if (!node || node->m_internalId != (int)id) return NULL;
    if (node->m_row != XModelIndex_row(index) ||
        node->m_col != XModelIndex_column(index))
        return NULL;
    return node;
}

/** @brief 写一条逐角色单元格文本（深拷贝拥有；value==NULL 擦除该条）。
 *  @return 成功 true；越界格/非法 role/分配失败 false（fail-closed 不半写）。
 *          成功发射 dataChanged（roles=对应角色位；≥32 位角色按 0=
 *          「未指明角色」广播）。 */
static bool xaim_setRoleCell(XAbstractItemModel* self, int row, int col,
                             int role, const XString* value)
{
    XString* copy;
    bool ok;
    if (!self) return false;
    if (row < 0 || row >= self->m_rows || col < 0 || col >= self->m_cols)
        return false;
    if ((int64_t)row >= XAIM_ROLECELL_ROW_MAX ||
        (int64_t)col >= XAIM_ROLECELL_COL_MAX ||
        role < 0 || (int64_t)role >= XAIM_ROLECELL_ROLE_MAX)
        return false;
    copy = value ? XString_create_copy(value) : NULL;
    if (value && !copy) return false;
    ok = xaim_roleCellAdopt(self, row, col, role, copy);
    if (ok)
        xaim_emitDataChanged(self, row, col, row, col,
                             (role >= 0 && role < 32) ? (1 << role) : 0);
    return ok;
}

/** @brief 通用重排：旧表条目按回调重定位回插，整体换新表。
 *  @details 必须重建新表而非原位改 key——RBTree 原位改 key 破坏树序；
 *           所有权经「新表接管 + 旧槽置 NULL」平移（同 setDimension 的
 *           单元格搬迁口径），旧表析构不会二次释放。稀疏空表零成本早退
 *           （绝大多数模型无逐角色数据）。新表分配失败 ⇒ 旧表全清（值
 *           释放）——绝不让旧行号条目留在已重排的模型上（错位比丢失更
 *           危险，评审「sort 定案」同款口径）。
 *           GAP-06：经 XAbstractItemModel_Protected.h 导出给标准模型
 *           （XStandardItemModel.c 的排序跟随）复用，故去 static；
 *           回调类型 XAimRoleCellRemap 同步随迁保护头。 */
void xaim_roleCellsRemap(XAbstractItemModel* self,
                         XAimRoleCellRemap fn, void* ctx)
{
    XMap* oldMap = self ? self->m_roleCells : NULL;
    XMap* newMap;
    XMap_iterator it;
    if (!oldMap || XMap_size_base((XMapBase*)oldMap) == 0) return;
    newMap = xaim_roleCellsCreate();
    if (!newMap) {
        XMap_clear_base((XMapBase*)oldMap);  /* 值经登记析构逐个释放。 */
        return;
    }
    it = XMap_begin(oldMap);
    while (!XMap_iterator_isEnd(&it)) {
        XPair* pair = XMap_iterator_data(&it);
        const int64_t* key = pair ? (const int64_t*)XPair_first(pair) : NULL;
        XString** val = pair ? (XString**)XPair_second(pair) : NULL;
        if (key && val) {
            int row, col, role;
            int nRow, nCol;
            xaim_roleCellUnpack(*key, &row, &col, &role);
            nRow = row;
            nCol = col;
            if (fn(ctx, row, col, &nRow, &nCol) && *val) {
                int64_t newKey = xaim_roleCellKey(nRow, nCol, role);
                if (XMap_insert_base((XMapBase*)newMap, &newKey, val)) {
                    *val = NULL;   /* 所有权转移，旧表析构不再释放。 */
                } else {
                    XClassDelete((XClass*)*val);  /* 插入失败 fail-closed。 */
                    *val = NULL;
                }
            } else if (*val) {
                XClassDelete((XClass*)*val);      /* 剪除条目：值释放。 */
                *val = NULL;
            }
        }
        XMap_iterator_add(oldMap, &it);
    }
    XClassDelete((XClass*)oldMap);
    self->m_roleCells = newMap;
}

/* ---- 各结构操作的定位回调（与 m_cells 平移/释放同窗口调用） ---- */

/** @brief 插入行/列平移：≥at 的坐标 +count（insertRows/insertColumns）。 */
typedef struct XAimRemapShift
{
    int at;      /**< 插入位置（行号或列号）。 */
    int count;   /**< 插入数量。 */
} XAimRemapShift;

static bool xaim_remapShiftRows(void* ctx, int row, int col,
                                int* outRow, int* outCol)
{
    XAimRemapShift* s = (XAimRemapShift*)ctx;
    (void)col;
    *outCol = col;
    if (row >= s->at) *outRow = row + s->count;
    else *outRow = row;
    return true;
}

static bool xaim_remapShiftCols(void* ctx, int row, int col,
                                int* outRow, int* outCol)
{
    XAimRemapShift* s = (XAimRemapShift*)ctx;
    (void)row;
    *outRow = row;
    if (col >= s->at) *outCol = col + s->count;
    else *outCol = col;
    return true;
}

/** @brief 移除行/列：区间 [at, at+count) 剪除，其后平移 -count。 */
typedef struct XAimRemapErase
{
    int at;
    int count;
} XAimRemapErase;

static bool xaim_remapEraseRows(void* ctx, int row, int col,
                                int* outRow, int* outCol)
{
    XAimRemapErase* e = (XAimRemapErase*)ctx;
    (void)col;
    *outCol = col;
    if (row >= e->at && row < e->at + e->count) return false;
    *outRow = (row >= e->at + e->count) ? row - e->count : row;
    return true;
}

static bool xaim_remapEraseCols(void* ctx, int row, int col,
                                int* outRow, int* outCol)
{
    XAimRemapErase* e = (XAimRemapErase*)ctx;
    (void)row;
    *outRow = row;
    if (col >= e->at && col < e->at + e->count) return false;
    *outCol = (col >= e->at + e->count) ? col - e->count : col;
    return true;
}

/** @brief setDimension 收界：保留新界内条目、剪除越界（值释放）。 */
typedef struct XAimRemapClip
{
    int rows;
    int cols;
} XAimRemapClip;

static bool xaim_remapClip(void* ctx, int row, int col,
                           int* outRow, int* outCol)
{
    XAimRemapClip* c = (XAimRemapClip*)ctx;
    *outRow = row;
    *outCol = col;
    return row < c->rows && col < c->cols;
}

/** @brief moveRows/moveColumns：源块 [s, s+count) 搬到 d 之前的整块搬移
 *         映射（Qt destinationChild 按移动前下标解释，同实现里的
 *         XMemcpy/XMemmove 分支）。 */
typedef struct XAimRemapMove
{
    int s;
    int count;
    int d;
} XAimRemapMove;

static bool xaim_remapMoveRows(void* ctx, int row, int col,
                               int* outRow, int* outCol)
{
    XAimRemapMove* m = (XAimRemapMove*)ctx;
    int r = row;
    *outCol = col;
    if (r >= m->s && r < m->s + m->count) {
        r = (m->d > m->s) ? (m->d - m->count + (r - m->s))
                          : (m->d + (r - m->s));
    } else if (m->d > m->s && r >= m->s + m->count && r < m->d) {
        r -= m->count;
    } else if (m->d < m->s && r >= m->d && r < m->s) {
        r += m->count;
    }
    *outRow = r;
    return true;
}

static bool xaim_remapMoveCols(void* ctx, int row, int col,
                               int* outRow, int* outCol)
{
    XAimRemapMove* m = (XAimRemapMove*)ctx;
    int c = col;
    *outRow = row;
    if (c >= m->s && c < m->s + m->count) {
        c = (m->d > m->s) ? (m->d - m->count + (c - m->s))
                          : (m->d + (c - m->s));
    } else if (m->d > m->s && c >= m->s + m->count && c < m->d) {
        c -= m->count;
    } else if (m->d < m->s && c >= m->d && c < m->s) {
        c += m->count;
    }
    *outCol = c;
    return true;
}

/* [GAP-06] XAimRemapPerm / xaim_remapPermRows（sort 跟随重排的逆映射
   上下文与回调）随 sort 本体迁往 XStandardItemModel.c；类型与工具声明
   落 XAbstractItemModel_Protected.h。 */

/** @brief 清除一格的全部逐角色条目（值经登记析构释放；边迭代边擦除）。 */
static void xaim_roleCellsClearCell(XAbstractItemModel* self, int row, int col)
{
    XMap* map = self ? self->m_roleCells : NULL;
    XMap_iterator it;
    if (!map || XMap_size_base((XMapBase*)map) == 0) return;
    it = XMap_begin(map);
    while (!XMap_iterator_isEnd(&it)) {
        XPair* pair = XMap_iterator_data(&it);
        const int64_t* key = pair ? (const int64_t*)XPair_first(pair) : NULL;
        if (key) {
            int r, c, role;
            xaim_roleCellUnpack(*key, &r, &c, &role);
            if (r == row && c == col) {
                XMap_erase_base(map, &it, &it);  /* 值经登记析构释放。 */
                continue;
            }
        }
        XMap_iterator_add(map, &it);
    }
}

/** @brief 单元格文本变化涉及的角色位掩码：DisplayRole(0)|EditRole(2)。
 *  @note 本库模型 Display/Edit 同通道（同 Qt 缺省模型）；role 编号见
 *        XAbstractItemView.h 的 XItemDataRole（与 Qt::ItemDataRole 同值，
 *        本文件不反向依赖视图层故以字面量注释）。 */
#define XAIM_TEXT_ROLES_MASK 0x5

/** @brief 发射 dataChanged 区间信号（Qt 6.8 五参数形状：
 *         topLeft(row,col) + bottomRight(row,col) + roles 位掩码）。 */
static void xaim_emitDataChanged(XAbstractItemModel* self, int topRow,
                                 int topCol, int bottomRow, int bottomCol,
                                 int roles)
{
    XVarList* args = XVarList_Create(XVar(int, topRow), XVar(int, topCol),
                                     XVar(int, bottomRow),
                                     XVar(int, bottomCol), XVar(int, roles));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XAbstractItemModel_dataChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 发射双 int 结构信号（rows/columns 族；载荷 first,last 闭区间）。 */
static void xaim_emitRows(XAbstractItemModel* self, size_t signal,
                          int first, int last)
{
    XVarList* args = XVarList_Create(XVar(int, first), XVar(int, last));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 发射三 int 移动信号（first,last,destination）。 */
static void xaim_emitMoved(XAbstractItemModel* self, size_t signal, int first,
                           int last, int destination)
{
    XVarList* args = XVarList_Create(XVar(int, first), XVar(int, last),
                                     XVar(int, destination));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xaim_emitReset(XAbstractItemModel* self)
{
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XAbstractItemModel_modelReset_signal,
                           NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
}

/** @brief 发射无载荷信号（layoutChanged 等共用）。 */
static void xaim_emitVoid(XAbstractItemModel* self, size_t signal)
{
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, NULL, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    }
}

/** @brief 发射单 int 载荷信号（layout 族的 XLayoutChangeHint）。
 *  @note self 为 NULL 时**先短路**——XSignal(XObject_signalIdOf) 以单参
 *        NULL 调用信号函数采集 id，hint 形参此时是寄存器/栈残值。
 *        GAP-06：经 XAbstractItemModel_Protected.h 导出给标准模型
 *        （XStandardItemModel.c 的排序发射）复用，故去 static。 */
void xaim_emitHint(XAbstractItemModel* self, size_t signal, int hint)
{
    XVarList* args;
    if (!self || !((XObject*)self)->m_signalSlot) return;
    args = XVarList_Create(XVar(int, hint));
    if (!args) return;
    XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

static void xaim_emitHeaderDataChanged(XAbstractItemModel* self,
                                       int orientation, int first, int last)
{
    XVarList* args = XVarList_Create(XVar(int, orientation), XVar(int, first),
                                     XVar(int, last));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XAbstractItemModel_headerDataChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* ==================== 虚函数实现 ==================== */

static void VXAbstractItemModel_deinit(XAbstractItemModel* self)
{
    if (!self) return;
    /* 元素（XString*）经注册回调逐个释放后回收向量存储。 */
    XClassDeinit(&self->m_cells);
    XClassDeinit(&self->m_hHeader);
    XClassDeinit(&self->m_vHeader);
    XClassDeinit(&self->m_nodes);   /* §B2 树节点表（元素为 POD 值，无回调）。 */
    /* GAP-05 逐角色稀疏表（堆对象：XClassDelete 连树带表体释放，值经
       登记回调逐个释放）。 */
    if (self->m_roleCells) {
        XClassDelete((XClass*)self->m_roleCells);
        self->m_roleCells = NULL;
    }
    /* §SP-03 树节点逐角色数据槽（值经登记回调逐个释放）。 */
    if (self->m_nodeCells) {
        XClassDelete((XClass*)self->m_nodeCells);
        self->m_nodeCells = NULL;
    }
    self->m_rows = 0;
    self->m_cols = 0;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

static void VXAbstractItemModel_copy(XAbstractItemModel* self,
                                     const XAbstractItemModel* other)
{
    int r, c;
    /* 〔GAP-05 实抓的既有缺陷〕XAbstractItemModel_init 的 XMemset 会把
       Class_Memory/Class_IsHeap 一并清零 ⇒ 先 init 后拷贝的堆对象在
       copy/move 之后 XClassDelete 拿到 is_heap=false，**结构体本身不再
       释放**（实测 sizeof(XAbstractItemModel)=480，拷一次漏一份；此前
       全仓没有 XClassCopy/XClassMove 模型的调用点，故未暴露——生命周期
       锁 roleCellsLifecycleCopyMove 实抓）。入口先存身份标志、init 后
       恢复；栈对象恢复为 is_heap=false，语义不变。 */
    bool savedHeap;
    XMemory* savedMem;
    if (!self || !other || self == other) return;
    savedHeap = Class_IsHeap(self);
    savedMem = Class_Memory(self);
    if (XClassIsVtableNull(self)) XAbstractItemModel_init(self);
    XClass_Parent(XObject, EXClass_Copy,
                  void(*)(XObject*, const XObject*))((XObject*)self,
                                                     (const XObject*)other);
    /* 清空 self 现有数据。 */
    VXAbstractItemModel_deinit(self);
    XAbstractItemModel_init(self);
    Class_Memory(self) = savedMem;   /* 直接还指针（Set_Class_Memory 收类型）。 */
    Set_Class_IsHeap(self, savedHeap);
    if (other->m_rows > 0 || other->m_cols > 0) {
        XAbstractItemModel_setDimension(self, other->m_rows, other->m_cols);
        for (r = 0; r < other->m_rows; ++r) {
            for (c = 0; c < other->m_cols; ++c) {
                XString** cell = xaim_cellSlot(other, r, c);
                if (cell && *cell)
                    XAbstractItemModel_setData(self, r, c, *cell);
            }
            {
                XString** head = xaim_headerSlot(other, r, 1);
                if (head && *head)
                    XAbstractItemModel_setHeaderData(self, r, 1, *head);
            }
        }
        for (c = 0; c < other->m_cols; ++c) {
            XString** head = xaim_headerSlot(other, c, 0);
            if (head && *head)
                XAbstractItemModel_setHeaderData(self, c, 0, *head);
        }
    }
    /* GAP-05：逐角色稀疏表深拷贝（模型拥有逐条 XString；拷贝失败丢弃该
       条——OOM 角落的 fail-closed，不半拷贝悬空）。 */
    if (other->m_roleCells &&
        XMap_size_base((XMapBase*)other->m_roleCells) > 0) {
        XMap_iterator it = XMap_begin((XMap*)other->m_roleCells);
        while (!XMap_iterator_isEnd(&it)) {
            XPair* pair = XMap_iterator_data(&it);
            const int64_t* key =
                pair ? (const int64_t*)XPair_first(pair) : NULL;
            XString* const* val =
                pair ? (XString* const*)XPair_second(pair) : NULL;
            if (key && val && *val) {
                int row, col, role;
                xaim_roleCellUnpack(*key, &row, &col, &role);
                {
                    XString* copy = XString_create_copy(*val);
                    if (copy)
                        (void)xaim_roleCellAdopt(self, row, col, role, copy);
                }
            }
            XMap_iterator_add((XMap*)other->m_roleCells, &it);
        }
    }
    /* 〔B7 2026-12-08 ③〕§B2 树节点表 + §SP-03 节点逐角色数据槽深拷贝：
       旧实现只深拷 m_roleCells（平面通道）⇒ 两层树模型 copy 后副本的
       m_nodes/m_nodeCells 全空，parentIndex()/rowCountAt()/data(子索引)
       全丢（树形结构退化为平铺模型）。Qt 的 QAbstractItemModel 不可拷贝
       （QObject 的 Q_DISABLE_COPY），本库的 XClassCopy 深拷贝是框架扩展 ⇒
       契约是「副本与原模型同形且互不共享可变数据」：
       - m_nodes 元素是 POD（XAbstractItemNode：行/列/父下标/自身下标），
         按条数扩容后一次性字节拷贝 ⇒ 顺序不变 ⇒
         「internalId == 向量下标」不变式原样保持（子索引编码继续有效）；
       - m_nodeCells 的键是 internalId（与节点下标一一对应，随节点表原样
         复制即有效），值是拥有的 XString* ⇒ 逐条 XString_create_copy 后
         经 xaim_nodeCellAdopt 接管（失败丢弃该条，fail-closed，不半拷贝）。
       分配失败（OOM）：节点向量 resize 失败不改 size（保持空表）⇒ 跳过
       节点角色表，副本保持「平铺模型」这一合法状态，不产生引用不存在
       节点的孤儿条目。 */
    if (XContainer_size_base((const XContainer*)&other->m_nodes) > 0) {
        int64_t nodeCount = (int64_t)XContainer_size_base(
            (const XContainer*)&other->m_nodes);
        /* m_nodes 元素是 POD（无拷贝/析构回调）⇒ 先按条数扩容再一次性
           字节拷贝；顺序不变 ⇒ 「internalId == 向量下标」不变式保持。
           resize 失败不改 size（保持空表）⇒ 跳过节点角色表，副本退化为
           「平铺模型」这一合法状态，不产生引用不存在节点的孤儿条目。 */
        if (XVector_resize_base(&self->m_nodes, (size_t)nodeCount) &&
            (int64_t)XContainer_size_base(
                (const XContainer*)&self->m_nodes) == nodeCount) {
            XMemcpy(XVector_at_base(&self->m_nodes, 0),
                    XVector_at_base(&other->m_nodes, 0),
                    (size_t)nodeCount * sizeof(XAbstractItemNode));
            if (other->m_nodeCells &&
                XContainer_size_base(
                    (const XContainer*)other->m_nodeCells) > 0) {
                XMap_iterator it = XMap_begin((XMap*)other->m_nodeCells);
                while (!XMap_iterator_isEnd(&it)) {
                    XPair* pair = XMap_iterator_data(&it);
                    const int64_t* key =
                        pair ? (const int64_t*)XPair_first(pair) : NULL;
                    XString* const* val =
                        pair ? (XString* const*)XPair_second(pair) : NULL;
                    if (key && val && *val) {
                        int64_t id = *key >> 16;
                        int role = (int)(*key & 0xFFFF);
                        if (id >= 0 && id < nodeCount) {
                            XString* copy = XString_create_copy(*val);
                            if (copy)
                                (void)xaim_nodeCellAdopt(self, id, role, copy);
                        }
                    }
                    XMap_iterator_add((XMap*)other->m_nodeCells, &it);
                }
            }
        }
    }
}

static void VXAbstractItemModel_move(XAbstractItemModel* self,
                                     XAbstractItemModel* other)
{
    /* 同 VXAbstractItemModel_copy：init 的 XMemset 清身份标志 ⇒ 堆对象
       move 后 XClassDelete 漏释放结构体（同一缺陷的 move 面）。 */
    bool savedHeap;
    XMemory* savedMem;
    if (!self || !other || self == other) return;
    savedHeap = Class_IsHeap(self);
    savedMem = Class_Memory(self);
    if (XClassIsVtableNull(self)) XAbstractItemModel_init(self);
    XClass_Parent(XObject, EXClass_Move,
                  void(*)(XObject*, XObject*))((XObject*)self,
                                               (XObject*)other);
    VXAbstractItemModel_deinit(self);
    XAbstractItemModel_init(self);
    Class_Memory(self) = savedMem;   /* 直接还指针（Set_Class_Memory 收类型）。 */
    Set_Class_IsHeap(self, savedHeap);
    /* 容器整体移动（转移底层存储；other 留为已初始化空容器）。
       〔B7 2026-12-08 ③ 确认 move 面〕树节点表 m_nodes 经 XClassMove 整体
       转移、m_nodeCells 整表接管（见下），与 copy 新增的深拷贝互不影响：
       move 语义是「资源搬家」，不产生副本，故不需要逐条复制/深拷贝。 */
    XClassMove(&self->m_cells, &other->m_cells);
    XClassMove(&self->m_hHeader, &other->m_hHeader);
    XClassMove(&self->m_vHeader, &other->m_vHeader);
    XClassMove(&self->m_nodes, &other->m_nodes);  /* §B2 树节点表一并转移。 */
    /* GAP-05 逐角色稀疏表整表转移（上面 deinit+init 已把 self 复位为
       全新空表，先删再接管 other 的表；other 留 NULL=无逐角色数据，
       写路径懒建兜底）。 */
    if (self->m_roleCells) {
        XClassDelete((XClass*)self->m_roleCells);
        self->m_roleCells = NULL;
    }
    self->m_roleCells = other->m_roleCells;
    other->m_roleCells = NULL;
    /* §SP-03 树节点逐角色数据槽整表转移（同上：先删新建空表再接管）。 */
    if (self->m_nodeCells) {
        XClassDelete((XClass*)self->m_nodeCells);
        self->m_nodeCells = NULL;
    }
    self->m_nodeCells = other->m_nodeCells;
    other->m_nodeCells = NULL;
    self->m_rows = other->m_rows;
    self->m_cols = other->m_cols;
    other->m_rows = 0;
    other->m_cols = 0;
    /* other 的 m_nodes 已被移走且未重建；补一次重建（other 留空容器，符合
       XClassMove 后的契约：other 的向量内部指针已转向 self 的原存储）。 */
    XVector_init(&other->m_nodes, sizeof(XAbstractItemNode), false);
}

/* ==================== 类初始化 ==================== */

static int VXAbstractItemModel_flags(const XAbstractItemModel* self, int row,
                                     int col);
static int VXAbstractItemModel_supportedDropActions(
    const XAbstractItemModel* self);
static int VXAbstractItemModel_supportedDragActions(
    const XAbstractItemModel* self);
/* 〔2026-11-21〕submit/revert 虚槽缺省实现（定义在文件后段）。 */
static bool VXAbstractItemModel_submit(XAbstractItemModel* self);
static void VXAbstractItemModel_revert(XAbstractItemModel* self);
/* 〔2026-11-21 Lane A1〕模型族虚函数面缺口闭合：下面这 20 个虚槽的**基类
   缺省实现**（定义在文件后段，与各自的对外分派入口相邻）。Qt 把这批成员
   声明为 virtual，本框架同名 X 入口此前是普通函数 ⇒ 派生模型无法重载。
   各槽的 Qt 对应物 / 缺省语义见 XAbstractItemModel.h 的枚举注释。 */
static bool VXAbstractItemModel_buddy(const XAbstractItemModel* self, int row,
                                      int col, int* outRow, int* outCol);
static bool VXAbstractItemModel_canFetchMore(const XAbstractItemModel* self,
                                             int row, int col);
static bool VXAbstractItemModel_clearItemData(XAbstractItemModel* self, int row,
                                              int col);
static int VXAbstractItemModel_columnCount(const XAbstractItemModel* self);
static void VXAbstractItemModel_fetchMore(XAbstractItemModel* self, int row,
                                          int col);
static bool VXAbstractItemModel_hasChildren(const XAbstractItemModel* self);
static bool VXAbstractItemModel_insertColumns(XAbstractItemModel* self,
                                              int column, int count);
static bool VXAbstractItemModel_insertRows(XAbstractItemModel* self, int row,
                                           int count);
static XMap* VXAbstractItemModel_itemData(const XAbstractItemModel* self,
                                          int row, int col);
static XStringList* VXAbstractItemModel_mimeTypes(const XAbstractItemModel* self);
static bool VXAbstractItemModel_removeColumns(XAbstractItemModel* self,
                                              int column, int count);
static bool VXAbstractItemModel_removeRows(XAbstractItemModel* self, int row,
                                           int count);
/* 〔2026-11-30 提槽〕moveRows/moveColumns 虚槽缺省（原普通函数函数体；
 *  定义在文件后段，vtable 注册处在本行之前 ⇒ 必须先声明）。 */
static bool VXAbstractItemModel_moveRows(XAbstractItemModel* self,
                                         int sourceRow, int count,
                                         int destinationChild);
static bool VXAbstractItemModel_moveColumns(XAbstractItemModel* self,
                                            int sourceColumn, int count,
                                            int destinationChild);
/* 〔2026-12-11 MODEL 复核〕尾部追加的 7 个虚槽缺省实现（定义在文件后段，
   vtable 注册处在本行之前 ⇒ 必须先声明）。符号签名与各自公开入口同形。 */
static bool VXAbstractItemModel_index(const XAbstractItemModel* self, int row,
                                      int column, int* outRow, int* outCol);
static XModelIndex VXAbstractItemModel_parent(const XAbstractItemModel* self,
                                              const XModelIndex* index);
static const XString* VXAbstractItemModel_data(const XAbstractItemModel* self,
                                               int row, int col, int role);
static const XString* VXAbstractItemModel_headerData(
    const XAbstractItemModel* self, int section, int orientation, int role);
static int VXAbstractItemModel_match(const XAbstractItemModel* self,
                                     int startRow, int startCol, int role,
                                     const char* value, int flags,
                                     int* outRows, int* outCols, int maxHits);
static void VXAbstractItemModel_multiData(const XAbstractItemModel* self,
                                          int row, int col,
                                          XModelRoleData* span, int count);
static XMap* VXAbstractItemModel_roleNames(const XAbstractItemModel* self);
static int VXAbstractItemModel_rowCount(const XAbstractItemModel* self);
/** 〔2026-11-25 G2 提槽〕兄弟索引虚槽缺省（原普通函数函数体；定义在
 *  文件后段「索引契约」段，vtable 注册处在本行之前 ⇒ 必须先声明）。 */
static bool VXAbstractItemModel_sibling(const XAbstractItemModel* self,
                                        int row, int column, int fromRow,
                                        int fromCol, int* outRow, int* outCol);
static bool VXAbstractItemModel_setData(XAbstractItemModel* self, int row,
                                        int col, const XString* value);
static bool VXAbstractItemModel_setItemData(XAbstractItemModel* self, int row,
                                            int col, const XMap* map);
static void VXAbstractItemModel_sort(XAbstractItemModel* self, int column,
                                     int order);
static bool VXAbstractItemModel_span(const XAbstractItemModel* self, int row,
                                     int col, int* outRowSpan, int* outColSpan);
#if XMIMEDATA_ON
static XMimeData* VXAbstractItemModel_mimeData(const XAbstractItemModel* self,
                                               const int* rows, const int* cols,
                                               int nRows);
static bool VXAbstractItemModel_canDropMimeData(
    const XAbstractItemModel* self, const XMimeData* data, int action,
    int row, int column, const XModelIndex* parent);
static bool VXAbstractItemModel_dropMimeData(XAbstractItemModel* self,
                                             const XMimeData* data, int action,
                                             int row, int column,
                                             const XModelIndex* parent);
#endif /* XMIMEDATA_ON */

XVtable* XAbstractItemModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAbstractItemModel)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXAbstractItemModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXAbstractItemModel_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXAbstractItemModel_move);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Flags,
                             VXAbstractItemModel_flags);
    /* 2026-11-15 B6R 返工：supportedDropActions/supportedDragActions 从
     * 普通函数提为虚槽（Qt 侧两函数即 virtual，qabstractitemmodel.h:298/
     * :294）——普通函数版派生模型无法重载给出 Move/Link 位 ⇒ InternalMove
     * 端到端不可达。缺省业务挂表、分派入口走 _base（同 Flags 契约）。
     * 挂表随 #if XMIMEDATA_ON 段裁剪（枚举槽位在类定义处恒在，static
     * 缺省实现与 _base 入口都在下方 XMIMEDATA_ON 段内；开关关闭时两槽
     * 不挂表——XClassGetVirtualFunc 查不到槽位即返回 NULL，而两槽的
     * 消费者（视图拖放段）整段不存在 ⇒ 无悬空调用。 */
#if XMIMEDATA_ON
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_SupportedDropActions,
                             VXAbstractItemModel_supportedDropActions);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_SupportedDragActions,
                             VXAbstractItemModel_supportedDragActions);
#endif /* XMIMEDATA_ON */
    /* 〔2026-11-21 开放〕submit/revert 虚槽（对标 QAbstractItemModel 的两个
       virtual，qabstractitemmodel.h:384-385）。此前是普通函数 ⇒ 派生模型无法
       覆写，且视图 closeEditor 从不调用它们（零生产消费端）。缺省行为不变
       （submit→true、revert→空操作）。追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Submit,
                             VXAbstractItemModel_submit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Revert,
                             VXAbstractItemModel_revert);
    /* 〔2026-11-21 Lane A1〕模型族虚函数面缺口闭合：Qt 把下面这 20 个成员
       声明为 virtual，本框架同名 X 入口此前是**普通函数**（不在虚表）⇒
       派生模型无法按 Qt 方式重载（对齐矩阵 §2「虚函数面」能力面缺口）。
       本批把它们提为虚槽：对外入口名与签名**一律不变**（调用方遍布全
       仓），内部改成「查虚表槽 → 有则调派生实现、无则调本类挂表的基类
       缺省」。槽位号在 XAbstractItemModel.h 的枚举里**一律追加在既有槽
       之后**（既有槽位序不变、不平移）。
       派生模型槽内回落父类口径用
       XClass_Parent(XAbstractItemModel, EXAbstractItemModel_<Slot>, <sig>)。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Buddy,
                             VXAbstractItemModel_buddy);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_CanFetchMore,
                             VXAbstractItemModel_canFetchMore);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_ClearItemData,
                             VXAbstractItemModel_clearItemData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_ColumnCount,
                             VXAbstractItemModel_columnCount);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_FetchMore,
                             VXAbstractItemModel_fetchMore);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_HasChildren,
                             VXAbstractItemModel_hasChildren);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_InsertColumns,
                             VXAbstractItemModel_insertColumns);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_InsertRows,
                             VXAbstractItemModel_insertRows);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_ItemData,
                             VXAbstractItemModel_itemData);
#if XMIMEDATA_ON
    /* mimeData / dropMimeData 的缺省实现与公开入口都在 XMIMEDATA_ON 段内
       （XMimeData 类型本身受该开关包裹）⇒ 挂表同段裁剪；枚举槽位恒在。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MimeData,
                             VXAbstractItemModel_mimeData);
#endif /* XMIMEDATA_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MimeTypes,
                             VXAbstractItemModel_mimeTypes);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_RemoveColumns,
                             VXAbstractItemModel_removeColumns);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_RemoveRows,
                             VXAbstractItemModel_removeRows);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_RoleNames,
                             VXAbstractItemModel_roleNames);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_RowCount,
                             VXAbstractItemModel_rowCount);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_SetData,
                             VXAbstractItemModel_setData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_SetItemData,
                             VXAbstractItemModel_setItemData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Sort,
                             VXAbstractItemModel_sort);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Span,
                             VXAbstractItemModel_span);
#if XMIMEDATA_ON
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_DropMimeData,
                             VXAbstractItemModel_dropMimeData);
#endif /* XMIMEDATA_ON */
    /* 〔2026-11-25 G2 提槽〕sibling 虚槽（对标 QAbstractItemModel::sibling
       virtual，qabstractitemmodel.h:275；Qt 缺省 qabstractitemmodel.cpp:
       2002-2005）。此前公开入口是普通函数、不在虚表 ⇒ 派生模型无法改写
       同父兄弟解析（视图侧键盘搜索禁用命中跳过
       qabstractitemview.cpp:3133、QTreeView Left/Right 换列
       qtreeview.cpp:2309/:2345 都经它）。缺省实现保持原行为（函数体原样
       搬入 VXAbstractItemModel_sibling）；公开入口保留原名/签名、改为经
       本槽分派。追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Sibling,
                             VXAbstractItemModel_sibling);
    /* 〔2026-11-30 提槽〕moveRows/moveColumns 虚槽（对标
       QAbstractItemModel::moveRows/moveColumns virtual，
       qabstractitemmodel.h:305-308）。此前公开入口是普通函数、不在虚表
       ⇒ 派生模型无法改写行/列块搬移（Qt 侧拖放重排模型覆写 moveRows；
       视图 InternalMove 逐行重排亦经虚分派）。缺省实现保持原行为
       （函数体原样搬入 VXAbstractItemModel_moveRows/_moveColumns）；
       公开入口保留原名/签名、改为经本槽分派。追加在尾部，既有槽位序
       不变。派生覆写槽必须自带 rowsAboutToBeMoved/rowsMoved（列向
       columns 族）成对发射（Qt beginMoveRows/endMoveRows 义务），否则
       选区跟随与视图刷新都瞎。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MoveRows,
                             VXAbstractItemModel_moveRows);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MoveColumns,
                             VXAbstractItemModel_moveColumns);
    /* 〔2026-12-11 MODEL 复核〕尾部追加的 7 个虚槽挂表（Qt virtual 面
       index/parent/data/headerData/canDropMimeData/match/multiData）：
       缺省实现保持各公开入口的既有行为（index/parent/data/headerData
       的 Display 缺省例外见各静态缺省函数注释），对外入口名/签名不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Index,
                             VXAbstractItemModel_index);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Parent,
                             VXAbstractItemModel_parent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Data,
                             VXAbstractItemModel_data);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_HeaderData,
                             VXAbstractItemModel_headerData);
#if XMIMEDATA_ON
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_CanDropMimeData,
                             VXAbstractItemModel_canDropMimeData);
#endif /* XMIMEDATA_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Match,
                             VXAbstractItemModel_match);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MultiData,
                             VXAbstractItemModel_multiData);
    return XVTABLE_DEFAULT;
}

void XAbstractItemModel_init(XAbstractItemModel* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XAbstractItemModel);
    xaim_vectorInit(&self->m_cells);
    xaim_vectorInit(&self->m_hHeader);
    xaim_vectorInit(&self->m_vHeader);
    /* §B2 树节点表：元素 XAbstractItemNode 是 POD（无字符串/指针成员），
       不需要 copy/deinit 回调——但**必须**在此初始化：上面 XMemset 把
       整个对象清零，m_nodes 的 vtable 会成 NULL，后续任何
       XVector_* 调用都会打印「XClassGetVtable(this_vector)是NULL」并
       直接失败（appendTreeNode 恒 -1，树形 API 整体失效）。 */
    XVector_init(&self->m_nodes, sizeof(XAbstractItemNode), false);
    /* GAP-05 逐角色稀疏表：创建即登记值侧析构（分配失败留 NULL，写路径
       在 xaim_roleCellAdopt 兜底懒建；只读路径 NULL 即「无逐角色数据」）。 */
    self->m_roleCells = xaim_roleCellsCreate();
    /* §SP-03 树节点逐角色数据槽（同上懒建兜底；只读路径 NULL 即无数据）。 */
    self->m_nodeCells = xaim_nodeCellsCreate();
}

XAbstractItemModel* XAbstractItemModel_create_ex(XMemoryType memory)
{
    XAbstractItemModel* self =
        (XAbstractItemModel*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XAbstractItemModel_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== §B2 树形层级 ==================== */

static int xaim_nodeParentId(const XAbstractItemModel* self,
                              const XModelIndex* parent)
{
    /* 从父索引的 internalId 取父节点下标；parent 无效/无模型 ⇒ -1（根）。 */
    if (!self || !parent || !XModelIndex_isValid(parent))
        return -1;
    return (int)XModelIndex_internalId(parent);
}

static int xaim_findNode(const XAbstractItemModel* self, int parentId,
                          int row, int col)
{
    /* 在 m_nodes 中查 parentId 匹配、行匹配、列匹配（平铺根 parentId=-1）
       的节点，返回其 internalId；未命中返回 -1。 */
    int64_t i;
    int64_t n;
    if (!self) return -1;
    n = XVector_size_base(&self->m_nodes);
    for (i = 0; i < n; ++i) {
        const XAbstractItemNode* node =
            (const XAbstractItemNode*)XVector_at_base(&self->m_nodes, i);
        if (node && node->m_parentId == parentId &&
            node->m_row == row && node->m_col == col)
            return node->m_internalId;
    }
    return -1;
}

static int xaim_countChildren(const XAbstractItemModel* self, int parentId)
{
    int64_t i;
    int64_t n;
    int count = 0;
    if (!self) return 0;
    n = XVector_size_base(&self->m_nodes);
    for (i = 0; i < n; ++i) {
        const XAbstractItemNode* node =
            (const XAbstractItemNode*)XVector_at_base(&self->m_nodes, i);
        if (node && node->m_parentId == parentId) ++count;
    }
    return count;
}

int XAbstractItemModel_appendTreeNode(XAbstractItemModel* self,
                                      const XModelIndex* parent, int row,
                                      int col)
{
    XAbstractItemNode node;
    int parentId;
    if (!self) return -1;
    parentId = xaim_nodeParentId(self, parent);
    node.m_row = row;
    node.m_col = col;
    node.m_parentId = parentId;
    node.m_internalId = (int)XVector_size_base(&self->m_nodes);
    if (!XVector_push_back_1_base(&self->m_nodes, &node))
        return -1;
    return node.m_internalId;
}

/** @brief 节点删除后的 m_nodeCells 重排：被删节点条目丢弃，存活节点条目
 *         按「原下标 − 已删且更小下标数」迁到新 internalId。
 *  @details 必须在 m_nodes 重排**之前**用原始 doomed/n 调用（与节点的
 *           internalId 递减规则逐位同源）。新表分配失败 ⇒ 旧表全清（值
 *           释放）——错位比丢失危险，与 m_roleCells 重排同款 fail-closed。
 */
static void xaim_nodeCellsApplyRemoval(XAbstractItemModel* self,
                                       const uint8_t* doomed, int64_t n)
{
    XMap* oldMap = self ? self->m_nodeCells : NULL;
    XMap* newMap;
    XMap_iterator it;
    if (!oldMap || XContainer_size_base((const XContainer*)oldMap) == 0)
        return;
    newMap = xaim_nodeCellsCreate();
    if (!newMap) {
        XContainer_clear_base((XContainer*)oldMap); /* 值经登记析构逐个释放。 */
        return;
    }
    it = XMap_begin(oldMap);
    while (!XMap_iterator_isEnd(&it)) {
        XPair* pair = XMap_iterator_data(&it);
        const int64_t* key = pair ? (const int64_t*)XPair_first(pair) : NULL;
        XString** val = pair ? (XString**)XPair_second(pair) : NULL;
        if (key && val && *val) {
            int64_t id = *key >> 16;
            int role = (int)(*key & 0xFFFF);
            int64_t j;
            int64_t shift = 0;
            if (id >= 0 && id < n && !doomed[id]) {
                for (j = 0; j <= id; ++j) {
                    if (doomed[j]) ++shift;
                }
                {
                    int64_t newKey = xaim_nodeCellKey(id - shift, role);
                    if (XMap_insert_base((XMapBase*)newMap, &newKey, val)) {
                        *val = NULL;   /* 所有权转移，旧表析构不再释放。 */
                    } else {
                        XClassDelete((XClass*)*val);  /* 插入失败 fail-closed。 */
                        *val = NULL;
                    }
                }
            } else {
                XClassDelete((XClass*)*val);      /* 被删节点条目：值释放。 */
                *val = NULL;
            }
        }
        XMap_iterator_add(oldMap, &it);
    }
    XClassDelete((XClass*)oldMap);
    self->m_nodeCells = newMap;
}

int XAbstractItemModel_removeTreeNode(XAbstractItemModel* self,
                                      int internalId)
{
    int64_t i;
    int64_t n;
    int removed = 0;
    uint8_t* doomed;
    if (!self || internalId < 0) return 0;
    n = (int64_t)XVector_size_base(&self->m_nodes);
    if ((int64_t)internalId >= n) return 0;
    /* 待删集合 = 目标节点 + 其全部后代（沿 parentId 求传递闭包）。
       用位图而非「边删边比较 parentId」：后者在目标被删后 parentId 判据
       会命中 m_parentId == -1 的**无关根级兄弟节点**（曾被误删）。 */
    doomed = (uint8_t*)XCalloc_System((size_t)n, 1);
    if (!doomed) return 0;
    doomed[internalId] = 1;
    {
        int changed;
        do {
            changed = 0;
            for (i = 0; i < n; ++i) {
                const XAbstractItemNode* node =
                    (const XAbstractItemNode*)XVector_at_base(&self->m_nodes, i);
                if (!node || doomed[i]) continue;
                if (node->m_parentId >= 0 && (int64_t)node->m_parentId < n &&
                    doomed[node->m_parentId]) {
                    doomed[i] = 1;
                    changed = 1;
                }
            }
        } while (changed);
    }
    /* §SP-03 节点逐角色数据随 internalId 重排（必须在 m_nodes 重排前用
       原始 doomed/n 计算新下标；被删节点条目一并释放）。 */
    xaim_nodeCellsApplyRemoval(self, doomed, n);
    /* 从大到小删除（大下标先删，小下标不受左移影响），每次删完把
       internalId / parentId 大于被删下标的节点各减 1——维持
       「internalId == 向量下标」不变式（parentIndex/indexTree/
       rowCountOfId 全靠它当下标用；此前漏了重排，删一个兄弟后
       其余节点的父链全部解错位）。 */
    for (i = n - 1; i >= 0; --i) {
        int64_t j;
        if (!doomed[i]) continue;
        XVector_remove_base(&self->m_nodes, i, 1);
        ++removed;
        for (j = 0; j < (int64_t)XVector_size_base(&self->m_nodes); ++j) {
            XAbstractItemNode* node =
                (XAbstractItemNode*)XVector_at_base(&self->m_nodes, j);
            if (!node) continue;
            if (node->m_internalId > (int)i) node->m_internalId -= 1;
            if (node->m_parentId > (int)i) node->m_parentId -= 1;
        }
    }
    XFree_System(doomed);
    return removed;
}

/** @brief parent 虚槽**基类缺省**（原 XAbstractItemModel_parentIndex 函数体
 *         原样搬入，默认体=现行为；对标 Qt qabstractitemmodel.h:273 纯虚
 *         parent(const QModelIndex&)）。 */
static XModelIndex VXAbstractItemModel_parent(const XAbstractItemModel* self,
                                              const XModelIndex* index)
{
    const XAbstractItemNode* node;
    int parentId;
    /* 平铺模型无树节点 ⇒ 恒无效（根级子项的父是无效 QModelIndex，对齐 Qt）。 */
    if (!self || !index || !XModelIndex_isValid(index))
        return XModelIndex_invalid();
    if (XVector_size_base(&self->m_nodes) == 0)
        return XModelIndex_invalid();
    {
        int64_t selfId = (int64_t)XModelIndex_internalId(index);
        if (selfId < 0 || selfId >= (int64_t)XVector_size_base(&self->m_nodes))
            return XModelIndex_invalid();
        node = (const XAbstractItemNode*)XVector_at_base(&self->m_nodes,
                                                          selfId);
    }
    if (!node) return XModelIndex_invalid();
    parentId = node->m_parentId;
    if (parentId < 0) return XModelIndex_invalid();  /* 根 */
    if ((int64_t)parentId >= (int64_t)XVector_size_base(&self->m_nodes))
        return XModelIndex_invalid();
    {
        const XAbstractItemNode* pnode =
            (const XAbstractItemNode*)XVector_at_base(&self->m_nodes,
                                                       (int64_t)parentId);
        if (!pnode) return XModelIndex_invalid();
        return XModelIndex_make(pnode->m_row, pnode->m_col,
                                (uintptr_t)pnode->m_internalId, self);
    }
}

/** @brief parent 虚槽对外入口（对标 Qt 的 parent(const QModelIndex&) 纯虚）：
 *         按虚表槽分派，未绑虚表/槽未注册时回落上述基类缺省。派生模型槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_Parent,
 *         XModelIndex(*)(const XAbstractItemModel*, const XModelIndex*))。 */
XModelIndex XAbstractItemModel_parentIndex(const XAbstractItemModel* self,
                                            const XModelIndex* index)
{
    if (!self || !XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_Parent, bool))
        return VXAbstractItemModel_parent(self, index);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_Parent,
        XModelIndex (*)(const XAbstractItemModel*, const XModelIndex*))(
            self, index);
}

XModelIndex XAbstractItemModel_indexTree(const XAbstractItemModel* self, int row,
                                         int column, const XModelIndex* parent)
{
    int parentId;
    int id;
    if (!self) return XModelIndex_invalid();
    if (row < 0 || column < 0) return XModelIndex_invalid();
    parentId = xaim_nodeParentId(self, parent);
    id = xaim_findNode(self, parentId, row, column);
    if (id < 0 || (int64_t)id >= (int64_t)XVector_size_base(&self->m_nodes))
        return XModelIndex_invalid();
    {
        const XAbstractItemNode* node =
            (const XAbstractItemNode*)XVector_at_base(&self->m_nodes,
                                                       (int64_t)id);
        if (!node) return XModelIndex_invalid();
        return XModelIndex_make(node->m_row, node->m_col,
                                (uintptr_t)node->m_internalId, self);
    }
}

XModelIndex XAbstractItemModel_childIndexAt(const XAbstractItemModel* self,
                                            const XModelIndex* parent,
                                            int position, int column)
{
    /* 〔SP-03〕按父内位置取子：m_row 升序（同值 internalId 升序）第
       position 个、列号匹配的子节点。子行号不连续（如根下从 (5,0) 起）
       时 indexTree(position,column,parent) 未命中，视图可见行 → 子索引
       必须走本入口；返回索引的 internalId 即节点下标，供 dataRoleIndex
       按节点数据解析。 */
    int64_t i;
    int64_t n;
    int parentId;
    if (!self || position < 0 || column < 0) return XModelIndex_invalid();
    parentId = xaim_nodeParentId(self, parent);
    n = (int64_t)XContainer_size_base((const XContainer*)&self->m_nodes);
    for (i = 0; i < n; ++i) {
        const XAbstractItemNode* node =
            (const XAbstractItemNode*)XVector_at_base(&self->m_nodes, i);
        int64_t j;
        int rank = 0;
        if (!node || node->m_parentId != parentId ||
            node->m_col != column)
            continue;
        /* 统计比 node 更靠前的同父子节点（行号小者在前；同行按下标）。 */
        for (j = 0; j < n; ++j) {
            const XAbstractItemNode* other =
                (const XAbstractItemNode*)XVector_at_base(&self->m_nodes, j);
            if (!other || j == i || other->m_parentId != parentId ||
                other->m_col != column)
                continue;
            if (other->m_row < node->m_row ||
                (other->m_row == node->m_row &&
                 other->m_internalId < node->m_internalId))
                ++rank;
        }
        if (rank == position)
            return XModelIndex_make(node->m_row, node->m_col,
                                    (uintptr_t)node->m_internalId, self);
    }
    return XModelIndex_invalid();
}

int XAbstractItemModel_childPosition(const XAbstractItemModel* self,
                                     const XModelIndex* parent,
                                     const XModelIndex* index)
{
    const XAbstractItemNode* node;
    int parentId;
    int64_t i;
    int64_t n;
    int rank = 0;
    if (!self || !index || !XModelIndex_isValid(index)) return -1;
    node = xaim_nodeForIndex(self, index);
    if (!node) return -1;
    parentId = xaim_nodeParentId(self, parent);
    if (node->m_parentId != parentId) return -1;
    n = (int64_t)XContainer_size_base((const XContainer*)&self->m_nodes);
    for (i = 0; i < n; ++i) {
        const XAbstractItemNode* other =
            (const XAbstractItemNode*)XVector_at_base(&self->m_nodes, i);
        if (!other || other == node || other->m_parentId != parentId ||
            other->m_col != node->m_col)
            continue;
        if (other->m_row < node->m_row ||
            (other->m_row == node->m_row &&
             other->m_internalId < node->m_internalId))
            ++rank;
    }
    return rank;
}

int XAbstractItemModel_parent(const XAbstractItemModel* self, int row, int col)
{
    /* 整型 parent 口径：从 (row,col) 反查节点父级；平铺模型无节点 ⇒ -1。 */
    int id;
    const XAbstractItemNode* node;
    if (!self) return -1;
    id = xaim_findNode(self, -1, row, col);
    if (id < 0) return -1;
    node = (const XAbstractItemNode*)XVector_at_base(&self->m_nodes,
                                                      (int64_t)id);
    if (!node) return -1;
    return node->m_parentId;
}

int XAbstractItemModel_rowCountAt(const XAbstractItemModel* self,
                                   const XModelIndex* parent)
{
    int parentId;
    if (!self) return 0;
    parentId = xaim_nodeParentId(self, parent);
    if (parentId < 0) return self->m_rows;  /* 根 = 顶层行数 */
    return xaim_countChildren(self, parentId);
}

int XAbstractItemModel_rowCountOfId(const XAbstractItemModel* self,
                                    int parentId)
{
    if (!self) return 0;
    if (parentId < 0) return self->m_rows;
    return xaim_countChildren(self, parentId);
}

int XAbstractItemModel_columnCountAt(const XAbstractItemModel* self,
                                      const XModelIndex* parent)
{
    int parentId;
    if (!self) return 0;
    parentId = xaim_nodeParentId(self, parent);
    if (parentId < 0) return self->m_cols;  /* 根 = 顶层列数 */
    /* 层级父下：有子节点取首子列号（本库节点列号恒 0），否则 0；仅维度占位。 */
    if (xaim_countChildren(self, parentId) > 0)
        return 1;
    return 0;
}

bool XAbstractItemModel_hasChildrenAtIndex(const XAbstractItemModel* self,
                                           const XModelIndex* parent)
{
    if (!self) return false;
    if (!parent || !XModelIndex_isValid(parent))
        return self->m_rows > 0 && self->m_cols > 0;  /* 根：退化 hasChildren */
    return xaim_countChildren(self, xaim_nodeParentId(self, parent)) > 0;
}

/* ==================== 维度 ==================== */

/** @brief rowCount 虚槽的基类缺省实现（对标 Qt 6.8：rowCount 是**纯虚**
 *         qabstractitemmodel.h:276，Qt 侧无基类缺省；本框架基类给出内存
 *         模型的实际行数 m_rows）。 */
static int VXAbstractItemModel_rowCount(const XAbstractItemModel* self)
{ return self ? self->m_rows : 0; }

/** @brief rowCount 虚槽对外入口：按虚表槽分派（对标 virtual rowCount，
 *         qabstractitemmodel.h:276）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_RowCount,
 *         int(*)(const XAbstractItemModel*))。
 *  @note NULL 模型返回 0（与既有口径一致；self 形参文档明写「可为
 *        NULL」⇒ 此处**不打印参数错误**，与「NULL 即非法参数」的入口
 *        分开处理）。 */
int XAbstractItemModel_rowCount(const XAbstractItemModel* self)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return 0;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_RowCount, bool))
        return VXAbstractItemModel_rowCount(self);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_RowCount,
                                int (*)(const XAbstractItemModel*))(self);
}

/** @brief columnCount 虚槽的基类缺省实现（对标 Qt 6.8：columnCount 是
 *         **纯虚** qabstractitemmodel.h:277，Qt 侧无基类缺省；本框架基类
 *         给出内存模型的实际列数 m_cols）。 */
static int VXAbstractItemModel_columnCount(const XAbstractItemModel* self)
{ return self ? self->m_cols : 0; }

/** @brief columnCount 虚槽对外入口：按虚表槽分派（对标 virtual
 *         columnCount，qabstractitemmodel.h:277）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_ColumnCount,
 *         int(*)(const XAbstractItemModel*))。 */
int XAbstractItemModel_columnCount(const XAbstractItemModel* self)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return 0;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_ColumnCount, bool))
        return VXAbstractItemModel_columnCount(self);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_ColumnCount,
                                int (*)(const XAbstractItemModel*))(self);
}

/* ==================== 索引契约（对标 QAbstractItemModel） ==================== */

bool XAbstractItemModel_hasIndex(const XAbstractItemModel* self, int row,
                                 int column)
{
    /* 对齐 Qt 6.8 hasIndex（qabstractitemmodel.cpp:1965-1970，原文
       `return row < rowCount(parent) && column < columnCount(parent);`）：
       两个上界都走**虚槽入口** ⇒ 派生模型覆写 rowCount/columnCount 后
       hasIndex 同步跟随（2026-12-11 MODEL 复核；旧 m_rows/m_cols 直读
       做不到这一点）。负值仍按 Qt 前置早退。 */
    if (!self || row < 0 || column < 0) return false;
    return row < XAbstractItemModel_rowCount(self) &&
           column < XAbstractItemModel_columnCount(self);
}

/** @brief index 虚槽**基类缺省**（原公开入口体原样搬入，默认体=现根级
 *         实现；对标 Qt qabstractitemmodel.h:271 virtual index）。 */
static bool VXAbstractItemModel_index(const XAbstractItemModel* self, int row,
                                      int column, int* outRow, int* outCol)
{
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!XAbstractItemModel_hasIndex(self, row, column)) return false;
    if (outRow) *outRow = row;
    if (outCol) *outCol = column;
    return true;
}

/** @brief index 虚槽对外入口：按虚表槽分派（对标 virtual index）。派生模型
 *         槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_Index,
 *         bool(*)(const XAbstractItemModel*, int, int, int*, int*))。 */
bool XAbstractItemModel_index(const XAbstractItemModel* self, int row,
                              int column, int* outRow, int* outCol)
{
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!self || !XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_Index, bool))
        return VXAbstractItemModel_index(self, row, column, outRow, outCol);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_Index,
        bool (*)(const XAbstractItemModel*, int, int, int*, int*))(
            self, row, column, outRow, outCol);
}

/** @brief sibling 虚槽的**基类缺省**（对标 QAbstractItemModel::sibling
 *         virtual，qabstractitemmodel.h:275；Qt 缺省
 *         qabstractitemmodel.cpp:2002-2005：
 *         `(row == idx.row() && column == idx.column()) ? idx
 *          : index(row, column, parent(idx))`）。
 *  @details 〔2026-11-25 G2 提槽〕函数体自原普通函数原样搬入（逐条等价）：
 *           本库平面模型父恒为根 ⇒ sibling = index(row, column)，与
 *           `XAbstractItemModel_index` 同源；来源索引（fromRow/fromCol）
 *           只作 Qt 形参承载，不参与计算。 */
static bool VXAbstractItemModel_sibling(const XAbstractItemModel* self,
                                        int row, int column, int fromRow,
                                        int fromCol, int* outRow, int* outCol)
{
    /* 平面模型父恒为根：sibling = index(row, column, parent(idx))，与
       index() 同源；来源索引只作合法性说明（不参与计算）。 */
    (void)fromRow;
    (void)fromCol;
    return XAbstractItemModel_index(self, row, column, outRow, outCol);
}

bool XAbstractItemModel_sibling(const XAbstractItemModel* self, int row,
                                int column, int fromRow, int fromCol,
                                int* outRow, int* outCol)
{
    /* 〔2026-11-25 G2 提槽〕公开入口**按虚槽
       `EXAbstractItemModel_Sibling` 分派**（对标 Qt
       `Q_INVOKABLE virtual QModelIndex sibling(...) const`，
       qabstractitemmodel.h:275；派生覆写可改写同父兄弟解析）。
       未绑虚表或槽未注册时回落基类缺省
       `VXAbstractItemModel_sibling`（原实现）。 */
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!self) return false;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_Sibling, bool)) {
        return VXAbstractItemModel_sibling(self, row, column, fromRow, fromCol,
                                          outRow, outCol);
    }
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_Sibling,
        bool (*)(const XAbstractItemModel*, int, int, int, int, int*,
                 int*))(self, row, column, fromRow, fromCol, outRow, outCol);
}

bool XAbstractItemModel_checkIndex(const XAbstractItemModel* self, int row,
                                   int col, int options)
{
    /* 逐条对齐 Qt 6.8 QAbstractItemModel::checkIndex
       （qabstractitemmodel.cpp:3586-3641）：
       ① 无效索引（Qt 的 !index.isValid()，本库以 row<0 || col<0 表达）
          只有在声明了 IndexIsValid 时才算违规；
       ② 有效索引的行/列仍须非负（Qt 的 has negative row/column 分支）；
       ③ 未声明 DoNotUseParent 时：ParentIsInvalid 要求父索引无效，
          随后按父索引的 rowCount/columnCount 做区间校验——Qt 的区间
          校验整段位于该 if 内，故 DoNotUseParent 会**连同区间检查一起
          跳过**（不是只跳父链）。本库平铺模型的 parent 恒为根（-1），
          故 ③ 的父链条件恒满足、区间即 self 的行/列数。 */
    if (row < 0 || col < 0) {
        /* ① 无效索引：Qt 无条件信任（除非调用方声明 IndexIsValid）。 */
        if (options & XCheckIndexOption_IndexIsValid) return false;
        return true;
    }
    if (!(options & XCheckIndexOption_DoNotUseParent)) {
        int parentRow;
        if (options & XCheckIndexOption_ParentIsInvalid) {
            parentRow = XAbstractItemModel_parent(self, row, col);
            if (parentRow != -1) return false;
        }
        if (!self) return false; /* 无模型 ⇒ 无可校验的行/列数。 */
        if (row >= XAbstractItemModel_rowCount(self)) return false;
        if (col >= XAbstractItemModel_columnCount(self)) return false;
    }
    return true;
}

void XAbstractItemModel_setDimension(XAbstractItemModel* self,
                                     int rows, int cols)
{
    size_t oldCells;
    int oldRows;
    int oldCols;
    XVector newCells;
    bool cellsRebuilt = false;
    if (!self || rows < 0 || cols < 0) return;
    oldRows = self->m_rows;
    oldCols = self->m_cols;
    if (rows == oldRows && cols == oldCols) return;
    oldCells = XVector_size_base(&self->m_cells);
    /* 单元格：行主序一维向量，尺寸恒等于 rows*cols。列数变化时**必须按新
       行距重排**——直接 resize 会把 row1col0 留在下标 1（新行距下那已是
       row0col1），扩列与缩列都会错位（历史注记「扩列错位已消除」与实现
       不符，此处按 (row,col) 逐格搬迁修正）。缩容裁剪的格经元素回调释放，
       新增格补 NULL。表头向量按新维度裁剪/补位。任一分配失败即保持原
       维度（已成功的表头 resize 尽量回滚）。 */
    if (cols != oldCols && oldCells > 0) {
        int r;
        int c;
        xaim_vectorInit(&newCells);
        if (!XVector_resize_base(&newCells, (size_t)rows * (size_t)cols)) {
            XClassDeinit(&newCells);
            return;
        }
        for (r = 0; r < rows && r < oldRows; ++r) {
            for (c = 0; c < cols && c < oldCols; ++c) {
                XString** src = xaim_cellSlot(self, r, c);
                if (!src || !*src) continue;
                /* 指针搬迁（所有权转移）：旧槽置 NULL，旧向量析构只释放
                   被裁掉的格，不会二次释放。 */
                *(XString**)XVector_at_base(
                    &newCells, (int64_t)r * cols + c) = *src;
                *src = NULL;
            }
        }
        cellsRebuilt = true;
    }
    if (!XVector_resize_base(&self->m_hHeader, (size_t)cols)) {
        if (cellsRebuilt) XClassDeinit(&newCells);
        return;
    }
    if (!XVector_resize_base(&self->m_vHeader, (size_t)rows)) {
        if (cellsRebuilt) XClassDeinit(&newCells);
        XVector_resize_base(&self->m_hHeader, (size_t)oldCols);
        return;
    }
    if (cellsRebuilt) {
        /* 旧表（含被裁格格）经析构回调释放后换成重排好的新表。 */
        XClassDeinit(&self->m_cells);
        xaim_vectorInit(&self->m_cells);
        XClassMove(&self->m_cells, &newCells);
        XClassDeinit(&newCells);
    } else if (!XVector_resize_base(&self->m_cells,
                                    (size_t)rows * (size_t)cols)) {
        XVector_resize_base(&self->m_vHeader, (size_t)oldRows);
        XVector_resize_base(&self->m_hHeader, (size_t)oldCols);
        return;
    }
    /* 结构变化协议（对标 Qt begin/end 两段式）：先发 aboutTo（闭区间），
       改维度与数据后发事后信号。行/列各自的区间按旧维度解释：
       增行 = [oldRows, rows-1]，减行 = [rows, oldRows-1]（Qt 的删除区间
       也是闭区间）。 */
    if (rows > oldRows)
        xaim_emitRows(self,
                      (size_t)XAbstractItemModel_rowsAboutToBeInserted_signal,
                      oldRows, rows - 1);
    else if (rows < oldRows)
        xaim_emitRows(self,
                      (size_t)XAbstractItemModel_rowsAboutToBeRemoved_signal,
                      rows, oldRows - 1);
    if (cols > oldCols)
        xaim_emitRows(
            self,
            (size_t)XAbstractItemModel_columnsAboutToBeInserted_signal,
            oldCols, cols - 1);
    else if (cols < oldCols)
        xaim_emitRows(
            self,
            (size_t)XAbstractItemModel_columnsAboutToBeRemoved_signal,
            cols, oldCols - 1);
    self->m_rows = rows;
    self->m_cols = cols;
    /* GAP-05：保留新界内逐角色条目、剪除越界（值经登记析构释放）——与
       m_cells 的缩容裁剪同口径；先于行/列事后信号发射 ⇒ 信号处理器可见
       一致态。 */
    {
        XAimRemapClip ctx;
        ctx.rows = rows;
        ctx.cols = cols;
        xaim_roleCellsRemap(self, xaim_remapClip, &ctx);
    }
    if (rows > oldRows)
        xaim_emitRows(self, (size_t)XAbstractItemModel_rowsInserted_signal,
                      oldRows, rows - 1);
    else if (rows < oldRows)
        xaim_emitRows(self, (size_t)XAbstractItemModel_rowsRemoved_signal,
                      rows, oldRows - 1);
    /* 列数变化同样要发结构变化信号（对标 Qt columnsInserted/
       columnsRemoved）：此前 setDimension 只发行族，视图挂在
       columnsInserted 上的刷新槽收不到通知。 */
    if (cols > oldCols)
        xaim_emitRows(self, (size_t)XAbstractItemModel_columnsInserted_signal,
                      oldCols, cols - 1);
    else if (cols < oldCols)
        xaim_emitRows(self, (size_t)XAbstractItemModel_columnsRemoved_signal,
                      cols, oldCols - 1);
}

/* 【冗余 API 清理 2026-11-11】setRowCount/setColumnCount 纯包装已删除，
 * 维度变化统一走 XAbstractItemModel_setDimension（见头文件说明）。 */

/* ==================== 数据 ==================== */

const XString* XAbstractItemModel_data(const XAbstractItemModel* self,
                                       int row, int col)
{
    /* 〔2026-12-11 MODEL 复核〕对标 Qt `data(index, DisplayRole)`：转调
       角色数据虚槽的 DisplayRole，派生模型覆写 Data 槽后本入口同步跟随。 */
    return XAbstractItemModel_dataRole(self, row, col,
                                       XItemDataRole_DisplayRole);
}

const char* XAbstractItemModel_data_2(const XAbstractItemModel* self,
                                      int row, int col)
{
    const XString* s;
    s = XAbstractItemModel_data(self, row, col);
    return s ? XString_toUtf8(s) : "";
}

/** @brief setData 虚槽的基类缺省实现（对标 Qt 6.8：setData 是 virtual，
 *         qabstractitemmodel.h:281；Qt 缺省实现**不做任何事并返回 false**
 *         （qabstractitemmodel.cpp:2041-2047）——本框架基类缺省**真的写
 *         单元格**（既有语义，本批只开「可覆写」能力、不改语义）。 */
static bool VXAbstractItemModel_setData(XAbstractItemModel* self, int row,
                                        int col, const XString* value)
{
    XString** slot;
    XString* repl;
    if (!self) return false;
    slot = xaim_cellSlot(self, row, col);
    if (!slot) return false;
    /* 同对象守卫：setItemData 的入表值是单元格 XString 的**借用指针**
     * （itemData 注：借用、禁止释放），逐 role 写回时 Display/Edit 两表
     * 项指向同一对象——首条 setData 在此处早退后对象仍存活，后续表项
     * 同样命中守卫；若无此守卫，首条的 XClassDelete(*slot) 会释放
     * value 本体，下一条的 XString_create_copy(value) 即堆 UAF
     * （ASan heap-use-after-free，qt-align dataRolesAndMime 实证）。 */
    if (value && value == *slot) return true;
    repl = value ? XString_create_copy(value) : NULL;
    if (value && !repl) return false;
    if (*slot) XClassDelete(*slot);
    *slot = repl;
    /* 单格写入：Qt 五参数 dataChanged 形状（左上==右下），roles 取
       Display|Edit（本模型两角色同通道）。 */
    xaim_emitDataChanged(self, row, col, row, col, XAIM_TEXT_ROLES_MASK);
    return true;
}

/** @brief setData 虚槽对外入口：按虚表槽分派（对标 virtual setData，
 *         qabstractitemmodel.h:281）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_SetData,
 *         bool(*)(XAbstractItemModel*, int, int, const XString*))。 */
bool XAbstractItemModel_setData(XAbstractItemModel* self, int row, int col,
                                const XString* value)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_SetData, bool))
        return VXAbstractItemModel_setData(self, row, col, value);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_SetData,
                                bool (*)(XAbstractItemModel*, int, int,
                                         const XString*))(self, row, col,
                                                          value);
}

bool XAbstractItemModel_setData_2(XAbstractItemModel* self, int row, int col,
                                  const char* value)
{
    XString* tmp = NULL;
    bool ok;
    if (value) {
        tmp = XString_create_utf8(value);
        if (!tmp) return false;
    }
    ok = XAbstractItemModel_setData(self, row, col, tmp);
    if (tmp) XClassDelete(tmp);
    return ok;
}

/* ==================== §B2 多角色数据 / MIME ==================== */

/** @brief data 虚槽**基类缺省**（原 XAbstractItemModel_dataRole 函数体原样
 *         搬入，默认体=现行为；对标 Qt qabstractitemmodel.h:280 纯虚 data）。
 *  @note Display/Edit 分支直接走 xaim_cellSlot（原公开入口的直取口径），
 *        不再转调 XAbstractItemModel_data——后者现转调 DisplayRole 虚槽，
 *        若在此回呼会形成递归。 */
static const XString* VXAbstractItemModel_data(const XAbstractItemModel* self,
                                               int row, int col, int role)
{
    /* Display(0)/Edit(2) 同通道走 m_cells 主通道（既有口径不变）。 */
    if (role == XItemDataRole_DisplayRole || role == XItemDataRole_EditRole) {
        XString** slot = xaim_cellSlot(self, row, col);
        return (slot && *slot) ? *slot : NULL;
    }
    /* GAP-05：其余角色查 m_roleCells 逐角色稀疏表；无条目 ⇒ NULL（等价
       Qt 无效 QVariant）。读侧同样按打包边界守卫——超边界 role 的 key
       会与相邻段位混叠（如 role=2^16 等价 col+1 的低段），不守卫就可能
       取到别的格的数据。 */
    {
        XMap* map = self ? self->m_roleCells : NULL;
        int64_t key;
        XString* const* val;
        if (!map || row < 0 || col < 0 ||
            (int64_t)row >= XAIM_ROLECELL_ROW_MAX ||
            (int64_t)col >= XAIM_ROLECELL_COL_MAX ||
            role < 0 || (int64_t)role >= XAIM_ROLECELL_ROLE_MAX)
            return NULL;
        key = xaim_roleCellKey(row, col, role);
        val = (XString* const*)XMap_value_base((XMapBase*)map, &key);
        return (val && *val) ? *val : NULL;
    }
}

/** @brief data 虚槽对外入口：按虚表槽分派（对标 virtual data）。派生模型槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_Data,
 *         const XString*(*)(const XAbstractItemModel*, int, int, int))。 */
const XString* XAbstractItemModel_dataRole(const XAbstractItemModel* self,
                                          int row, int col, int role)
{
    if (!self || !XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_Data, bool))
        return VXAbstractItemModel_data(self, row, col, role);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_Data,
        const XString* (*)(const XAbstractItemModel*, int, int, int))(
            self, row, col, role);
}

/* ==================== §SP-03 internalId 索引数据通道 ==================== */

const XString* XAbstractItemModel_dataRoleIndex(
    const XAbstractItemModel* self, const XModelIndex* index, int role)
{
    const XAbstractItemNode* node;
    if (!self || !index || !XModelIndex_isValid(index)) return NULL;
    if (XModelIndex_model(index) != self) return NULL; /* 非本模型索引。 */
    node = xaim_nodeForIndex(self, index);
    /* 子节点（parentId>=0）⇒ 只读 m_nodeCells（未写=空，等价 Qt 无效
       QVariant）；绝不再拿父内行号读平面格。
       Display/Edit 同通道（与 m_cells 平面通道及 QStandardItemModel 的
       `if (role == Qt::EditRole) role = Qt::DisplayRole` 同口径）。 */
    if (node && node->m_parentId >= 0) {
        if (role == XItemDataRole_EditRole)
            role = XItemDataRole_DisplayRole;
        return xaim_nodeCellLookup(self, (int64_t)node->m_internalId, role);
    }
    /* 顶层节点/未登记坐标：回落平面 (row,col) 通道（兼容既有 API）。 */
    return XAbstractItemModel_dataRole(self, XModelIndex_row(index),
                                       XModelIndex_column(index), role);
}

/** @brief 索引写入的 dataChanged 行域：子节点用**父内位置**（视图可见行），
 *         顶层/未登记坐标用原 row。
 *  @details 〔SP-03 复核修·medium〕本库 dataChanged 信号没有 parent 载荷
 *           （五参形状：topRow/topCol/bottomRow/bottomCol/roles），而视图/
 *           组合框把行域当可见行消费。子节点的 m_row 是父内行号，行号不
 *           连续（如根下从 (5,0) 起）时若原样发射，会与 m_currentIndex 等
 *           可见行判据错位（当前项文本变化不发 currentTextChanged、非当前
 *           行反被当当前行）。故按 childPosition 换成位置；取不到位置时
 *           回退原行号（fail-safe）。
 */
static int xaim_indexEmitRow(const XAbstractItemModel* self,
                             const XModelIndex* index)
{
    const XAbstractItemNode* node = xaim_nodeForIndex(self, index);
    if (!node || node->m_parentId < 0) return XModelIndex_row(index);
    {
        const XAbstractItemNode* pnode =
            (const XAbstractItemNode*)XVector_at_base(
                &self->m_nodes, (int64_t)node->m_parentId);
        if (pnode) {
            XModelIndex parentIdx = XModelIndex_make(
                pnode->m_row, pnode->m_col, (uintptr_t)pnode->m_internalId,
                self);
            int pos = XAbstractItemModel_childPosition(self, &parentIdx,
                                                       index);
            if (pos >= 0) return pos;
        }
    }
    return XModelIndex_row(index);
}

int XAbstractItemModel_flagsIndex(const XAbstractItemModel* self,
                                  const XModelIndex* index)
{
    const XAbstractItemNode* node;
    if (!self || !index || !XModelIndex_isValid(index))
        return XItemFlag_NoItemFlags;
    node = xaim_nodeForIndex(self, index);
    /* 仅子节点走节点口径；顶层节点/未登记坐标回落平面 flags（保留派生
       模型对顶层格的 flags 覆写语义）。 */
    if (node && node->m_parentId >= 0)
        return XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled;
    return XAbstractItemModel_flags_base(self, XModelIndex_row(index),
                                         XModelIndex_column(index));
}

bool XAbstractItemModel_setDataRoleIndex(XAbstractItemModel* self,
                                         const XModelIndex* index, int role,
                                         const XString* value)
{
    const XAbstractItemNode* node;
    XString* copy;
    bool ok;
    if (!self || !index || !XModelIndex_isValid(index)) return false;
    if (XModelIndex_model(index) && XModelIndex_model(index) != self)
        return false;
    if (role < 0 || (int64_t)role >= XAIM_NODECELL_ROLE_MAX) return false;
    node = xaim_nodeForIndex(self, index);
    if (node && node->m_parentId >= 0) {
        int storedRole = (role == XItemDataRole_EditRole)
                             ? (int)XItemDataRole_DisplayRole : role;
        int emitRow;
        copy = value ? XString_create_copy(value) : NULL;
        if (value && !copy) return false;
        ok = xaim_nodeCellAdopt(self, (int64_t)node->m_internalId,
                                storedRole, copy);
        emitRow = xaim_indexEmitRow(self, index);
        if (ok)
            xaim_emitDataChanged(self, emitRow, XModelIndex_column(index),
                                 emitRow, XModelIndex_column(index),
                                 (storedRole == XItemDataRole_DisplayRole)
                                     ? 0x5   /* Display|Edit（文本通道同源）。 */
                                     : ((storedRole < 32)
                                            ? (1 << storedRole) : 0));
        return ok;
    }
    /* 顶层/未登记索引：Display/Edit 走虚槽 setData（派生覆写跟随）；其余
       角色走平面 m_roleCells（与 setItemData 既有口径同源）。 */
    if (role == XItemDataRole_DisplayRole || role == XItemDataRole_EditRole)
        return XAbstractItemModel_setData(self, XModelIndex_row(index),
                                          XModelIndex_column(index), value);
    return xaim_setRoleCell(self, XModelIndex_row(index),
                            XModelIndex_column(index), role, value);
}

bool XAbstractItemModel_setItemDataIndex(XAbstractItemModel* self,
                                         const XModelIndex* index,
                                         const XMap* map)
{
    const XAbstractItemNode* node;
    XMap_iterator it;
    int rolesMask = 0;
    if (!self || !index || !XModelIndex_isValid(index) || !map) return false;
    if (XModelIndex_model(index) && XModelIndex_model(index) != self)
        return false;
    node = xaim_nodeForIndex(self, index);
    if (!node || node->m_parentId < 0) {
        /* 顶层/未登记索引：转发既有 setItemData（虚槽分派，兼容不变）。 */
        return XAbstractItemModel_setItemData(self, XModelIndex_row(index),
                                              XModelIndex_column(index), map);
    }
    /* 子节点：逐角色入 m_nodeCells，全部成功后发一条 dataChanged（角色
       位掩码合并；任一失败即 false——Qt setItemData 基类缺省口径）。 */
    it = XMap_begin((XMap*)map);
    while (!XMap_iterator_isEnd(&it)) {
        XPair* pair = XMap_iterator_data(&it);
        const int* key = pair ? (const int*)XPair_first(pair) : NULL;
        const XString* const* val =
            pair ? (const XString* const*)XPair_second(pair) : NULL;
        int role = key ? *key : -1;
        XString* copy;
        if (role < 0 || (int64_t)role >= XAIM_NODECELL_ROLE_MAX) return false;
        if (role == XItemDataRole_EditRole)
            role = (int)XItemDataRole_DisplayRole; /* Display/Edit 同通道。 */
        copy = (val && *val) ? XString_create_copy(*val) : NULL;
        if (val && *val && !copy) return false;
        if (!xaim_nodeCellAdopt(self, (int64_t)node->m_internalId, role,
                                copy))
            return false;
        if (role == XItemDataRole_DisplayRole)
            rolesMask |= 0x5; /* Display|Edit（文本通道同源）。 */
        else if (role < 32)
            rolesMask |= (1 << role);
        XMap_iterator_add((XMap*)map, &it);
    }
    {
        int emitRow = xaim_indexEmitRow(self, index);
        xaim_emitDataChanged(self, emitRow, XModelIndex_column(index),
                             emitRow, XModelIndex_column(index), rolesMask);
    }
    return true;
}

/** @brief itemData 虚槽的基类缺省实现（对标 Qt 6.8：itemData 是 virtual，
 *         qabstractitemmodel.h:288；Qt 缺省实现遍历 `role < Qt::UserRole`
 *         逐个取 data()、有效者入表，qabstractitemmodel.cpp:2017-2028）。
 */
static XMap* VXAbstractItemModel_itemData(const XAbstractItemModel* self,
                                          int row, int col)
{
    XMap* map;
    int role;
    /* 对标 Qt itemData：遍历 role < UserRole 逐一 data，有效者入表。GAP-05
       起 dataRole 合并 m_cells（Display/Edit）与 m_roleCells（其余角色）
       两通道 ⇒ 0..UserRole-1 统一经 dataRole 取。map 的 value 为借用
       XString*，禁止释放（见头文件注）。 */
    map = XMap_create(sizeof(int), sizeof(const XString*), Xint_compare);
    if (!map) return NULL;
    for (role = 0; role < XItemDataRole_UserRole; ++role) {
        const XString* v = XAbstractItemModel_dataRole(self, row, col, role);
        if (v) {
            XMap_insert_base(map, &role, &v);
        }
    }
    /* 存储面定案口径：追加该格 m_roleCells 中 ≥UserRole 的已存角色
       （0..255 已被上面遍历覆盖 ⇒ 只补 ≥256，天然去重）——写进来的任意
       角色可从 itemData 取回。 */
    {
        XMap* cells = self ? self->m_roleCells : NULL;
        if (cells && XMap_size_base((XMapBase*)cells) > 0) {
            XMap_iterator it = XMap_begin(cells);
            while (!XMap_iterator_isEnd(&it)) {
                XPair* pair = XMap_iterator_data(&it);
                const int64_t* key =
                    pair ? (const int64_t*)XPair_first(pair) : NULL;
                const XString* const* val =
                    pair ? (const XString* const*)XPair_second(pair) : NULL;
                if (key && val && *val) {
                    int r, c, stored;
                    xaim_roleCellUnpack(*key, &r, &c, &stored);
                    if (r == row && c == col &&
                        stored >= XItemDataRole_UserRole) {
                        /* val 本身就是「XString* 槽」的地址：直接把槽内容
                           （指针值）拷入目标表——多一层 &val 会把槽地址当
                           XString* 存进去（段错误实测）。 */
                        XMap_insert_base(map, &stored, val);
                    }
                }
                XMap_iterator_add(cells, &it);
            }
        }
    }
    return map;
}

/** @brief itemData 虚槽对外入口：按虚表槽分派（对标 virtual itemData，
 *         qabstractitemmodel.h:288）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_ItemData,
 *         XMap*(*)(const XAbstractItemModel*, int, int))。
 *  @note NULL 模型返回**空 map**（与既有口径一致；self 形参文档明写
 *        「可为 NULL（返回空 map）」⇒ 不打印参数错误）。 */
XMap* XAbstractItemModel_itemData(const XAbstractItemModel* self, int row,
                                  int col)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_itemData(self, row, col);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_ItemData, bool))
        return VXAbstractItemModel_itemData(self, row, col);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_ItemData,
                                XMap* (*)(const XAbstractItemModel*, int,
                                          int))(self, row, col);
}

/** @brief multiData 虚槽**基类缺省**（原公开入口函数体原样搬入；默认体=
 *         现行；对标 Qt qabstractitemmodel.cpp:3694-3698）。 */
static void VXAbstractItemModel_multiData(const XAbstractItemModel* self,
                                          int row, int col,
                                          XModelRoleData* span, int count)
{
    int i;
    if (!span || count <= 0) return;
    for (i = 0; i < count; ++i) span[i].m_data = NULL;
    if (!self) return;
    for (i = 0; i < count; ++i)
        span[i].m_data = XAbstractItemModel_dataRole(self, row, col,
                                                     span[i].m_role);
}

/** @brief multiData 虚槽对外入口：按虚表槽分派（对标 virtual multiData）。
 *         派生模型槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_MultiData,
 *         void(*)(const XAbstractItemModel*, int, int, XModelRoleData*, int))。 */
void XAbstractItemModel_multiData(const XAbstractItemModel* self, int row,
                                  int col, XModelRoleData* span, int count)
{
    if (!self || !XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_MultiData, bool)) {
        VXAbstractItemModel_multiData(self, row, col, span, count);
        return;
    }
    XClassGetVirtualFunc(
        self, EXAbstractItemModel_MultiData,
        void (*)(const XAbstractItemModel*, int, int, XModelRoleData*, int))(
            self, row, col, span, count);
}

/** @brief setItemData 虚槽的基类缺省实现（对标 Qt 6.8：setItemData 是
 *         virtual，qabstractitemmodel.h:289；Qt 缺省实现遍历 roles 逐个
 *         setData、**任一失败即返回 false**，qabstractitemmodel.cpp:2086-
 *         2103）。本框架基类缺省同口径，且经**本类的 SetData 虚槽**写入
 *         ⇒ 派生模型覆写 setData 后 setItemData 同步跟随（Qt 同款）。 */
static bool VXAbstractItemModel_setItemData(XAbstractItemModel* self, int row,
                                            int col, const XMap* map)
{
    XMap_iterator it;
    if (!self || !map) return false;
    /* 逐一落盘；任一失败即 false（Qt 基类缺省口径）：
       - Display/Edit ⇒ setData 既有同对象守卫（m_cells 主通道）；
       - 其余角色 ⇒ xaim_setRoleCell 深拷贝入逐角色稀疏表（NULL 值擦除；
         越界格/负值/超打包边界 fail-closed 拒——真失败样例契约见
         XModelIndexSelectionAlignTest 的 GAP-05 翻正段）。 */
    it = XMap_begin((XMap*)map);
    while (!XMap_iterator_isEnd(&it)) {
        XPair* pair = XMap_iterator_data(&it);
        const int* key = pair ? (const int*)XPair_first(pair) : NULL;
        const XString* const* val =
            pair ? (const XString* const*)XPair_second(pair) : NULL;
        int role = key ? *key : -1;
        bool ok;
        if (role == XItemDataRole_DisplayRole ||
            role == XItemDataRole_EditRole) {
            ok = XAbstractItemModel_setData(self, row, col,
                                         val && *val ? *val : NULL);
        } else {
            ok = xaim_setRoleCell(self, row, col, role,
                                  val && *val ? *val : NULL);
        }
        if (!ok) return false;
        XMap_iterator_add((XMap*)map, &it);
    }
    return true;
}

/** @brief setItemData 虚槽对外入口：按虚表槽分派（对标 virtual
 *         setItemData，qabstractitemmodel.h:289）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_SetItemData,
 *         bool(*)(XAbstractItemModel*, int, int, const XMap*))。 */
bool XAbstractItemModel_setItemData(XAbstractItemModel* self, int row,
                                    int col, const XMap* map)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_SetItemData, bool))
        return VXAbstractItemModel_setItemData(self, row, col, map);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_SetItemData,
                                bool (*)(XAbstractItemModel*, int, int,
                                         const XMap*))(self, row, col, map);
}

/** @brief clearItemData 虚槽的基类缺省实现（对标 Qt 6.8：clearItemData 是
 *         virtual，qabstractitemmodel.h:290，Qt 6.0 起；Qt 缺省实现**不
 *         做任何事并返回 false**，qabstractitemmodel.cpp:2058-2062）。
 *         本框架基类缺省**清空单元格文本并返回 true**（既有语义，本批
 *         只开「可覆写」能力、不改语义）。 */
static bool VXAbstractItemModel_clearItemData(XAbstractItemModel* self, int row,
                                              int col)
{
    XString* nullStr = NULL;
    if (!self) return false;
    /* GAP-05：连带清该格逐角色条目（值经登记析构释放；覆盖
       XAbstractItemView.c 拖放 clearItemData 清格调用，逐角色数据不残留）。 */
    xaim_roleCellsClearCell(self, row, col);
    /* 清单元格文本；经 SetData 虚槽写入 ⇒ 派生模型覆写 setData 后
       clearItemData 同步跟随（Qt 同款，既有口径不变）。 */
    return XAbstractItemModel_setData(self, row, col, nullStr);
}

/** @brief clearItemData 虚槽对外入口：按虚表槽分派（对标 virtual
 *         clearItemData，qabstractitemmodel.h:290）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_ClearItemData,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
bool XAbstractItemModel_clearItemData(XAbstractItemModel* self, int row,
                                      int col)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_ClearItemData, bool))
        return VXAbstractItemModel_clearItemData(self, row, col);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_ClearItemData,
                                bool (*)(XAbstractItemModel*, int, int))(
                                    self, row, col);
}

/** @brief mimeTypes 虚槽的基类缺省实现（对标 Qt 6.8：mimeTypes 是
 *         virtual，qabstractitemmodel.h:292；Qt 缺省实现返回单元素
 *         `application/x-qabstractitemmodeldatalist`，
 *         qabstractitemmodel.cpp:2116-2121）。 */
static XStringList* VXAbstractItemModel_mimeTypes(const XAbstractItemModel* self)
{
    XStringList* list;
    (void)self;
    /* 对标 Qt 缺省：单元素 application/x-qabstractitemmodeldatalist。 */
    list = XStringList_create();
    if (!list) return NULL;
    XStringList_push_back_utf8(list,
        "application/x-qabstractitemmodeldatalist");
    return list;
}

/** @brief mimeTypes 虚槽对外入口：按虚表槽分派（对标 virtual mimeTypes，
 *         qabstractitemmodel.h:292）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_MimeTypes,
 *         XStringList*(*)(const XAbstractItemModel*))。
 *  @note NULL 模型仍返回**单元素缺省列表**（与既有口径一致；self 形参
 *        文档明写「可为 NULL」⇒ 不打印参数错误）。 */
XStringList* XAbstractItemModel_mimeTypes(const XAbstractItemModel* self)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_mimeTypes(self);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_MimeTypes, bool))
        return VXAbstractItemModel_mimeTypes(self);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_MimeTypes,
                                XStringList* (*)(const XAbstractItemModel*))(
                                    self);
}

#if XMIMEDATA_ON   /* 与 .h 声明段同域裁剪（XMimeData 仅此开关下有类型定义） */

/** @brief mimeData 虚槽的基类缺省实现（对标 Qt 6.8：mimeData 是 virtual，
 *         qabstractitemmodel.h:293；Qt 缺省实现：索引列表为空或
 *         mimeTypes() 为空 ⇒ 返回 nullptr，否则按 mimeTypes() 的**首个**
 *         格式编码，qabstractitemmodel.cpp:2136-2153）。 */
static XMimeData* VXAbstractItemModel_mimeData(const XAbstractItemModel* self,
                                               const int* rows,
                                               const int* cols, int nRows)
{
    XStringList* types;
    const char* format;   /* 格式键 = mimeTypes().at(0)（Qt 同款，借用 types）。 */
    XByteArray* encoded;
    XMimeData* data;
    XDataStream streamOnStack;      /* 栈版：create_ex/delete 组合实测每轮泄漏
                                       72B（sizeof(XDataStream)）；栈版
                                       init/deinit 与框架其它用法一致且零泄漏。 */
    XDataStream* stream = &streamOnStack;
    int i;
    int n;
    if (!self || nRows <= 0) return NULL;
    types = XAbstractItemModel_mimeTypes(self);
    /* XStringList ≠ XVector（前者的 XVector 是内嵌成员）：_base 族宏直通
       XVector_*，第一参必须显式取内嵌向量（XImagePluginRegistry.c:897
       同款 (XVector*) 转换）——直传 XStringList* 是指针类型不匹配
       （2026-11-15 返工 ② 收口）。 */
    if (!types || XStringList_size_base((const XVector*)types) == 0) {
        if (types) XClassDelete(types);
        return NULL;
    }
    /* 〔2026-12-11 MODEL 复核〕Qt 缺省 mimeData 以 `types.at(0)` 作
       QMimeData 的格式键（qabstractitemmodel.cpp:2142），派生模型重载
       mimeTypes 后本入口同步跟随（旧实现写死字面量 ⇒ 派生格式收不到）。
       types 保持存活到下方 setData 之后：format 借用其内部 XString 的
       UTF-8 缓存。 */
    format = XString_toUtf8(
        (const XString*)XStringList_at_base((const XVector*)types, 0));
    /* 编码：逐索引写 (row, col, itemData)。itemData 本内存模型仅 Display/Edit，
       以 XMap<int,const XString*> 承载（与 XAbstractItemModel_itemData 同款），
       编码为 role/文本对（role < UserRole 且有效者）。 */
    encoded = XByteArray_create();
    if (!encoded) return NULL;
    XDataStream_init_array(stream, encoded);
    n = nRows;
    for (i = 0; i < n; ++i) {
        int r = rows ? rows[i] : -1;
        int c = cols ? cols[i] : -1;
        /* 负行/负列 = 「不可拖」占位（本仓库 XAbstractItemView.c:3159 就用
           (-1,-1) 表达该索引未启用拖放）。Qt 的 encodeData 由调用方只挑
           可拖索引，本库接口一次收全量数组 ⇒ 必须在编码侧剔除，否则流里
           会留下 (-1,-1) 垃圾三元组（并在对端 drop 时触发负下标）。 */
        if (r < 0 || c < 0) continue;
        XDataStream_writeInt32(stream, r);
        XDataStream_writeInt32(stream, c);
        {
            XMap* map = XAbstractItemModel_itemData(self, r, c);
            if (map) {
                XMap_iterator it = XMap_begin(map);
                int role;
                /* 项数（角色数 < UserRole=256，远小于 2^31，写 int 即可）。 */
                XDataStream_writeInt32(stream, (int)XMap_size_base(map));
                while (!XMap_iterator_isEnd(&it)) {
                    XPair* pair = XMap_iterator_data(&it);
                    const int* key =
                        pair ? (const int*)XPair_first(pair) : NULL;
                    const XString* const* val =
                        pair ? (const XString* const*)XPair_second(pair) : NULL;
                    role = key ? *key : -1;
                    XDataStream_writeInt32(stream, role);
                    XDataStream_writeString(stream,
                        val && *val ? *val : NULL);
                    XMap_iterator_add(map, &it);
                }
                XClassDelete(map);
            } else {
                XDataStream_writeInt32(stream, 0);
            }
        }
    }
    XClassDeinit((XClass*)stream);   /* 栈版流：只反初始化，不释放结构体。 */
    data = XMimeData_create();
    if (!data) { XClassDelete(encoded); XClassDelete(types); return NULL; }
    {
        /* 写进自定义字段（二进制透明通道）：格式键取 mimeTypes 首元素。 */
        const uint8_t* bytes =
            (const uint8_t*)XByteArray_data(encoded);
        int len = (int)XByteArray_size_base(encoded);
        XMimeData_setData_bytes(data, format, bytes, len);
    }
    XClassDelete(encoded);
    XClassDelete(types);
    return data;
}

/** @brief mimeData 虚槽对外入口：按虚表槽分派（对标 virtual mimeData，
 *         qabstractitemmodel.h:293）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_MimeData,
 *         XMimeData*(*)(const XAbstractItemModel*, const int*, const int*,
 *         int))。
 *  @note NULL 模型返回 NULL（与既有口径一致；self 形参文档明写「可为
 *        NULL」⇒ 不打印参数错误）。 */
XMimeData* XAbstractItemModel_mimeData(const XAbstractItemModel* self,
                                       const int* rows, const int* cols,
                                       int nRows)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_mimeData(self, rows, cols, nRows);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_MimeData, bool))
        return VXAbstractItemModel_mimeData(self, rows, cols, nRows);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_MimeData,
                                XMimeData* (*)(const XAbstractItemModel*,
                                               const int*, const int*,
                                               int))(self, rows, cols, nRows);
}

/** @brief canDropMimeData 虚槽**基类缺省**（原公开入口体原样搬入；对标 Qt
 *         qabstractitemmodel.cpp:2165-2182 的 action/mimeTypes 校验）。 */
static bool VXAbstractItemModel_canDropMimeData(const XAbstractItemModel* self,
                                                const XMimeData* data, int action,
                                                int row, int column,
                                                const XModelIndex* parent)
{
    XStringList* types;
    int i;
    int n;
    (void)row; (void)column; (void)parent;  /* 基类不做位置语义判定。 */
    if (!self || !data) return false;
    /* action 必须是 supportedDropActions 之一（对标 Qt 基类校验；
     * 2026-11-15 B6R 返工改走虚槽入口——派生模型重载后本校验同步生效）。 */
    if (!(action & XAbstractItemModel_supportedDropActions_base(self)))
        return false;
    types = XAbstractItemModel_mimeTypes(self);
    if (!types) return false;
    /* 同 mimeData：XStringList 第一参显式取内嵌 XVector（指针类型收口）。 */
    n = (int)XStringList_size_base((const XVector*)types);
    for (i = 0; i < n; ++i) {
        const XString* fmt =
            (const XString*)XStringList_at_base((const XVector*)types, i);
        const char* utf8 = fmt ? XString_toUtf8(fmt) : "";
        if (XMimeData_hasFormat(data, utf8)) { XClassDelete(types); return true; }
    }
    XClassDelete(types);
    return false;
}

/** @brief canDropMimeData 虚槽对外入口：按虚表槽分派（对标 virtual
 *         canDropMimeData，qabstractitemmodel.h:294）。派生模型槽内回落
 *         父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_CanDropMimeData,
 *         bool(*)(const XAbstractItemModel*, const XMimeData*, int, int, int,
 *         const XModelIndex*))。 */
bool XAbstractItemModel_canDropMimeData(const XAbstractItemModel* self,
                                        const XMimeData* data, int action,
                                        int row, int column,
                                        const XModelIndex* parent)
{
    if (!self || !XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_CanDropMimeData, bool))
        return VXAbstractItemModel_canDropMimeData(self, data, action, row,
                                                   column, parent);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_CanDropMimeData,
        bool (*)(const XAbstractItemModel*, const XMimeData*, int, int, int,
                 const XModelIndex*))(self, data, action, row, column, parent);
}

/** @brief dropMimeData 虚槽的基类缺省实现（对标 Qt 6.8：dropMimeData 是
 *         virtual，qabstractitemmodel.h:296；QListWidget 的同名覆写点
 *         qlistwidget.h:251 走的正是本槽。Qt 缺省实现只受理 Copy/Move
 *         动作并按 decodeData 回写，qabstractitemmodel.cpp:2213-2249）。
 */
static bool VXAbstractItemModel_dropMimeData(XAbstractItemModel* self,
                                             const XMimeData* data, int action,
                                             int row, int column,
                                             const XModelIndex* parent)
{
    int i;
    int top = INT_MAX;
    int left = INT_MAX;
    int bottom = 0;
    int right = 0;
    int n;
    int rows[256];
    int cols[256];
    XMap* datas[256];
    int dragRowCount;
    int dragColumnCount;
    int* rowsToInsert;
    XByteArray* blob;
    XByteArray* ro;
    int blobLen;
    XDataStream streamOnStack;      /* 栈版理由同 mimeData（create_ex/delete 每轮
                                       泄漏 sizeof(XDataStream)）。 */
    XDataStream* stream = &streamOnStack;
    XStringList* types;
    const char* format;
    unsigned char* isWrittenTo;   /* Qt decodeData 去重位图。 */
    int colCount;
    (void)parent;
    if (!self || !data) return false;
    /* 仅受理 Copy/Move（与 Qt 同）；action 不支持 ⇒ false。 */
    if (!(action == XPlatformDragAction_Copy ||
          action == XPlatformDragAction_Move))
        return false;
    /* 落点归一（对齐 Qt qabstractitemmodel.cpp:2226-2231）：row 超出父级
       行数 ⇒ 夹到行数；row == -1 ⇒ 行数；column == -1 ⇒ 0。这一段必须在
       解码前做，否则 row=-1 会一路传到 insertRows 的负数下标。 */
    {
        int parentRows = XAbstractItemModel_rowCountAt(self, parent);
        if (row > parentRows) row = parentRows;
        if (row == -1) row = parentRows;
        if (column == -1) column = 0;
    }
    /* 〔2026-12-11 MODEL 复核〕格式键取 mimeTypes().at(0)（Qt
       qabstractitemmodel.cpp:2220-2223），派生模型重载 mimeTypes 后本入口
       同步跟随（旧写死字面量的做法收不到自定义格式）。 */
    types = XAbstractItemModel_mimeTypes(self);
    if (!types || XStringList_size_base((const XVector*)types) == 0) {
        if (types) XClassDelete(types);
        return false;
    }
    format = XString_toUtf8(
        (const XString*)XStringList_at_base((const XVector*)types, 0));
    blob = XMimeData_data_bytes(data, format);
    XClassDelete(types);
    if (!blob) return false;
    blobLen = (int)XByteArray_size_base(blob);
    /* 只读流借用**存活到解码结束**的数组：ro 必须在 XClassDelete(stream)
       之后才释放（init_arrayReadOnly 只记借用指针，XDataStream.c:82）。 */
    ro = XByteArray_create_with_data(
        (const char*)XByteArray_data(blob), (size_t)blobLen);
    if (!ro) { XClassDelete(blob); return false; }
    XDataStream_init_arrayReadOnly(stream, ro);
    n = 0;
    while (!XDataStream_atEnd(stream)) {
        int r = 0, c = 0, count = 0;
        if (!XDataStream_readInt32(stream, &r)) break;
        if (!XDataStream_readInt32(stream, &c)) break;
        if (!XDataStream_readInt32(stream, &count)) break;
        /* 负行/负列是「不可拖」占位（本仓库 XAbstractItemView.c:3159 就
           这么写），不进范围统计也不参与落点计算，直接丢弃该条。 */
        if (r < 0 || c < 0 || count < 0) {
            int skip;
            for (skip = 0; skip < count; ++skip) {
                int skipRole = 0;
                XString* junk;
                if (!XDataStream_readInt32(stream, &skipRole)) break;
                junk = XDataStream_readString(stream);
                if (junk) XClassDelete(junk);  /* readString 返回所有权。 */
            }
            continue;
        }
        if (n >= 256) break;
        rows[n] = r; cols[n] = c;
        datas[n] = XMap_create(sizeof(int), sizeof(const XString*),
                                Xint_compare);
        {
            int k;
            for (k = 0; k < count && k < XItemDataRole_UserRole; ++k) {
                int role = 0;
                XString* s = NULL;
                if (!XDataStream_readInt32(stream, &role)) break;
                s = XDataStream_readString(stream);
                /* 头文件明写 readString 归调用方；入表后必须随 map 一起
                   释放（见下方 datas[i] 回收段），否则每轮固定泄漏。 */
                if (s && datas[n]) XMap_insert_base(datas[n], &role, &s);
                else if (s) XClassDelete(s);
            }
        }
        if (r < top) top = r;
        if (c < left) left = c;
        if (r > bottom) bottom = r;
        if (c > right) right = c;
        ++n;
    }
    XClassDeinit((XClass*)stream);   /* 栈版流；必须先于 ro：只读流借用其缓冲。 */
    XClassDelete(ro);
    XClassDelete(blob);
    if (n <= 0) return false;
    /* 行号重排（逐条对齐 Qt qabstractitemmodel.cpp:2790-2804）：dragColumnCount
       是跨度列数；rowsToInsert 是「首次出现的行 → 连续序号」，不是出现次数。 */
    dragColumnCount = right - left + 1;
    rowsToInsert = (int*)XCalloc_System((size_t)(bottom + 1), sizeof(int));
    if (!rowsToInsert) {
        for (i = 0; i < n; ++i) if (datas[i]) XClassDelete(datas[i]);
        return false;
    }
    dragRowCount = 0;
    for (i = 0; i < n; ++i) rowsToInsert[rows[i]] = 1;
    for (i = 0; i < bottom + 1; ++i) {
        if (rowsToInsert[i] == 1) {
            rowsToInsert[i] = dragRowCount;
            ++dragRowCount;
        }
    }
    for (i = 0; i < n; ++i) rows[i] = top + rowsToInsert[rows[i]];
    XFree_System(rowsToInsert);
    colCount = XAbstractItemModel_columnCount(self);
    if (colCount == 0) {
        XAbstractItemModel_insertColumns(self, 0, dragColumnCount);
        colCount = XAbstractItemModel_columnCount(self);
    }
    /* 〔2026-12-11 MODEL 复核〕Qt decodeData 不把 insertRows 的返回值
       当成败判据（qabstractitemmodel.cpp:2813 直接调用、末行 return true）
       ⇒ 按 Qt 口径收口，不再因插入失败提前返回 false。 */
    XAbstractItemModel_insertRows(self, row, dragRowCount);
    if (row < 0) row = 0;
    if (column < 0) column = 0;
    /* Qt decodeData 的去重位图（qabstractitemmodel.cpp:2806/2830-2846）：
       同一目标格只写第一份数据；越列时补插一行再写。容量按最多再插
       n 行预留 (2n+1)*dragColumnCount 字节，中途无需 realloc。 */
    isWrittenTo = (unsigned char*)XCalloc_System(
        (size_t)(2 * n + 1) * (size_t)dragColumnCount, 1);
    if (!isWrittenTo) {
        for (i = 0; i < n; ++i) if (datas[i]) XClassDelete(datas[i]);
        return false;
    }
    /* 写回数据：Qt decodeData 对每条有效索引调用 setItemData（**全部
       role**，qabstractitemmodel.cpp:2853-2855）。本库经
       XAbstractItemModel_setItemData 落盘 ⇒ Display/Edit 与 ≥UserRole
       的自定义角色一并写入（旧实现只写 Display/Edit ⇒ 角色丢失）。 */
    for (i = 0; i < n; ++i) {
        int relativeRow = rows[i] - top;
        int relativeColumn = cols[i] - left;
        int dr = relativeRow + row;
        int dc = relativeColumn + column;
        int flat = relativeRow * dragColumnCount + relativeColumn;
        if (dc >= colCount || isWrittenTo[flat]) {
            int lo = column < 0 ? 0 : column;
            int hi = colCount - 1;
            dc = dc < lo ? lo : (dc > hi ? hi : dc);
            dr = row + dragRowCount;
            XAbstractItemModel_insertRows(self, row + dragRowCount, 1);
            flat = dragRowCount * dragColumnCount + relativeColumn;
            ++dragRowCount;
        }
        if (!isWrittenTo[flat] && datas[i] &&
            dr >= 0 && dr < XAbstractItemModel_rowCount(self) &&
            dc >= 0 && dc < XAbstractItemModel_columnCount(self)) {
            XAbstractItemModel_setItemData(self, dr, dc, datas[i]);
            isWrittenTo[flat] = 1;
        }
        /* 释放 map 内 XString*（XDataStream_readString 的所有权在本侧）。
           **必须无条件执行**：落在上面 if 之外——否则越界索引那一轮的
           字符串随 map 壳一起丢掉 ⇒ 每轮固定泄漏（实测 1KB/轮线性）。 */
        if (datas[i]) {
            XMap_iterator vit = XMap_begin(datas[i]);
            while (!XMap_iterator_isEnd(&vit)) {
                XPair* pair = XMap_iterator_data(&vit);
                XString** vp = pair ? (XString**)XPair_second(pair) : NULL;
                if (vp && *vp) { XClassDelete(*vp); *vp = NULL; }
                XMap_iterator_add(datas[i], &vit);
            }
            XClassDelete(datas[i]);
        }
    }
    XFree_System(isWrittenTo);
    return true;
}

/** @brief dropMimeData 虚槽对外入口：按虚表槽分派（对标 virtual
 *         dropMimeData，qabstractitemmodel.h:296）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_DropMimeData, bool(*)(XAbstractItemModel*,
 *         const XMimeData*, int, int, int, const XModelIndex*))。 */
bool XAbstractItemModel_dropMimeData(XAbstractItemModel* self,
                                     const XMimeData* data, int action,
                                     int row, int column,
                                     const XModelIndex* parent)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_DropMimeData, bool))
        return VXAbstractItemModel_dropMimeData(self, data, action, row,
                                                column, parent);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_DropMimeData,
                                bool (*)(XAbstractItemModel*, const XMimeData*,
                                         int, int, int,
                                         const XModelIndex*))(
                                    self, data, action, row, column, parent);
}

/** @brief supportedDropActions 虚槽对外唯一入口（同 flags_base 契约，
 *         2026-11-15 B6R 返工）：_base 只做空/虚表守卫 + 一次查槽分派，
 *         缺省业务在本类 class_init 挂表的 static
 *         VXAbstractItemModel_supportedDropActions；派生模型槽内回落
 *         父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_SupportedDropActions, int(*)(const
 *         XAbstractItemModel*))。 */
int XAbstractItemModel_supportedDropActions_base(const XAbstractItemModel* self)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return XPlatformDragAction_Copy;
    return XClassGetVirtualFunc(self, EXAbstractItemModel_SupportedDropActions,
                                int (*)(const XAbstractItemModel*))(
        self);
}

/** @brief supportedDragActions 虚槽对外唯一入口（分派契约同上）。 */
int XAbstractItemModel_supportedDragActions_base(const XAbstractItemModel* self)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return XPlatformDragAction_Copy;
    return XClassGetVirtualFunc(self, EXAbstractItemModel_SupportedDragActions,
                                int (*)(const XAbstractItemModel*))(
        self);
}

/** @brief supportedDropActions 虚槽基类缺省实现（对标
 *         qabstractitemmodel.cpp:2251-2257：基类恒 CopyAction）。 */
static int VXAbstractItemModel_supportedDropActions(
    const XAbstractItemModel* self)
{
    (void)self;
    return XPlatformDragAction_Copy;  /* 对标 Qt 基类缺省 CopyAction。 */
}

/** @brief supportedDragActions 虚槽基类缺省实现（对标
 *         qabstractitemmodel.cpp:2267-2269：缺省 = supportedDropActions）。 */
static int VXAbstractItemModel_supportedDragActions(
    const XAbstractItemModel* self)
{
    return XAbstractItemModel_supportedDropActions_base(self);
}

#endif /* XMIMEDATA_ON */

/** @brief roleNames 虚槽的基类缺省实现（对标 Qt 6.8：roleNames 是
 *         virtual，qabstractitemmodel.h:330；Qt 缺省实现返回 Qt 的 6 个
 *         默认角色名，qabstractitemmodel.cpp:2655-2657 → defaultRoleNames:
 *         738-752）。 */
static XMap* VXAbstractItemModel_roleNames(const XAbstractItemModel* self)
{
    XMap* map;
    /* 逐项对齐 Qt 6.8 qabstractitemmodel.cpp:741-750 的 qDefaultRoleNames：
       恰 6 项，且**含 decoration**（本实现早期漏了它又多出 6 项，属超出
       缺省集合的臆造）。顺序无关（QHash），值必须逐字同。 */
    static const struct { int role; const char* name; } rn[] = {
        { XItemDataRole_DisplayRole,    "display"    },
        { XItemDataRole_DecorationRole, "decoration" },
        { XItemDataRole_EditRole,       "edit"       },
        { XItemDataRole_ToolTipRole,    "toolTip"    },
        { XItemDataRole_StatusTipRole,  "statusTip"  },
        { XItemDataRole_WhatsThisRole,  "whatsThis"  },
    };
    size_t k;
    (void)self;
    map = XMap_create(sizeof(int), sizeof(const char*), Xint_compare);
    if (!map) return NULL;
    for (k = 0; k < sizeof(rn) / sizeof(rn[0]); ++k)
        XMap_insert_base(map, &rn[k].role, &rn[k].name);
    return map;
}

/** @brief roleNames 虚槽对外入口：按虚表槽分派（对标 virtual roleNames，
 *         qabstractitemmodel.h:330）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_RoleNames,
 *         XMap*(*)(const XAbstractItemModel*))。
 *  @note NULL 模型仍返回**缺省 6 项**角色名表（与既有口径一致；self
 *        形参文档明写「可为 NULL」⇒ 不打印参数错误）。 */
XMap* XAbstractItemModel_roleNames(const XAbstractItemModel* self)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_roleNames(self);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_RoleNames, bool))
        return VXAbstractItemModel_roleNames(self);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_RoleNames,
                                XMap* (*)(const XAbstractItemModel*))(self);
}

/* ==================== 表头 ==================== */

/** @brief 表头 Display 未设时的 section+1 文本（Qt 基类缺省口径，
 *         qabstractitemmodel.cpp:2697-2703 `if (role == Qt::DisplayRole)
 *         return section + 1; return QVariant();`）。
 *  @details 借用语义：进程内单例缓存，下一次调用失效（与 data_2/headerData_2
 *           的内部转换缓存同款口径）；GUI 单线程使用。先建新后删旧，
 *           分配失败时旧指针仍有效（不留悬空）。 */
static const XString* xaim_headerDisplayFallback(int section)
{
    static XString* cache = NULL;
    XString* s = XString_number_int(section + 1, 10);
    if (!s) return NULL;
    if (cache) XClassDelete(cache);
    cache = s;
    return cache;
}

/** @brief HeaderData 虚槽**基类缺省**（对标 Qt virtual headerData；
 *         默认体在「Display 且已登记但图头未设」时给出 section+1 文本，
 *         非 Display role 返回 NULL=无效——Qt 同款 role 门）。
 *  @note orientation 以 int 编码：0=水平列头、1=垂直行头。越界 section
 *        （xaim_headerSlot 返回 NULL）保持 NULL（既有 fail-closed 口径）。 */
static const XString* VXAbstractItemModel_headerData(
    const XAbstractItemModel* self, int section, int orientation, int role)
{
    XString** slot;
    if (role != XItemDataRole_DisplayRole) return NULL;
    slot = xaim_headerSlot(self, section, orientation);
    if (slot && *slot) return *slot;
    if (!slot) return NULL;
    return xaim_headerDisplayFallback(section);
}

/** @brief HeaderData 虚槽对外入口（含 role）：按虚表槽分派。派生模型槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_HeaderData,
 *         const XString*(*)(const XAbstractItemModel*, int, int, int))。 */
const XString* XAbstractItemModel_headerDataRole(const XAbstractItemModel* self,
                                                 int section, int orientation,
                                                 int role)
{
    if (!self || !XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_HeaderData, bool))
        return VXAbstractItemModel_headerData(self, section, orientation, role);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_HeaderData,
        const XString* (*)(const XAbstractItemModel*, int, int, int))(
            self, section, orientation, role);
}

const XString* XAbstractItemModel_headerData(const XAbstractItemModel* self,
                                             int section, int orientation)
{
    /* 对标 Qt `headerData(section, orientation)` 缺省 role=DisplayRole。 */
    return XAbstractItemModel_headerDataRole(self, section, orientation,
                                             XItemDataRole_DisplayRole);
}

const char* XAbstractItemModel_headerData_2(const XAbstractItemModel* self,
                                            int section, int orientation)
{
    const XString* s;
    s = XAbstractItemModel_headerData(self, section, orientation);
    return s ? XString_toUtf8(s) : "";
}

bool XAbstractItemModel_setHeaderData(XAbstractItemModel* self, int section,
                                      int orientation, const XString* value)
{
    XString** slot;
    XString* repl;
    if (!self) return false;
    slot = xaim_headerSlot(self, section, orientation);
    if (!slot) return false;
    repl = value ? XString_create_copy(value) : NULL;
    if (value && !repl) return false;
    if (*slot) XClassDelete(*slot);
    *slot = repl;
    /* 对标 Qt：表头数据落库成功即发射 headerDataChanged（首末段同为
       本段，单段口径），驱动表头视图重绘（XHeaderView 经 setModel
       接线接收）。 */
    xaim_emitHeaderDataChanged(self, orientation, section, section);
    return true;
}

bool XAbstractItemModel_setHeaderData_2(XAbstractItemModel* self, int section,
                                        int orientation, const char* value)
{
    XString* tmp = NULL;
    bool ok;
    if (value) {
        tmp = XString_create_utf8(value);
        if (!tmp) return false;
    }
    ok = XAbstractItemModel_setHeaderData(self, section, orientation, tmp);
    if (tmp) XClassDelete(tmp);
    return ok;
}

/* ==================== 结构操作 ==================== */

/** @brief hasChildren 虚槽的基类缺省实现（对标 Qt 6.8：hasChildren 是
 *         virtual，qabstractitemmodel.h:278；Qt 缺省实现是
 *         `(rowCount(parent) > 0) && (columnCount(parent) > 0)`，
 *         qabstractitemmodel.cpp:1983-1986——Qt 经由**虚函数**
 *         rowCount/columnCount 求值；本框架基类缺省同口径（经本类的
 *         RowCount/ColumnCount **虚槽**求值 ⇒ 派生模型覆写行/列数后
 *         hasChildren 同步跟随）。基类 RowCount/ColumnCount 缺省即
 *         m_rows/m_cols ⇒ 与既有实现逐条等价。 */
static bool VXAbstractItemModel_hasChildren(const XAbstractItemModel* self)
{
    /* 扁平模型收敛：hasChildren(root) ⇔ 行数、列数均大于 0（对标 Qt
       hasChildren 缺省按 rowCount/columnCount 判定的扁平退化）。 */
    return XAbstractItemModel_rowCount(self) > 0 &&
           XAbstractItemModel_columnCount(self) > 0;
}

/** @brief hasChildren 虚槽对外入口：按虚表槽分派（对标 virtual
 *         hasChildren，qabstractitemmodel.h:278）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_HasChildren,
 *         bool(*)(const XAbstractItemModel*))。
 *  @note NULL 模型返回 false（与既有口径一致；self 形参文档明写「可为
 *        NULL」⇒ 不打印参数错误）。 */
bool XAbstractItemModel_hasChildren(const XAbstractItemModel* self)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_hasChildren(self);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_HasChildren, bool))
        return VXAbstractItemModel_hasChildren(self);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_HasChildren,
                                bool (*)(const XAbstractItemModel*))(self);
}

/** @brief flags 虚槽对外唯一入口：直接按虚表槽分派（用户 2026-11-14
 *         定案）。_base 只做空/虚表守卫 + 一次 XClassGetVirtualFunc 查槽
 *         分派，不承载业务；原「基类缺省实现」语义移入本文件 static
 *         VXAbstractItemModel_flags（XVTABLE_OVERLOAD_DEFAULT 挂表），
 *         派生模型槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_Flags, ...)。 */
int XAbstractItemModel_flags_base(const XAbstractItemModel* self, int row,
                                  int col)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return XItemFlag_NoItemFlags;
    return XClassGetVirtualFunc(self, EXAbstractItemModel_Flags,
                                int (*)(const XAbstractItemModel*, int,
                                        int))(self, row, col);
}

/** @brief flags 虚槽基类缺省实现（无效索引 NoItemFlags；有效索引
 *         Selectable|Enabled；缺省不含 DropEnabled——拖放基础设施未建，
 *         见头文件注）。 */
static int VXAbstractItemModel_flags(const XAbstractItemModel* self, int row,
                                     int col)
{
    if (!xaim_cellSlot(self, row, col)) return XItemFlag_NoItemFlags;
    return XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled;
}

bool XAbstractItemModel_hasChildrenAt(const XAbstractItemModel* self,
                                      int row, int col)
{
    /* 对齐 Qt hasChildren(index) 缺省实现：parent 无效 ⇒ rowCount(root)；
       有效 ⇒ rowCount(parent) > 0。本库平铺模型任何索引下无子行 ⇒ false。 */
    if (!XAbstractItemModel_hasIndex(self, row, col))
        return XAbstractItemModel_hasChildren(self);
    return false;
}

/** @brief insertRows 虚槽的基类缺省实现（对标 Qt 6.8：insertRows 是
 *         virtual，qabstractitemmodel.h:301；Qt 缺省实现**不做任何事并
 *         返回 false**，qabstractitemmodel.cpp:2299-2302——本框架基类
 *         缺省**真的插入行**（既有语义，本批只开「可覆写」能力、不改
 *         语义）。 */
static bool VXAbstractItemModel_insertRows(XAbstractItemModel* self, int row,
                                           int count)
{
    int64_t at;
    XString** blanks = NULL;
    XString** headBlanks = NULL;
    if (!self || row < 0 || row > self->m_rows || count <= 0) return false;
    /* 单元格：在 row*cols 处插入 count*cols 个空槽（元素回调保证复制
       语义安全；空槽以 NULL 填充）。0 列模型无单元格可插——行数照常
       增长（Qt 的 rowCount/columnCount 相互独立，0 列模型仍可有行）。 */
    at = (int64_t)row * self->m_cols;
    /* 预分配全部可能失败的缓冲区：aboutTo 之后只做不可逆的数据搬移，
       消除「信号已发却因 OOM 半途失败」的窗口（Qt beginInsertRows 的
       义务由实现者保证 begin/end 成对，预分配是同款口径）。 */
    if (self->m_cols > 0) {
        blanks = (XString**)XCalloc_System(
            (size_t)count * (size_t)self->m_cols, sizeof(XString*));
        if (!blanks) return false;
    }
    headBlanks = (XString**)XCalloc_System((size_t)count, sizeof(XString*));
    if (!headBlanks) {
        if (blanks) XFree_System(blanks);
        return false;
    }
    /* 〔2026-12-11 MODEL 复核·finding rowsAboutToBeInserted〕Qt
       beginInsertRows（qabstractitemmodel.cpp:2889-2897）先 emit
       rowsAboutToBeInserted，模型随后才改底层数据；本入口旧实现先插
       cells/headers/roles 再发 aboutTo ⇒ 处理器读到已平移的格子。现把
       aboutTo 移到**任何数据变更之前**，处理器可见插入前的旧值与旧行数
       （m_rows 尚未 ++）。 */
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_rowsAboutToBeInserted_signal, row,
        row + count - 1);
    if (self->m_cols > 0 &&
        !XVector_insert_1_base(&self->m_cells, at, blanks,
                               (size_t)count * (size_t)self->m_cols)) {
        /* 极端 OOM（容量增长失败）：数据未改、m_rows 未增、无 rowsInserted。
           aboutTo 已发无法撤回，属框架级 begin/end 义务的实现者边界。 */
        XFree_System(blanks);
        XFree_System(headBlanks);
        return false;
    }
    if (blanks) XFree_System(blanks);
    /* 行头：在 row 处插入 count 个空槽，**与旧行数无关**——此前门限
       `m_rows > 0` 使空模型插行后行头表长度为 0，headerData(row,1)
       永远越界（行头长度恒等于行数的不变式被破坏）。 */
    if (!XVector_insert_1_base(&self->m_vHeader, row, headBlanks,
                               (size_t)count)) {
        if (self->m_cols > 0)
            XVector_remove_base(&self->m_cells, at,
                                (int64_t)count * self->m_cols);
        XFree_System(headBlanks);
        return false;
    }
    XFree_System(headBlanks);
    /* GAP-05：逐角色条目平移，与 m_cells 插空同窗口（aboutTo 之后、
       rowsInserted 之前 ⇒ 信号处理器可见一致态）。 */
    {
        XAimRemapShift ctx;
        ctx.at = row;
        ctx.count = count;
        xaim_roleCellsRemap(self, xaim_remapShiftRows, &ctx);
    }
    self->m_rows += count;
    xaim_emitRows(self, (size_t)XAbstractItemModel_rowsInserted_signal, row,
                  row + count - 1);
    return true;
}

/** @brief insertRows 虚槽对外入口：按虚表槽分派（对标 virtual
 *         insertRows，qabstractitemmodel.h:301）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_InsertRows,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
bool XAbstractItemModel_insertRows(XAbstractItemModel* self, int row,
                                   int count)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_InsertRows, bool))
        return VXAbstractItemModel_insertRows(self, row, count);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_InsertRows,
                                bool (*)(XAbstractItemModel*, int, int))(
                                    self, row, count);
}

/** @brief removeRows 虚槽的基类缺省实现（对标 Qt 6.8：removeRows 是
 *         virtual，qabstractitemmodel.h:303；Qt 缺省实现**不做任何事并
 *         返回 false**，qabstractitemmodel.cpp:2349-2352——本框架基类
 *         缺省**真的移除行**（既有语义，本批不改）。 */
static bool VXAbstractItemModel_removeRows(XAbstractItemModel* self, int row,
                                           int count)
{
    int64_t at;
    if (!self || row < 0 || row >= self->m_rows || count <= 0) return false;
    /* 〔2026-12-11 MODEL 复核·finding removeRows〕越界 count 直接 false、
       一行不删、不发信号（旧实现夹取后返回 true ⇒ 谎报成功删了不存在的
       行；Qt 语义为整次操作失败）。 */
    if (count > self->m_rows - row) return false;
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_rowsAboutToBeRemoved_signal, row,
        row + count - 1);
    at = (int64_t)row * self->m_cols;
    /* 元素回调对被裁剪格逐个释放（XString*），无泄漏。 */
    if (self->m_cols > 0)
        XVector_remove_base(&self->m_cells, at,
                            (int64_t)count * self->m_cols);
    XVector_remove_base(&self->m_vHeader, row, count);
    self->m_rows -= count;
    /* GAP-05：区间 [row,row+count) 的逐角色条目剪除（值经登记析构释放）、
       其后条目平移 -count——与 m_cells 平移+释放同窗口（rowsRemoved 发射
       前 ⇒ 信号处理器可见一致态，评审「平移窗口」收口）。 */
    {
        XAimRemapErase ctx;
        ctx.at = row;
        ctx.count = count;
        xaim_roleCellsRemap(self, xaim_remapEraseRows, &ctx);
    }
    xaim_emitRows(self, (size_t)XAbstractItemModel_rowsRemoved_signal, row,
                  row + count - 1);
    return true;
}

/** @brief removeRows 虚槽对外入口：按虚表槽分派（对标 virtual removeRows，
 *         qabstractitemmodel.h:303）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_RemoveRows,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
bool XAbstractItemModel_removeRows(XAbstractItemModel* self, int row,
                                   int count)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_RemoveRows, bool))
        return VXAbstractItemModel_removeRows(self, row, count);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_RemoveRows,
                                bool (*)(XAbstractItemModel*, int, int))(
                                    self, row, count);
}

/** @brief insertColumns 虚槽的基类缺省实现（对标 Qt 6.8：insertColumns 是
 *         virtual，qabstractitemmodel.h:302；Qt 缺省实现**不做任何事并
 *         返回 false**，qabstractitemmodel.cpp:2328-2331——本框架基类
 *         缺省**真的插入列**（既有语义，本批不改）。 */
static bool VXAbstractItemModel_insertColumns(XAbstractItemModel* self,
                                              int column, int count)
{
    int r;
    int rr;
    int newCols;
    XString** headBlanks;
    XString** rowBlanks;
    XString** bulkBlanks = NULL;
    if (!self || column < 0 || column > self->m_cols || count <= 0)
        return false;
    newCols = self->m_cols + count;
    /* 〔2026-12-11 MODEL 复核·finding insertColumns〕预分配全部缓冲区
       （aboutTo 之后不再有可失败的分配），并在**任何数据变更之前**发
       columnsAboutToBeInserted（Qt beginInsertColumns 契约）。 */
    headBlanks = (XString**)XCalloc_System((size_t)count, sizeof(XString*));
    rowBlanks = (XString**)XCalloc_System((size_t)count, sizeof(XString*));
    if (!headBlanks || !rowBlanks) {
        if (headBlanks) XFree_System(headBlanks);
        if (rowBlanks) XFree_System(rowBlanks);
        return false;
    }
    if (self->m_cols == 0 && self->m_rows > 0) {
        bulkBlanks = (XString**)XCalloc_System(
            (size_t)self->m_rows * (size_t)count, sizeof(XString*));
        if (!bulkBlanks) {
            XFree_System(headBlanks);
            XFree_System(rowBlanks);
            return false;
        }
    }
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_columnsAboutToBeInserted_signal,
        column, column + count - 1);
    if (self->m_cols == 0) {
        /* 0 列模型一次性扩到 rows*count 个空槽——逐行往长度 0 的向量
           按下标插会失败/错位（旧实现正是此处只对第 0 行插对）。 */
        if (self->m_rows > 0 &&
            !XVector_insert_1_base(&self->m_cells, 0, bulkBlanks,
                                   (size_t)self->m_rows * (size_t)count)) {
            XFree_System(bulkBlanks);
            XFree_System(headBlanks);
            XFree_System(rowBlanks);
            return false;
        }
    } else {
        /* 行主序：按**新行距 newCols** 升序逐行插入 count 个空槽。已处理
           行都在当前行之前、其偏移已计入新行距 ⇒ r*newCols+column 正是
           当前布局下第 r 行的插入位。旧实现用 r*(m_cols+1) 且 m_cols 逐
           轮自增 ⇒ 同一行位被重复加一，r>0 全部错位；且忽略
           XVector_insert_2 返回值。失败则逆序回滚已处理行。 */
        for (r = 0; r < self->m_rows; ++r) {
            if (!XVector_insert_1_base(&self->m_cells,
                                       (int64_t)r * newCols + column,
                                       rowBlanks, (size_t)count)) {
                for (rr = r - 1; rr >= 0; --rr)
                    XVector_remove_base(&self->m_cells,
                                        (int64_t)rr * newCols + column,
                                        (int64_t)count);
                XFree_System(headBlanks);
                XFree_System(rowBlanks);
                return false;
            }
        }
    }
    if (bulkBlanks) XFree_System(bulkBlanks);
    XFree_System(rowBlanks);
    /* 列头：在 column 处插入 count 个空槽。 */
    if (!XVector_insert_1_base(&self->m_hHeader, column, headBlanks,
                               (size_t)count)) {
        /* 回滚单元格插入，保持列头长度==列数的不变式。 */
        if (self->m_cols == 0) {
            if (self->m_rows > 0)
                XVector_remove_base(&self->m_cells, 0,
                                    (int64_t)self->m_rows * count);
        } else {
            for (rr = self->m_rows - 1; rr >= 0; --rr)
                XVector_remove_base(&self->m_cells,
                                    (int64_t)rr * newCols + column,
                                    (int64_t)count);
        }
        XFree_System(headBlanks);
        return false;
    }
    XFree_System(headBlanks);
    self->m_cols = newCols;
    /* GAP-05：列平移（≥column 的坐标 +count），与单元格列位搬移同窗口。 */
    {
        XAimRemapShift ctx;
        ctx.at = column;
        ctx.count = count;
        xaim_roleCellsRemap(self, xaim_remapShiftCols, &ctx);
    }
    xaim_emitRows(self, (size_t)XAbstractItemModel_columnsInserted_signal,
                  column, column + count - 1);
    return true;
}

/** @brief insertColumns 虚槽对外入口：按虚表槽分派（对标 virtual
 *         insertColumns，qabstractitemmodel.h:302）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_InsertColumns,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
bool XAbstractItemModel_insertColumns(XAbstractItemModel* self, int column,
                                      int count)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_InsertColumns, bool))
        return VXAbstractItemModel_insertColumns(self, column, count);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_InsertColumns,
                                bool (*)(XAbstractItemModel*, int, int))(
                                    self, column, count);
}

/** @brief removeColumns 虚槽的基类缺省实现（对标 Qt 6.8：removeColumns 是
 *         virtual，qabstractitemmodel.h:304；Qt 缺省实现**不做任何事并
 *         返回 false**，qabstractitemmodel.cpp:2370-2373——本框架基类
 *         缺省**真的移除列**（既有语义，本批不改）。 */
static bool VXAbstractItemModel_removeColumns(XAbstractItemModel* self,
                                              int column, int count)
{
    int k;
    if (!self || column < 0 || column >= self->m_cols || count <= 0)
        return false;
    /* 〔2026-12-11 MODEL 复核·finding removeColumns〕越界 count 直接
       false、一列不删、不发信号（旧实现夹取后返回 true）。 */
    if (count > self->m_cols - column) return false;
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_columnsAboutToBeRemoved_signal,
        column, column + count - 1);
    for (k = 0; k < count; ++k) {
        int r;
        for (r = self->m_rows - 1; r >= 0; --r) {
            /* 元素回调对被移除格逐个释放。删除位用**旧行距** r*m_cols
               （本轮尚未 --m_cols）；降序遍历保证已处理的后续行不影响
               前面行的偏移。旧实现用新行距 (m_cols-1) ⇒ r>0 删错列。
               column+count<=旧列数 ⇒ 位置恒合法；XVector_remove_base
               返回 void（越界自身即无操作），与 removeRows 同款直接调用。 */
            XVector_remove_base(&self->m_cells,
                                (int64_t)r * self->m_cols + column, 1);
        }
        --self->m_cols;
    }
    XVector_remove_base(&self->m_hHeader, column, (int64_t)count);
    /* GAP-05：区间 [column,column+count) 的逐角色条目剪除、其后平移
       -count——与单元格列移除同窗口（columnsRemoved 发射前）。 */
    {
        XAimRemapErase ctx;
        ctx.at = column;
        ctx.count = count;
        xaim_roleCellsRemap(self, xaim_remapEraseCols, &ctx);
    }
    xaim_emitRows(self, (size_t)XAbstractItemModel_columnsRemoved_signal,
                  column, column + count - 1);
    return true;
}

/** @brief removeColumns 虚槽对外入口：按虚表槽分派（对标 virtual
 *         removeColumns，qabstractitemmodel.h:304）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_RemoveColumns,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
bool XAbstractItemModel_removeColumns(XAbstractItemModel* self, int column,
                                      int count)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_RemoveColumns, bool))
        return VXAbstractItemModel_removeColumns(self, column, count);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_RemoveColumns,
                                bool (*)(XAbstractItemModel*, int, int))(
                                    self, column, count);
}

/* ==================== 单行/单列便捷形态（对标 Qt insertRow/removeRow 等） ==================== */

bool XAbstractItemModel_insertRow(XAbstractItemModel* self, int row)
{ return XAbstractItemModel_insertRows(self, row, 1); }

bool XAbstractItemModel_removeRow(XAbstractItemModel* self, int row)
{ return XAbstractItemModel_removeRows(self, row, 1); }

bool XAbstractItemModel_insertColumn(XAbstractItemModel* self, int column)
{ return XAbstractItemModel_insertColumns(self, column, 1); }

bool XAbstractItemModel_removeColumn(XAbstractItemModel* self, int column)
{ return XAbstractItemModel_removeColumns(self, column, 1); }

/* ---- 单行/单列移动形态（对标 moveRow/moveColumn：Qt 自身就是
 *      moveRows/moveColumns 的单元素转发，qabstractitemmodel.h:329/331） ---- */

bool XAbstractItemModel_moveRow(XAbstractItemModel* self, int sourceRow,
                                int destinationChild)
{ return XAbstractItemModel_moveRows(self, sourceRow, 1, destinationChild); }

bool XAbstractItemModel_moveColumn(XAbstractItemModel* self,
                                   int sourceColumn, int destinationChild)
{ return XAbstractItemModel_moveColumns(self, sourceColumn, 1,
                                       destinationChild); }

/** @brief sort 虚槽的基类缺省实现（对标 Qt 6.8：sort 是 virtual，
 *         qabstractitemmodel.h:322；Qt 缺省实现**什么都不做**
 *         （qabstractitemmodel.cpp:2471-2476，文档原文 "The base class
 *         implementation does nothing."））。
 *  @details GAP-06（2026-11-24）收口：此前基类缺省**真的按列排序**
 *           （稳定交换 + layoutChanged），兼了 QStandardItemModel 的
 *           排序职责（矩阵表 B 登记的结构性偏差）——视图
 *           setSortingEnabled 后点任意模型的表头都会「悄悄排数据」，
 *           Qt 口径下「模型是否可排」由模型自己决定（setSortingEnabled
 *           的文档契约即要求模型实现 sort）。本批拆分：
 *           基类缺省 = 空操作（本函数，Qt 同款）；排序本体（稳定交换 +
 *           GAP-05 逐角色条目跟随重排 + VerticalSortHint 布局信号）随
 *           标准模型落 XStandardItemModel.c（VXStandardItemModel_sort，
 *           GAP-05 的 roleCells 跟随口径原样随迁）。消费方口径：视图
 *           sortByColumn/表头点击仍调 XAbstractItemModel_sort（虚槽
 *           分派入口，不经此处）——挂标准模型照旧有序；挂未实现排序的
 *           模型（Qt 同款场景）表头点击只动指示器不排数据。 */
static void VXAbstractItemModel_sort(XAbstractItemModel* self, int column,
                                     int order)
{
    /* 基类缺省空操作（Qt QAbstractItemModel::sort 缺省不做任何事）。 */
    (void)self;
    (void)column;
    (void)order;
}

/** @brief sort 虚槽对外入口：按虚表槽分派（对标 virtual sort，
 *         qabstractitemmodel.h:322）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Sort,
 *         void(*)(XAbstractItemModel*, int, int))。 */
void XAbstractItemModel_sort(XAbstractItemModel* self, int column, int order)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_Sort, bool))
        return VXAbstractItemModel_sort(self, column, order);
    XClassGetVirtualFunc(self, EXAbstractItemModel_Sort,
                         void (*)(XAbstractItemModel*, int, int))(
                             self, column, order);
}

/* ==================== 增量取数 / 移动 / 搜索 / 其它缺省 ==================== */

/** @brief canFetchMore 虚槽的基类缺省实现（对标 Qt 6.8：canFetchMore 是
 *         virtual，qabstractitemmodel.h:320；Qt 缺省实现**恒返回 false**
 *         （qabstractitemmodel.cpp:2443-2448，文档原文 "The default
 *         implementation always returns false."））。 */
static bool VXAbstractItemModel_canFetchMore(const XAbstractItemModel* self,
                                             int row, int col)
{
    /* 基类缺省 false（Qt QAbstractItemModel::canFetchMore 缺省 false）。 */
    (void)self; (void)row; (void)col;
    return false;
}

/** @brief canFetchMore 虚槽对外入口：按虚表槽分派（对标 virtual
 *         canFetchMore，qabstractitemmodel.h:320）。派生模型槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_CanFetchMore,
 *         bool(*)(const XAbstractItemModel*, int, int))。
 *  @note NULL 模型返回 false（与既有口径一致；self 形参文档明写「可为
 *        NULL」⇒ 不打印参数错误）。 */
bool XAbstractItemModel_canFetchMore(const XAbstractItemModel* self,
                                     int row, int col)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_canFetchMore(self, row, col);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_CanFetchMore, bool))
        return VXAbstractItemModel_canFetchMore(self, row, col);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_CanFetchMore,
                                bool (*)(const XAbstractItemModel*, int, int))(
                                    self, row, col);
}

/** @brief fetchMore 虚槽的基类缺省实现（对标 Qt 6.8：fetchMore 是
 *         virtual，qabstractitemmodel.h:319；Qt 缺省实现是**空操作**
 *         （qabstractitemmodel.cpp:2427-2430））。 */
static void VXAbstractItemModel_fetchMore(XAbstractItemModel* self, int row,
                                          int col)
{
    /* 基类缺省空操作（Qt 同）。 */
    (void)self; (void)row; (void)col;
}

/** @brief fetchMore 虚槽对外入口：按虚表槽分派（对标 virtual fetchMore，
 *         qabstractitemmodel.h:319）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_FetchMore,
 *         void(*)(XAbstractItemModel*, int, int))。 */
void XAbstractItemModel_fetchMore(XAbstractItemModel* self, int row, int col)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_fetchMore(self, row, col);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_FetchMore, bool))
        return VXAbstractItemModel_fetchMore(self, row, col);
    XClassGetVirtualFunc(self, EXAbstractItemModel_FetchMore,
                         void (*)(XAbstractItemModel*, int, int))(self, row,
                                                                 col);
}

/** @brief moveRows 虚槽的基类缺省实现（对标 Qt 6.8：moveRows 是
 *         virtual，qabstractitemmodel.h:305-306；本函数体自原普通函数
 *         原样搬入〔2026-11-30 提槽〕，语义逐条等价：Qt allowMove 校验
 *         + 整块搬移 + rowsAboutToBeMoved/rowsMoved 成对发射 + 逐角色
 *         数据跟随）。 */
static bool VXAbstractItemModel_moveRows(XAbstractItemModel* self,
                                         int sourceRow, int count,
                                         int destinationChild)
{
    int cols;
    size_t rowBytes;
    XString** tmpCells = NULL;
    XString** tmpHead = NULL;
    XString** cells;
    XString** heads;
    if (!self || count <= 0 || sourceRow < 0) return false;
    if (sourceRow + count > self->m_rows) return false;
    if (destinationChild < 0 || destinationChild > self->m_rows) return false;
    /* Qt allowMove 同父判定（qabstractitemmodel.cpp:2979-2983：
       `return !(destinationStart >= start && destinationStart <= end + 1)`）：
       目标位只能落在源块**之前**（< sourceRow）或**之后**
       （> sourceRow+count）。两端点（== sourceRow / == sourceRow+count）
       是空操作、**区间内部非法**，Qt 一律返回 false 且不发信号。
       内部必须拒（不是"防御性"）：整块搬移在目标落于源块中间时不可
       表达——旧实现只拒两端点，会把夹在中间的段按负 shift 处理并
       用 `destinationChild - count` 作写入位（可能为负）⇒ 覆盖错行/
       越界写（5 行 moveRows(1,2,2) 曾把 r0 行覆盖成 r2 并致双重释放）。 */
    if (destinationChild >= sourceRow &&
        destinationChild <= sourceRow + count)
        return false;
    cols = self->m_cols;
    rowBytes = (size_t)cols * sizeof(XString*);
    if (cols > 0) {
        tmpCells = (XString**)XCalloc_System((size_t)count * (size_t)cols,
                                             sizeof(XString*));
        if (!tmpCells) return false;
    }
    tmpHead = (XString**)XCalloc_System((size_t)count, sizeof(XString*));
    if (!tmpHead) {
        if (tmpCells) XFree_System(tmpCells);
        return false;
    }
    cells = cols > 0 ? (XString**)XVector_at_base(&self->m_cells, 0) : NULL;
    heads = (XString**)XVector_at_base(&self->m_vHeader, 0);
    /* 先取源块，再平移夹在中间的段，最后把源块写回目标位（Qt 的
       destinationChild 按移动前下标解释）。 */
    if (cols > 0)
        XMemcpy(tmpCells, cells + (int64_t)sourceRow * cols,
                (size_t)count * rowBytes);
    XMemcpy(tmpHead, heads + sourceRow, (size_t)count * sizeof(XString*));
    xaim_emitMoved(self,
                   (size_t)XAbstractItemModel_rowsAboutToBeMoved_signal,
                   sourceRow, sourceRow + count - 1, destinationChild);
    if (destinationChild > sourceRow) {
        int shift = destinationChild - (sourceRow + count);
        if (cols > 0) {
            if (shift > 0)
                XMemmove(cells + (int64_t)sourceRow * cols,
                         cells + (int64_t)(sourceRow + count) * cols,
                         (size_t)shift * rowBytes);
            XMemcpy(cells + (int64_t)(destinationChild - count) * cols,
                    tmpCells, (size_t)count * rowBytes);
        }
        if (shift > 0)
            XMemmove(heads + sourceRow, heads + sourceRow + count,
                     (size_t)shift * sizeof(XString*));
        XMemcpy(heads + (destinationChild - count), tmpHead,
                (size_t)count * sizeof(XString*));
    } else {
        int shift = sourceRow - destinationChild;
        if (cols > 0) {
            XMemmove(cells + (int64_t)(destinationChild + count) * cols,
                     cells + (int64_t)destinationChild * cols,
                     (size_t)shift * rowBytes);
            XMemcpy(cells + (int64_t)destinationChild * cols, tmpCells,
                    (size_t)count * rowBytes);
        }
        XMemmove(heads + destinationChild + count, heads + destinationChild,
                 (size_t)shift * sizeof(XString*));
        XMemcpy(heads + destinationChild, tmpHead,
                (size_t)count * sizeof(XString*));
    }
    XFree_System(tmpCells);
    XFree_System(tmpHead);
    /* GAP-05：整块行搬移 ⇒ 逐角色条目跟随重排（与 sort 同款「整行内容换位
       则逐角色数据必须跟随」口径，防止旧行号条目错位）；先于 rowsMoved
       发射 ⇒ 信号处理器可见一致态。 */
    {
        XAimRemapMove ctx;
        ctx.s = sourceRow;
        ctx.count = count;
        ctx.d = destinationChild;
        xaim_roleCellsRemap(self, xaim_remapMoveRows, &ctx);
    }
    xaim_emitMoved(self, (size_t)XAbstractItemModel_rowsMoved_signal,
                   sourceRow, sourceRow + count - 1, destinationChild);
    return true;
}

/** @brief moveRows 虚槽对外入口：按虚表槽分派（对标 virtual moveRows，
 *         qabstractitemmodel.h:305-306）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_MoveRows,
 *         bool(*)(XAbstractItemModel*, int, int, int))。 */
bool XAbstractItemModel_moveRows(XAbstractItemModel* self, int sourceRow,
                                 int count, int destinationChild)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_MoveRows, bool))
        return VXAbstractItemModel_moveRows(self, sourceRow, count,
                                            destinationChild);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_MoveRows,
        bool (*)(XAbstractItemModel*, int, int, int))(self, sourceRow, count,
                                                      destinationChild);
}

/** @brief moveColumns 虚槽的基类缺省实现（对标 Qt 6.8：moveColumns 是
 *         virtual，qabstractitemmodel.h:307-308；本函数体自原普通函数
 *         原样搬入〔2026-11-30 提槽〕，语义逐条等价）。 */
static bool VXAbstractItemModel_moveColumns(XAbstractItemModel* self,
                                            int sourceColumn, int count,
                                            int destinationChild)
{
    int cols;
    int r;
    XString** tmp = NULL;
    XString** cells;
    if (!self || count <= 0 || sourceColumn < 0) return false;
    if (sourceColumn + count > self->m_cols) return false;
    if (destinationChild < 0 || destinationChild > self->m_cols) return false;
    /* Qt allowMove 同父判定（同 moveRows，qabstractitemmodel.cpp:2979-2983）：
       两端点空操作、区间内部非法 ⇒ false。内部必须拒：旧实现下
       `shift = destinationChild - (sourceColumn + count)` 为负，转
       `(size_t)` 后传给 XMemmove ⇒ 巨量越界写（单元格数组被冲毁）。 */
    if (destinationChild >= sourceColumn &&
        destinationChild <= sourceColumn + count)
        return false;
    tmp = (XString**)XCalloc_System((size_t)count, sizeof(XString*));
    if (!tmp) return false;
    cols = self->m_cols;
    cells = (XString**)XVector_at_base(&self->m_cells, 0);
    xaim_emitMoved(self,
                   (size_t)XAbstractItemModel_columnsAboutToBeMoved_signal,
                   sourceColumn, sourceColumn + count - 1, destinationChild);
    for (r = 0; r < self->m_rows; ++r) {
        XString** row = cells + (int64_t)r * cols;
        XMemcpy(tmp, row + sourceColumn, (size_t)count * sizeof(XString*));
        if (destinationChild > sourceColumn) {
            int shift = destinationChild - (sourceColumn + count);
            XMemmove(row + sourceColumn, row + sourceColumn + count,
                     (size_t)shift * sizeof(XString*));
            XMemcpy(row + (destinationChild - count), tmp,
                    (size_t)count * sizeof(XString*));
        } else {
            int shift = sourceColumn - destinationChild;
            XMemmove(row + destinationChild + count, row + destinationChild,
                     (size_t)shift * sizeof(XString*));
            XMemcpy(row + destinationChild, tmp,
                    (size_t)count * sizeof(XString*));
        }
    }
    {
        XString** heads = (XString**)XVector_at_base(&self->m_hHeader, 0);
        XMemcpy(tmp, heads + sourceColumn, (size_t)count * sizeof(XString*));
        if (destinationChild > sourceColumn) {
            int shift = destinationChild - (sourceColumn + count);
            XMemmove(heads + sourceColumn, heads + sourceColumn + count,
                     (size_t)shift * sizeof(XString*));
            XMemcpy(heads + (destinationChild - count), tmp,
                    (size_t)count * sizeof(XString*));
        } else {
            int shift = sourceColumn - destinationChild;
            XMemmove(heads + destinationChild + count, heads + destinationChild,
                     (size_t)shift * sizeof(XString*));
            XMemcpy(heads + destinationChild, tmp,
                    (size_t)count * sizeof(XString*));
        }
    }
    XFree_System(tmp);
    /* GAP-05：整块列搬移 ⇒ 逐角色条目跟随重排（列位口径，同 moveRows）。 */
    {
        XAimRemapMove ctx;
        ctx.s = sourceColumn;
        ctx.count = count;
        ctx.d = destinationChild;
        xaim_roleCellsRemap(self, xaim_remapMoveCols, &ctx);
    }
    xaim_emitMoved(self, (size_t)XAbstractItemModel_columnsMoved_signal,
                   sourceColumn, sourceColumn + count - 1, destinationChild);
    return true;
}

/** @brief moveColumns 虚槽对外入口：按虚表槽分派（对标 virtual
 *         moveColumns，qabstractitemmodel.h:307-308）。派生模型槽内回落
 *         父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_MoveColumns,
 *         bool(*)(XAbstractItemModel*, int, int, int))。 */
bool XAbstractItemModel_moveColumns(XAbstractItemModel* self,
                                    int sourceColumn, int count,
                                    int destinationChild)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_MoveColumns, bool))
        return VXAbstractItemModel_moveColumns(self, sourceColumn, count,
                                               destinationChild);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_MoveColumns,
        bool (*)(XAbstractItemModel*, int, int, int))(self, sourceColumn,
                                                      count, destinationChild);
}

#if XRegularExpression_ON
/** @brief 对单元格文本执行一次正则/通配命中判定（Qt `t.contains(rx)` 语义）。
 *  @details 取证：Qt 6.8 qabstractitemmodel.cpp:2545-2577 的
 *           MatchRegularExpression/MatchWildcard 分支——两者最终都走
 *           `QString t = v.toString(); ... if (t.contains(rx))`。
 *           `QString::contains(QRegularExpression)` 是**部分匹配**（引擎
 *           从主题任意位置起找）；通配模式经
 *           `wildcardToRegularExpression(..., NonPathWildcardConversion)`
 *           转换后自带 `\A(?:...)\z` 全锚定（qregularexpression.cpp:1930-
 *           2033），故通配实际为整串匹配。无效 pattern ⇒ QRegularExpression
 *           无效、contains 恒 false ⇒ 0 条（本机 Qt 6.8.0 探针实测，
 *           见 Test/QtAlign/XModelMatchAlignTest.c）。
 *  @param rx       已编译正则（借用；可为 NULL）。
 *  @param rxValid  编译是否成功（false ⇒ 恒不命中，不把无效 pattern 当
 *                  空模式/子串处理——Qt 的 contains 对无效正则恒 false）。
 *  @param subject  单元格文本（借用；NULL 表示无效单元格 ⇒ 对齐 Qt
 *                  `v.toString()` 的空串）。
 *  @return 命中返回 true。
 *  @note 匹配对象由本函数创建并释放（XRegularExpression_match* 返回新堆
 *        对象，所有权归本函数，出口 XClassDelete）。
 */
static bool xaim_regexHit(const XRegularExpression* rx, bool rxValid,
                          const XString* subject)
{
    XRegularExpressionMatch* m;
    bool hit;
    if (!rxValid || !rx) return false;
    if (subject) {
        m = XRegularExpression_match(rx, subject, 0,
                                     XRegularExpression_NormalMatch,
                                     XRegularExpression_NoMatchOption);
    } else {
        m = XRegularExpression_match_utf8(rx, "", 0,
                                          XRegularExpression_NormalMatch,
                                          XRegularExpression_NoMatchOption);
    }
    if (!m) return false;
    hit = XRegularExpressionMatch_isValid(m) &&
          XRegularExpressionMatch_hasMatch(m);
    XClassDelete(m);
    return hit;
}
#endif /* XRegularExpression_ON */

/** @brief match 虚槽**基类缺省**（原公开入口函数体原样搬入；默认体=现行
 *         为；对标 Qt qabstractitemmodel.h:324 virtual match）。 */
static int VXAbstractItemModel_match(const XAbstractItemModel* self,
                                     int startRow, int startCol, int role,
                                     const char* value, int flags,
                                     int* outRows, int* outCols, int maxHits)
{
    int rows;
    int found = 0;
    int mode;
    bool caseSensitive;
    bool wrap;
    XChar_CaseSensitivity cs;
#if XRegularExpression_ON
    XRegularExpression* rx = NULL; /* 本函数拥有；出口统一 XClassDelete。 */
    bool rxValid = false;
#endif
    if (!self) return 0;
    /* 类型掩码 = flags & MatchTypeMask(0x0F)，值 4/5（Qt 6.8
       qnamespace.h:1535-1536）。正则/通配走框架 XRegularExpression
       （对齐 Qt QRegularExpression，匹配口径见 xaim_regexHit 注）。 */
    mode = flags & XMatchFlag_MatchTypeMask;
    /* role 不再硬门：GAP-05 起任意角色有承载（dataRole 统一取数——
       Display/Edit 走 m_cells 主通道，其余角色走 m_roleCells 逐角色
       稀疏表；未写角色返回 NULL，落进下方「空单元格」分支，等价 Qt
       对不支持的 role 返回无效 QVariant 后 toString() 成空串的口径）。 */
    rows = self->m_rows;
    if (rows <= 0 || self->m_cols <= 0) return 0;
    if (!value) value = "";
    caseSensitive = (flags & XMatchFlag_MatchCaseSensitive) != 0;
    cs = caseSensitive ? XChar_CaseSensitive : XChar_CaseInsensitive;
    wrap = (flags & XMatchFlag_MatchWrap) != 0;
#if XRegularExpression_ON
    if (mode == XMatchFlag_MatchRegularExpression) {
        /* Qt qabstractitemmodel.cpp:2545-2553：以文本为 pattern；
           MatchCaseSensitive 位映射到 PatternOption（缺省不区分大小写）。 */
        rx = XRegularExpression_create_utf8(
            value, caseSensitive
                       ? XRegularExpression_NoPatternOption
                       : XRegularExpression_CaseInsensitiveOption);
        rxValid = rx && XRegularExpression_isValid(rx);
    } else if (mode == XMatchFlag_MatchWildcard) {
        /* Qt qabstractitemmodel.cpp:2555-2562：
           `wildcardToRegularExpression(value, NonPathWildcardConversion)`
           ——非路径通配 + **完整锚定**（Qt 6.8 qregularexpression.cpp:
           1930-2033：`*`/`?`/`[]` 字符类/正则元字符转义，末尾补
           `\A(?:...)\z`）；大小写敏感位由 fromWildcard 映射到
           CaseInsensitiveOption。 */
        XString* wstr = XString_create_utf8(value);
        if (wstr) {
            XStringView view = XStringView_create_string(wstr);
            rx = XRegularExpression_fromWildcard(
                &view, cs, XRegularExpression_NonPathWildcardConversion);
            XClassDelete(wstr);
        }
        rxValid = rx && XRegularExpression_isValid(rx);
    }
#else
    /* 极端裁剪构建（无正则引擎）：保持旧「不降级子串」口径 ⇒ 0 条。 */
    if (mode == XMatchFlag_MatchRegularExpression ||
        mode == XMatchFlag_MatchWildcard)
        return 0;
#endif
    if (startRow < 0) startRow = 0;
    if (startCol < 0) startCol = 0;
    if (startRow >= rows) startRow = rows - 1;
    if (startCol >= self->m_cols) startCol = self->m_cols - 1;
    {
        /* 对齐 Qt 6.8：只扫 start 所在**列**的行（qabstractitemmodel.cpp:
         * 2529-2538），MatchWrap 在尾后从第 0 行续扫到 startRow-1。 */
        int n;
        int total = rows;
        for (n = 0; n < total; ++n) {
            int r = startRow + n;
            const XString* cell;
            bool hit = false;
            if (r >= rows) {
                if (!wrap) break;
                r -= rows;
            }
            /* 按匹配角色取数（GAP-05 收尾：match 与补全器同走 dataRole
               一条取数链；Display/Edit 行为与旧硬门完全一致）。 */
            cell = XAbstractItemModel_dataRole(self, r, startCol, role);
            /* 空单元格：非 Exactly 模式下空 needle 命中（Qt 把无效值
               toString() 成空串，contains/startsWith "" 为真）；Exactly
               按 QVariant 相等比较（无效值 ≠ 空 QString）⇒ 不命中。
               正则/通配不套用该短路：空串同样交给引擎判定（空正则命中、
               空通配全锚定命中空串、非法 pattern 不命中；本机 Qt 6.8
               探针实测）。 */
            if (!cell) {
#if XRegularExpression_ON
                if (mode == XMatchFlag_MatchRegularExpression ||
                    mode == XMatchFlag_MatchWildcard) {
                    hit = xaim_regexHit(rx, rxValid, NULL);
                } else
#endif
                {
                    hit = (value[0] == '\0') &&
                          mode != XMatchFlag_MatchExactly;
                }
            } else {
                switch (mode) {
                case XMatchFlag_MatchContains:
                    hit = XString_contains_utf8(cell, value, cs);
                    break;
                case XMatchFlag_MatchStartsWith:
                    hit = XString_startsWith_utf8(cell, value, cs);
                    break;
                case XMatchFlag_MatchEndsWith:
                    hit = XString_endsWith_utf8(cell, value, cs);
                    break;
                case XMatchFlag_MatchFixedString:
                    hit = XString_equals_utf8(cell, value, cs);
                    break;
#if XRegularExpression_ON
                case XMatchFlag_MatchRegularExpression:
                case XMatchFlag_MatchWildcard:
                    /* 两个模式共用同一引擎入口：部分匹配由引擎的
                       unanchored 语义承担，通配的整串锚定由转换结果
                       自身的 \A(?:...)\z 承担。 */
                    hit = xaim_regexHit(rx, rxValid, cell);
                    break;
#endif
                case XMatchFlag_MatchExactly:
                default:
                    /* Qt 的 MatchExactly 走 QVariant 相等（文本即区分大小写，
                       不受 MatchCaseSensitive 影响）。 */
                    hit = XString_equals_utf8(cell, value,
                                              XChar_CaseSensitive);
                    break;
                }
            }
            if (hit) {
                if (outRows && found < maxHits) outRows[found] = r;
                if (outCols && found < maxHits) outCols[found] = startCol;
                ++found;
            }
        }
    }
#if XRegularExpression_ON
    if (rx) XClassDelete(rx);
#endif
    return found;
}

/** @brief match 虚槽对外入口：按虚表槽分派（对标 virtual match）。派生模型
 *         槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_Match,
 *         int(*)(const XAbstractItemModel*, int, int, int, const char*, int,
 *         int*, int*, int))。 */
int XAbstractItemModel_match(const XAbstractItemModel* self, int startRow,
                             int startCol, int role, const char* value,
                             int flags, int* outRows, int* outCols,
                             int maxHits)
{
    if (!self || !XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemModel_Match, bool))
        return VXAbstractItemModel_match(self, startRow, startCol, role,
                                         value, flags, outRows, outCols,
                                         maxHits);
    return XClassGetVirtualFunc(
        self, EXAbstractItemModel_Match,
        int (*)(const XAbstractItemModel*, int, int, int, const char*, int,
                int*, int*, int))(self, startRow, startCol, role, value, flags,
                                  outRows, outCols, maxHits);
}

/** @brief span 虚槽的基类缺省实现（对标 Qt 6.8：span 是 virtual，
 *         qabstractitemmodel.h:328；Qt 缺省实现恒返回 QSize(1,1)
 *         （qabstractitemmodel.cpp:2619-2622，对**无效**索引也是 1,1）。
 *         本框架基类缺省的**跨度输出**同口径（恒 1,1），额外用返回值表达
 *         「索引是否有效」（既有语义，本批不改）。 */
static bool VXAbstractItemModel_span(const XAbstractItemModel* self, int row,
                                     int col, int* outRowSpan, int* outColSpan)
{
    /* Qt 基类缺省 QSize(1,1)（qabstractitemmodel.cpp）。 */
    if (outRowSpan) *outRowSpan = 1;
    if (outColSpan) *outColSpan = 1;
    return XAbstractItemModel_hasIndex(self, row, col);
}

/** @brief span 虚槽对外入口：按虚表槽分派（对标 virtual span，
 *         qabstractitemmodel.h:328）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Span,
 *         bool(*)(const XAbstractItemModel*, int, int, int*, int*))。
 *  @note NULL 模型输出 (1,1) 并返回 false（与既有口径一致；self 形参
 *        文档明写「可为 NULL（输出 1,1 并返回 false）」⇒ 不打印参数
 *        错误）。 */
bool XAbstractItemModel_span(const XAbstractItemModel* self, int row, int col,
                             int* outRowSpan, int* outColSpan)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_span(self, row, col, outRowSpan,
                                        outColSpan);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_Span, bool))
        return VXAbstractItemModel_span(self, row, col, outRowSpan,
                                        outColSpan);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_Span,
                                bool (*)(const XAbstractItemModel*, int, int,
                                         int*, int*))(self, row, col,
                                                      outRowSpan, outColSpan);
}

/** @brief submit 虚槽的基类缺省（对标 QAbstractItemModel::submit 缺省返回
 *         true——基类无编辑暂存区，qabstractitemmodel.cpp:2455-2460）。 */
static bool VXAbstractItemModel_submit(XAbstractItemModel* self)
{
    /* Qt 基类 submit 返回 true（无编辑暂存区）。 */
    return self != NULL;
}

/** @brief revert 虚槽的基类缺省（Qt 基类空操作）。 */
static void VXAbstractItemModel_revert(XAbstractItemModel* self)
{
    (void)self; /* Qt 基类空操作。 */
}

/** @brief submit 对外入口：按虚表槽分派（对标 virtual submit，
 *         qabstractitemmodel.h:384；视图 closeEditor 在 SubmitModelCache
 *         时调用，qabstractitemview.cpp:3014-3016）。 */
bool XAbstractItemModel_submit(XAbstractItemModel* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_Submit, bool))
        return VXAbstractItemModel_submit(self);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_Submit,
                                bool (*)(XAbstractItemModel*))(self);
}

/** @brief revert 对外入口：按虚表槽分派（对标 virtual revert，
 *         qabstractitemmodel.h:385）。 */
void XAbstractItemModel_revert(XAbstractItemModel* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_Revert, bool))
        return VXAbstractItemModel_revert(self);
    XClassGetVirtualFunc(self, EXAbstractItemModel_Revert,
                         void (*)(XAbstractItemModel*))(self);
}

/** @brief buddy 虚槽的基类缺省实现（对标 Qt 6.8：buddy 是 virtual，
 *         qabstractitemmodel.h:323；Qt 缺省实现是「**每个条目是自己的
 *         伙伴**」（qabstractitemmodel.cpp:2487-2490：文档原文 "The default
 *         implementation of this function has each item as its own buddy."，
 *         实现 `return index;`）。 */
static bool VXAbstractItemModel_buddy(const XAbstractItemModel* self, int row,
                                      int col, int* outRow, int* outCol)
{
    /* 〔2026-11-21 主线程 Qt 对齐〕Qt 缺省实现是「**每个条目是自己的伙伴**」
     *   （qabstractitemmodel.cpp:2485-2490：文档原文 "The default implementation
     *   of this function has each item as its own buddy."，实现 `return index;`）。
     *   旧实现恒返回**无效索引**（「无伙伴」）⇒ 与 Qt 相反：视图用 buddy 决定
     *   「该编辑哪个条目」时，Qt 拿到该条目自身、X 拿到空。
     *   Qt 对**无效索引**原样透传（仍是无效索引）⇒ 本实现同款：
     *   无效入参 → false + (-1,-1)；有效入参 → true + 原 (row,col)。 */
    if (!self || row < 0 || col < 0 ||
        !XAbstractItemModel_hasIndex(self, row, col)) {
        if (outRow) *outRow = -1;
        if (outCol) *outCol = -1;
        return false;
    }
    if (outRow) *outRow = row;
    if (outCol) *outCol = col;
    return true;
}

/** @brief buddy 虚槽对外入口：按虚表槽分派（对标 virtual buddy，
 *         qabstractitemmodel.h:323）。派生模型槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Buddy,
 *         bool(*)(const XAbstractItemModel*, int, int, int*, int*))。
 *  @note NULL 模型输出 (-1,-1) 并返回 false（与既有口径一致；self 形参
 *        文档明写「可为 NULL」⇒ 不打印参数错误）。 */
bool XAbstractItemModel_buddy(const XAbstractItemModel* self, int row,
                              int col, int* outRow, int* outCol)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXAbstractItemModel_buddy(self, row, col, outRow, outCol);
    if (!XClassGetVirtualFunc(self, EXAbstractItemModel_Buddy, bool))
        return VXAbstractItemModel_buddy(self, row, col, outRow, outCol);
    return XClassGetVirtualFunc(self, EXAbstractItemModel_Buddy,
                                bool (*)(const XAbstractItemModel*, int, int,
                                         int*, int*))(self, row, col, outRow,
                                                      outCol);
}

void XAbstractItemModel_beginResetModel(XAbstractItemModel* self)
{
    xaim_emitVoid(self,
                  (size_t)XAbstractItemModel_modelAboutToBeReset_signal);
}

void XAbstractItemModel_endResetModel(XAbstractItemModel* self)
{
    xaim_emitReset(self);
}

/* ==================== 信号 ==================== */

void* XAbstractItemModel_dataChanged_signal(XAbstractItemModel* self,
                                            int topRow, int topCol,
                                            int bottomRow, int bottomCol,
                                            int roles)
{
    xaim_emitDataChanged(self, topRow, topCol, bottomRow, bottomCol, roles);
    return (void*)(size_t)XAbstractItemModel_dataChanged_signal;
}

void* XAbstractItemModel_modelReset_signal(XAbstractItemModel* self)
{
    xaim_emitReset(self);
    return (void*)(size_t)XAbstractItemModel_modelReset_signal;
}

void* XAbstractItemModel_modelAboutToBeReset_signal(XAbstractItemModel* self)
{
    xaim_emitVoid(self,
                  (size_t)XAbstractItemModel_modelAboutToBeReset_signal);
    return (void*)(size_t)XAbstractItemModel_modelAboutToBeReset_signal;
}

void* XAbstractItemModel_layoutAboutToBeChanged_signal(
    XAbstractItemModel* self, int hint)
{
    /* hint 只在 self 非空时进入载荷；self==NULL（XSignal 的单参 NULL
       调用）时 xaim_emitHint 先短路，hint 残值不被读取。 */
    xaim_emitHint(self,
                  (size_t)XAbstractItemModel_layoutAboutToBeChanged_signal,
                  hint);
    return (void*)(size_t)XAbstractItemModel_layoutAboutToBeChanged_signal;
}

void* XAbstractItemModel_rowsAboutToBeInserted_signal(
    XAbstractItemModel* self, int first, int last)
{
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_rowsAboutToBeInserted_signal, first,
        last);
    return (void*)(size_t)XAbstractItemModel_rowsAboutToBeInserted_signal;
}

void* XAbstractItemModel_rowsAboutToBeRemoved_signal(
    XAbstractItemModel* self, int first, int last)
{
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_rowsAboutToBeRemoved_signal, first,
        last);
    return (void*)(size_t)XAbstractItemModel_rowsAboutToBeRemoved_signal;
}

void* XAbstractItemModel_columnsAboutToBeInserted_signal(
    XAbstractItemModel* self, int first, int last)
{
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_columnsAboutToBeInserted_signal,
        first, last);
    return (void*)(size_t)XAbstractItemModel_columnsAboutToBeInserted_signal;
}

void* XAbstractItemModel_columnsAboutToBeRemoved_signal(
    XAbstractItemModel* self, int first, int last)
{
    xaim_emitRows(
        self, (size_t)XAbstractItemModel_columnsAboutToBeRemoved_signal, first,
        last);
    return (void*)(size_t)XAbstractItemModel_columnsAboutToBeRemoved_signal;
}

void* XAbstractItemModel_rowsInserted_signal(XAbstractItemModel* self,
                                             int first, int last)
{
    xaim_emitRows(self, (size_t)XAbstractItemModel_rowsInserted_signal, first,
                  last);
    return (void*)(size_t)XAbstractItemModel_rowsInserted_signal;
}

void* XAbstractItemModel_rowsRemoved_signal(XAbstractItemModel* self,
                                            int first, int last)
{
    xaim_emitRows(self, (size_t)XAbstractItemModel_rowsRemoved_signal, first,
                  last);
    return (void*)(size_t)XAbstractItemModel_rowsRemoved_signal;
}

void* XAbstractItemModel_headerDataChanged_signal(XAbstractItemModel* self,
                                                  int orientation, int first,
                                                  int last)
{
    xaim_emitHeaderDataChanged(self, orientation, first, last);
    return (void*)(size_t)XAbstractItemModel_headerDataChanged_signal;
}

void* XAbstractItemModel_columnsInserted_signal(XAbstractItemModel* self,
                                                int first, int last)
{
    xaim_emitRows(self, (size_t)XAbstractItemModel_columnsInserted_signal,
                  first, last);
    return (void*)(size_t)XAbstractItemModel_columnsInserted_signal;
}

void* XAbstractItemModel_columnsRemoved_signal(XAbstractItemModel* self,
                                               int first, int last)
{
    xaim_emitRows(self, (size_t)XAbstractItemModel_columnsRemoved_signal,
                  first, last);
    return (void*)(size_t)XAbstractItemModel_columnsRemoved_signal;
}

void* XAbstractItemModel_rowsAboutToBeMoved_signal(XAbstractItemModel* self,
                                                   int first, int last,
                                                   int destinationRow)
{
    xaim_emitMoved(self,
                   (size_t)XAbstractItemModel_rowsAboutToBeMoved_signal, first,
                   last, destinationRow);
    return (void*)(size_t)XAbstractItemModel_rowsAboutToBeMoved_signal;
}

void* XAbstractItemModel_rowsMoved_signal(XAbstractItemModel* self, int first,
                                          int last, int destinationRow)
{
    xaim_emitMoved(self, (size_t)XAbstractItemModel_rowsMoved_signal, first,
                   last, destinationRow);
    return (void*)(size_t)XAbstractItemModel_rowsMoved_signal;
}

void* XAbstractItemModel_columnsAboutToBeMoved_signal(
    XAbstractItemModel* self, int first, int last, int destinationColumn)
{
    xaim_emitMoved(self,
                   (size_t)XAbstractItemModel_columnsAboutToBeMoved_signal,
                   first, last, destinationColumn);
    return (void*)(size_t)XAbstractItemModel_columnsAboutToBeMoved_signal;
}

void* XAbstractItemModel_columnsMoved_signal(XAbstractItemModel* self,
                                             int first, int last,
                                             int destinationColumn)
{
    xaim_emitMoved(self, (size_t)XAbstractItemModel_columnsMoved_signal, first,
                   last, destinationColumn);
    return (void*)(size_t)XAbstractItemModel_columnsMoved_signal;
}

void* XAbstractItemModel_layoutChanged_signal(XAbstractItemModel* self,
                                              int hint)
{
    xaim_emitHint(self, (size_t)XAbstractItemModel_layoutChanged_signal, hint);
    return (void*)(size_t)XAbstractItemModel_layoutChanged_signal;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
