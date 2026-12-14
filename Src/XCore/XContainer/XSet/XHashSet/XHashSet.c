#include "XHashSet.h"
#if XHashSet_ON
#include "XAlgorithm.h"
#include "XMemory.h"
#include "XVector.h"
#include "XRedBlackTree.h"
#include <string.h>

// 获取桶数组基地址（指向 XRBTreeNode* 数组的指针，即 XRBTreeNode**）
#define XHashSet_Buckets(set) \
    (XContainerIsCow(set) ? (XRBTreeNode**)XContainerSharedDataPtr(set) : (XRBTreeNode**)XContainerDataPtr(set))

static bool VXHashSetDetachIfNeeded(XHashSet* this_set);
static void VXHashSetDataDelete(void* data, XHashSet* this_set);
static bool XHashSet_resize(XHashSet* set, size_t new_capacity);

static bool VXSet_insert(XHashSet* this_set, const void* key, XCDataCreatMethod dataCreatMethod);
static void VXSet_erase(XHashSet* this_set, const XHashSet_iterator* it, XHashSet_iterator* next);
static bool VXSet_remove(XHashSet* this_set, const void* key);
static bool VXSet_find(XHashSet* this_set, const void* key, XHashSet_iterator* it);
static void VXSet_clear(XHashSet* this_set);
static void VXClass_copy(XHashSet* object, const XHashSet* src);
static void VXClass_move(XHashSet* object, XHashSet* src);
static void VXSet_deinit(XHashSet* this_set);
static XVector* VXSetBase_keys(const XSetBase* this_set);

static void XHashSet_copy_data_to_node(XHashSet* set, void* source, XRBTreeNode* node)
{
    void* target = XBTreeNode_GetDataPtr(node);
    if (XContainerDataCopyMethod(set))
        XContainerDataCopyMethod(set)(target, source);
    else
        XMemcpy(target, source, XContainerTypeSize(set));
}

static void XHashSet_deinit_data(XHashSet* set, void* data)
{
    if (XContainerDataDeinitMethod(set))
        XContainerDataDeinitMethod(set)(data);
}

static void XHashSet_release_data_after_copy(XHashSet* set, void* data)
{
    if (XContainerDataCopyMethod(set)) {
        if (XContainerDataDeinitMethod(set))
            XContainerDataDeinitMethod(set)(data);
    }
    else if (XContainerDataDeinitMethod(set)) {
        XMemset(data, 0, XContainerTypeSize(set));
    }
}

static void XSet_deleteNodeData(void* key, XHashSet* this_set)
{
    if (!key || !this_set) return;
    if (XContainerDataDeinitMethod(this_set))
        XContainerDataDeinitMethod(this_set)(key);
}

XVtable* XHashSet_class_init()
{
    XVTABLE_INIT_DEFAULT_SIZE(XHASHSET_VTABLE_SIZE)
	XCLASS_SET_CLASS_NAME_DEFAULT("XHashSet");
        XVTABLE_INHERIT_XCLASS(XContainer);
    void* table[] = {
        VXSet_insert, VXSet_erase, VXSet_remove, VXSet_find, VXSetBase_keys
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);
    XVTABLE_OVERLOAD_DEFAULT(EXContainer_Clear, VXSet_clear);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXClass_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXClass_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXSet_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XHashSet);
    return XVTABLE_DEFAULT;
}

static bool VXHashSetDetachIfNeeded(XHashSet* this_set)
{
    if (!XContainerIsCow(this_set)) return true;

    XSharedData* sd = (XSharedData*)XContainerDataPtr(this_set);
    if (!sd || !XSharedData_isShared(sd)) return true;

    size_t capacity = XContainerCapacity(this_set);
    size_t typeSize = XContainerTypeSize(this_set);
    XRBTreeNode** oldBuckets = XHashSet_Buckets(this_set);
    if (!oldBuckets) return true;

    size_t newSize = capacity * sizeof(XRBTreeNode*);
    XSharedData* newShared = XSharedData_create_ex(NULL, newSize, XContainer_memory(this_set));
    if (!newShared) return false;
    XRBTreeNode** newBuckets = (XRBTreeNode**)newShared->data;
    XMemset(newBuckets, 0, newSize);

    for (size_t i = 0; i < capacity; i++) {
        XRBTreeNode* root = oldBuckets[i];
        if (root) {
            XVector* nodes = XVector_create_ex(XContainer_memory_type(this_set), sizeof(XRBTreeNode*), true);
            if (!nodes) {
                /* 级联销毁此前已挂入新桶的节点树（含深拷贝数据）：
                   XSharedData_release 只释放共享块本身，不会析构桶内节点 */
                for (size_t k = 0; k < capacity; k++) {
                    if (newBuckets[k])
                        XTreeNode_deleteTree(newBuckets[k], XTreeNode_delete, XSet_deleteNodeData, this_set, XContainer_memory(this_set));
                }
                XSharedData_release(newShared, XContainer_memory(this_set));
                return false;
            }
            XBTree_TraversingToXVector(root, XBTreePreorder, nodes);
            for (size_t j = 0; j < XVector_size_base(nodes); j++) {
                XRBTreeNode* oldNode = ((XRBTreeNode**)XContainerSharedDataPtr(nodes))[j];
                void* oldKey = XBTreeNode_GetDataPtr(oldNode);
                XRBTreeNode* newNode = XRBTree_create_ex(NULL, typeSize, XContainer_memory(this_set));
                if (!newNode) {
                    XClassDelete(nodes);
                    /* 级联销毁已挂入新桶的节点树（含深拷贝数据）：
                       XSharedData_release 只释放共享块本身，不会析构桶内节点 */
                    for (size_t k = 0; k < capacity; k++) {
                        if (newBuckets[k])
                            XTreeNode_deleteTree(newBuckets[k], XTreeNode_delete, XSet_deleteNodeData, this_set, XContainer_memory(this_set));
                    }
                    XSharedData_release(newShared, XContainer_memory(this_set));
                    return false;
                }
                void* newKey = XBTreeNode_GetDataPtr(newNode);
                if (XContainerDataCopyMethod(this_set))
                    XContainerDataCopyMethod(this_set)(newKey, oldKey);
                else
                    XMemcpy(newKey, oldKey, typeSize);
                XRBTree_SetRed(newNode);
                XMemset(XTreeNode_GetNodes(newNode), 0, sizeof(XTreeNode*) * ((XTreeNode*)newNode)->m_nodeCount);
                ((XTreeNode*)newNode)->m_parentNode = NULL;
                XRBTree_insertNode(&newBuckets[i], XContainerCompare(this_set), XCompareRuleTwo_XSet, newNode, XContainer_memory(this_set));
            }
            XClassDelete(nodes);
        }
    }

    XSharedData_release(sd, XContainer_memory(this_set));
    XContainerSetDataPtr(this_set, newShared);
    return true;
}

static void VXHashSetDataDelete(void* data, XHashSet* this_set)
{
    if (!data || !this_set) return;
    XRBTreeNode** buckets = (XRBTreeNode**)data;
    size_t capacity = XContainerCapacity(this_set);
    for (size_t i = 0; i < capacity; i++) {
        if (buckets[i])
            XTreeNode_deleteTree(buckets[i], XTreeNode_delete, XSet_deleteNodeData, this_set, XContainer_memory(this_set));
    }
    XContainerSize(this_set) = 0;
    XContainerCapacity(this_set) = 0;
}

static bool XHashSet_resize(XHashSet* set, size_t new_capacity)
{
    size_t newSize = new_capacity * sizeof(XRBTreeNode*);
    XRBTreeNode** newBuckets = NULL;
    XSharedData* newShared = NULL;
    if (XContainerIsCow(set)) {
        newShared = XSharedData_create_ex(NULL, newSize, XContainer_memory(set));
        if (!newShared) return false;
        newBuckets = (XRBTreeNode**)newShared->data;
    }
    else {
        newBuckets = (XRBTreeNode**)XContainer_malloc(set, newSize);
        if (!newBuckets) return false;
    }
    XMemset(newBuckets, 0, newSize);

    XRBTreeNode** oldBuckets = XHashSet_Buckets(set);
    size_t oldCap = XContainerCapacity(set);

    /* 遍历向量只分配一次、逐桶复用（XBTree_TraversingToXVector 内部经
       XStack_CopyXVector 会先清空再写入，容量保留）。若放进循环内，中途分配
       失败时旧桶树已被拆散、节点已搬入新桶，仅释放新桶数组会让已搬移节点
       全部泄漏，扩容失败也不得丢失容器原有内容。 */
    XVector* nodes = XVector_create_ex(XContainer_memory_type(set), sizeof(XRBTreeNode*), true);
    if (!nodes) {
        /* 失败发生在任何节点搬移之前：容器未被改动，释放新桶数组即可 */
        if (newShared) XSharedData_release(newShared, XContainer_memory(set));
        else XContainer_free(set, newBuckets);
        return false;
    }

    for (size_t i = 0; i < oldCap; i++) {
        XRBTreeNode* root = oldBuckets ? oldBuckets[i] : NULL;
        if (root) {
            XBTree_TraversingToXVector(root, XBTreePreorder, nodes);
            for (size_t j = 0; j < XVector_size_base(nodes); j++) {
                XRBTreeNode* node = ((XRBTreeNode**)XContainerSharedDataPtr(nodes))[j];
                void* key = XBTreeNode_GetDataPtr(node);
                size_t idx = set->m_hash(key, XContainerTypeSize(set)) % new_capacity;
                XRBTree_SetRed(node);
                XMemset(XTreeNode_GetNodes(node), 0, sizeof(XTreeNode*) * ((XTreeNode*)node)->m_nodeCount);
                ((XTreeNode*)node)->m_parentNode = NULL;
                XRBTree_insertNode(&newBuckets[idx], XContainerCompare(set), XCompareRuleTwo_XSet, node, XContainer_memory(set));
            }
        }
    }
    XClassDelete(nodes);

    if (XContainerIsCow(set)) {
        if ((XSharedData*)XContainerDataPtr(set))
            XSharedData_release((XSharedData*)XContainerDataPtr(set), XContainer_memory(set));
        XContainerSetDataPtr(set, newShared);
    }
    else {
        if (XContainerDataPtr(set))
            XContainer_free(set, XContainerDataPtr(set));
        XContainerDataPtr(set) = newBuckets;
    }
    XContainerCapacity(set) = new_capacity;
    return true;
}

bool VXSet_insert(XHashSet* this_set, const void* key, XCDataCreatMethod dataCreatMethod)
{
    if (!VXHashSetDetachIfNeeded(this_set)) return false;

    // 初始分配
    if (XContainerIsCow(this_set)) {
        if (!(XSharedData*)XContainerDataPtr(this_set)) {
            size_t size = DEFAULT_CAPACITY * sizeof(XRBTreeNode*);
            XSharedData* sd = XSharedData_create_ex(NULL, size, XContainer_memory(this_set));
            if (!sd) return false;
            XMemset(sd->data, 0, size);
            XContainerSetDataPtr(this_set, sd);
            XContainerCapacity(this_set) = DEFAULT_CAPACITY;
        }
    }
    else {
        if (!XContainerDataPtr(this_set)) {
            size_t size = DEFAULT_CAPACITY * sizeof(XRBTreeNode*);
            void* buckets = XContainer_malloc(this_set, size);
            if (!buckets) return false;
            XMemset(buckets, 0, size);
            XContainerDataPtr(this_set) = buckets;
            XContainerCapacity(this_set) = DEFAULT_CAPACITY;
        }
    }

    if ((double)XContainerSize(this_set) / XContainerCapacity(this_set) >= DEFAULT_LOAD_FACTOR) {
        size_t new_cap = XContainerCapacity(this_set) * 2;
        if (!XHashSet_resize(this_set, new_cap))
            return false;
    }

    size_t index = this_set->m_hash(key, XContainerTypeSize(this_set)) % XContainerCapacity(this_set);
    XRBTreeNode** buckets = XHashSet_Buckets(this_set);
    if (!buckets) return false;
    XRBTreeNode** root_ptr = &buckets[index];

    XRBTreeNode* current = XRBTree_findNode(*root_ptr, XContainerCompare(this_set), XCompareRuleOne_XSet, key);
    if (current == NULL) {
        if (dataCreatMethod) {
            void* temp = XContainer_calloc(this_set, 1, XContainerTypeSize(this_set));
            if (!temp) return false;
            dataCreatMethod(temp, key);
            /* 先以浅拷贝位入节点参与比较插入：XRBTree_insertNode 失败时库内直接
               XTreeNode_delete 裸释放节点、不调元素析构，若深拷贝已入节点，其
               持有资源将随节点一起丢失，故深拷贝推迟到插入成功后进行 */
            XRBTreeNode* insertNode = XRBTree_create_ex((const char*)temp,
                XContainerTypeSize(this_set), XContainer_memory(this_set));
            if (!insertNode) {
                XHashSet_deinit_data(this_set, temp);
                XContainer_free(this_set, temp);
                return false;
            }
            XRBTreeNode* inserted = XRBTree_insertNode(root_ptr, XContainerCompare(this_set),
                XCompareRuleTwo_XSet, insertNode, XContainer_memory(this_set));
            if (!inserted) {
                /* 失败节点已由库内释放且仅持浅拷贝位；temp 的持有资源在本处析构 */
                XHashSet_deinit_data(this_set, temp);
                XContainer_free(this_set, temp);
                return false;
            }
            if (XContainerDataCopyMethod(this_set)) {
                /* 插入成功后再深拷贝：节点负载先清零，恢复拷贝方法要求的
                   “新建节点”初值（与创建节点时的 memset 0 等价） */
                XMemset(XBTreeNode_GetDataPtr(insertNode), 0, XContainerTypeSize(this_set));
                XHashSet_copy_data_to_node(this_set, temp, insertNode);
            }
            XHashSet_release_data_after_copy(this_set, temp);
            XContainer_free(this_set, temp);
        }
        else {
            XRBTreeNode* insertNode = XRBTree_create_ex((const char*)key,
                XContainerTypeSize(this_set), XContainer_memory(this_set));
            if (!insertNode) return false;
            if (!XRBTree_insertNode(root_ptr, XContainerCompare(this_set),
                XCompareRuleTwo_XSet, insertNode, XContainer_memory(this_set)))
                return false;
        }
        ++XContainerSize(this_set);
    }
    return true;
}

void VXSet_erase(XHashSet* this_set, const XHashSet_iterator* it, XHashSet_iterator* next)
{
    if (XHashSet_iterator_isEnd(it)) {
        if (next) *next = XHashSet_end(this_set);
        return;
    }
    if (!VXHashSetDetachIfNeeded(this_set)) {
        if (next) *next = XHashSet_end(this_set);
        return;
    }

    XHashSet_iterator next_it = *it;
    XHashSet_iterator_add(this_set, &next_it);

    XRBTreeNode* current_node = (XRBTreeNode*)it->node;
    if (!current_node) {
        if (next) *next = next_it;
        return;
    }

    XRBTreeNode** buckets = XHashSet_Buckets(this_set);
    if (!buckets) {
        if (next) *next = XHashSet_end(this_set);
        return;
    }
    XRBTreeNode** root_ptr = &buckets[it->index];
    XRBTreeNode* removeNode = XRBTree_removeNode(root_ptr, current_node,
        XContainerTypeSize(this_set), XContainer_memory(this_set));
    if (removeNode) {
        XSet_deleteNodeData(XBTreeNode_GetDataPtr(removeNode), this_set);
        XRBTreeNode_delete((XTreeNode*)removeNode, XContainer_memory(this_set));
        --XContainerSize(this_set);
    }
    if (next) *next = next_it;
}

bool VXSet_remove(XHashSet* this_set, const void* key)
{
    if (XSetBase_isEmpty_base(this_set)) return false;
    if (!VXHashSetDetachIfNeeded(this_set)) return false;

    size_t index = this_set->m_hash(key, XContainerTypeSize(this_set)) % XContainerCapacity(this_set);
    XRBTreeNode** buckets = XHashSet_Buckets(this_set);
    if (!buckets) return false;
    XRBTreeNode** root_ptr = &buckets[index];
    XRBTreeNode* removeNode = XRBTree_remove(root_ptr, XContainerCompare(this_set),
        XCompareRuleOne_XSet, key, XContainerTypeSize(this_set), XContainer_memory(this_set));
    if (removeNode) {
        XSet_deleteNodeData(XBTreeNode_GetDataPtr(removeNode), this_set);
        XRBTreeNode_delete((XTreeNode*)removeNode, XContainer_memory(this_set));
        --XContainerSize(this_set);
        return true;
    }
    return false;
}

bool VXSet_find(XHashSet* this_set, const void* key, XHashSet_iterator* it)
{
    if (XSetBase_isEmpty_base(this_set)) {
        if (it) *it = XHashSet_end(this_set);
        return false;
    }
    size_t index = this_set->m_hash(key, XContainerTypeSize(this_set)) % XContainerCapacity(this_set);
    XRBTreeNode** buckets = XHashSet_Buckets(this_set);
    if (!buckets) {
        if (it) *it = XHashSet_end(this_set);
        return false;
    }
    XRBTreeNode* node = XRBTree_findNode(buckets[index], XContainerCompare(this_set), XCompareRuleOne_XSet, key);
    if (node == NULL) {
        if (it) *it = XHashSet_end(this_set);
        return false;
    }
    if (it) {
        it->node = node;
        it->index = index;
    }
    return true;
}

void VXSet_clear(XHashSet* this_set)
{
    if (XHashSet_isEmpty_base(this_set)) return;
    if (XContainerIsCow(this_set) && (XSharedData*)XContainerDataPtr(this_set) && XSharedData_isShared((XSharedData*)XContainerDataPtr(this_set))) {
        XSharedData_release((XSharedData*)XContainerDataPtr(this_set),
            XContainer_memory(this_set));
        XContainerSetDataPtr(this_set, NULL);
        XContainerCapacity(this_set) = 0;
        XContainerSize(this_set) = 0;
        return;
    }
    XRBTreeNode** buckets = XHashSet_Buckets(this_set);
    if (!buckets) return;
    size_t cap = XContainerCapacity(this_set);
    for (size_t i = 0; i < cap; i++) {
        if (buckets[i])
            XTreeNode_deleteTree(buckets[i], XTreeNode_delete, XSet_deleteNodeData, this_set, XContainer_memory(this_set));
    }
    if (XContainerIsCow(this_set)) {
        if ((XSharedData*)XContainerDataPtr(this_set))
            XMemset(XContainerSharedDataPtr(this_set), 0, cap * sizeof(XRBTreeNode*));
    }
    else {
        if (XContainerDataPtr(this_set))
            XMemset(XContainerDataPtr(this_set), 0, cap * sizeof(XRBTreeNode*));
    }
    XContainerSize(this_set) = 0;
}

void VXClass_copy(XHashSet* object, const XHashSet* src)
{
    if (!object || !src) return;
    bool target_uninitialized = XClassIsVtableNull(object);
    if (target_uninitialized) {
        XHashSet_init(object, XContainerTypeSize(src), src->m_hash, XContainerCompare(src), XContainerIsCow(src));
        Class_Memory(object) = Class_Memory(src);
    }
    else if (XContainerIsCow(src) &&
        XContainer_memory(object) != XContainer_memory(src)) {
        return;
    }
    else {
        if (XContainerIsCow(object)) {
            if ((XSharedData*)XContainerDataPtr(object))
                XSharedData_release_with((XSharedData*)XContainerDataPtr(object),
                    VXHashSetDataDelete, object, XContainer_memory(object));
        }
        else {
            XRBTreeNode** buckets = (XRBTreeNode**)XContainerDataPtr(object);
            if (buckets) {
                size_t cap = XContainerCapacity(object);
                for (size_t i = 0; i < cap; i++) {
                    if (buckets[i])
                        XTreeNode_deleteTree(buckets[i], XTreeNode_delete, XSet_deleteNodeData, object, XContainer_memory(object));
                }
                        XContainer_free(object, buckets);
            }
            XContainerDataPtr(object) = NULL;
        }
    }

    XContainerSetDataCopyMethod(object, XContainerDataCopyMethod(src));
    XContainerSetDataMoveMethod(object, XContainerDataMoveMethod(src));
    XContainerSetDataDeinitMethod(object, XContainerDataDeinitMethod(src));

    /* 统一 COW 模式：新数据按源的模式写入，必须与目标的 m_useCow 一致，
       否则非 COW 目标接管 XSharedData 后会按裸桶数组释放（引用计数永不归还、
       src 侧悬垂），COW 目标写入裸桶数组后按共享块释放同样错乱。 */
    XContainerIsCow(object) = XContainerIsCow(src);

    if (XContainerIsCow(src)) {
        XContainerSetDataPtr(object, (XSharedData*)XContainerDataPtr(src));
        if ((XSharedData*)XContainerDataPtr(object))
            XSharedData_addRef((XSharedData*)XContainerDataPtr(object));
    }
    else {
        XRBTreeNode** srcBuckets = (XRBTreeNode**)XContainerDataPtr(src);
        size_t cap = XContainerCapacity(src);
        size_t typeSize = XContainerTypeSize(src);
        XRBTreeNode** newBuckets = (XRBTreeNode**)XContainer_malloc(object, cap * sizeof(XRBTreeNode*));
        if (!newBuckets) return;
        XMemset(newBuckets, 0, cap * sizeof(XRBTreeNode*));
        for (size_t i = 0; i < cap; i++) {
            if (srcBuckets[i]) {
                XVector* nodes = XVector_create_ex(XContainer_memory_type(object), sizeof(XRBTreeNode*), true);
                if (!nodes) {
                    /* 级联销毁已挂入新桶的节点树（含深拷贝数据）后再释放桶数组 */
                    for (size_t k = 0; k < cap; k++) {
                        if (newBuckets[k])
                            XTreeNode_deleteTree(newBuckets[k], XTreeNode_delete, XSet_deleteNodeData, object, XContainer_memory(object));
                    }
                    XContainer_free(object, newBuckets);
                    return;
                }
                XBTree_TraversingToXVector(srcBuckets[i], XBTreePreorder, nodes);
                for (size_t j = 0; j < XVector_size_base(nodes); j++) {
                    XRBTreeNode* oldNode = ((XRBTreeNode**)XContainerSharedDataPtr(nodes))[j];
                    void* oldKey = XBTreeNode_GetDataPtr(oldNode);
                    XRBTreeNode* newNode = XRBTree_create_ex(NULL, typeSize, XContainer_memory(object));
                    if (!newNode) {
                        XClassDelete(nodes);
                        /* 级联销毁已挂入新桶的节点树（含深拷贝数据）后再释放桶数组 */
                        for (size_t k = 0; k < cap; k++) {
                            if (newBuckets[k])
                                XTreeNode_deleteTree(newBuckets[k], XTreeNode_delete, XSet_deleteNodeData, object, XContainer_memory(object));
                        }
                        XContainer_free(object, newBuckets);
                        return;
                    }
                    void* newKey = XBTreeNode_GetDataPtr(newNode);
                    if (XContainerDataCopyMethod(object))
                        XContainerDataCopyMethod(object)(newKey, oldKey);
                    else
                        XMemcpy(newKey, oldKey, typeSize);
                    XRBTree_SetRed(newNode);
                    XMemset(XTreeNode_GetNodes(newNode), 0, sizeof(XTreeNode*) * ((XTreeNode*)newNode)->m_nodeCount);
                    ((XTreeNode*)newNode)->m_parentNode = NULL;
                    XRBTree_insertNode(&newBuckets[i], XContainerCompare(object), XCompareRuleTwo_XSet, newNode, XContainer_memory(object));
                }
                XClassDelete(nodes);
            }
        }
        XContainerDataPtr(object) = newBuckets;
        XContainerSize(object) = XContainerSize(src);
        XContainerCapacity(object) = cap;
    }
}

void VXClass_move(XHashSet* object, XHashSet* src)
{
    XMemory* source_memory = Class_Memory(src);
    // 如果目标未初始化，先初始化（模式与源相同）
    if (XClassIsVtableNull(object)) {
        XHashSet_init(object, XContainerTypeSize(src), src->m_hash, XContainerCompare(src), XContainerIsCow(src));
    }
    else {
        // 释放目标原有资源
        if (XContainerIsCow(object)) {
            if ((XSharedData*)XContainerDataPtr(object))
                XSharedData_release_with((XSharedData*)XContainerDataPtr(object),
                    VXHashSetDataDelete, object, XContainer_memory(object));
        }
        else {
            XRBTreeNode** buckets = (XRBTreeNode**)XContainerDataPtr(object);
            if (buckets) {
                size_t cap = XContainerCapacity(object);
                for (size_t i = 0; i < cap; i++) {
                    if (buckets[i])
                        XTreeNode_deleteTree(buckets[i], XTreeNode_delete, XSet_deleteNodeData, object, XContainer_memory(object));
                }
                        XContainer_free(object, buckets);
            }
            XContainerDataPtr(object) = NULL;
        }
        // 清空目标的大小和容量，准备交换
        XContainerSize(object) = 0;
        XContainerCapacity(object) = 0;
    }

    // 交换目标与源的所有成员（跳过 XClass 部分，包括 m_data/m_useCow/m_capacity/m_size/m_hash 等）
    XMemory_swap((XClass*)object + 1, (XClass*)src + 1, sizeof(XHashSet) - sizeof(XClass));
    Class_Memory(object) = source_memory;
}

void VXSet_deinit(XHashSet* this_set)
{
    if (XContainerIsCow(this_set)) {
        if ((XSharedData*)XContainerDataPtr(this_set))
            XSharedData_release_with((XSharedData*)XContainerDataPtr(this_set),
                VXHashSetDataDelete, this_set, XContainer_memory(this_set));
    }
    else {
        XRBTreeNode** buckets = (XRBTreeNode**)XContainerDataPtr(this_set);
        if (buckets) {
            size_t cap = XContainerCapacity(this_set);
            for (size_t i = 0; i < cap; i++) {
                if (buckets[i])
                    XTreeNode_deleteTree(buckets[i], XTreeNode_delete, XSet_deleteNodeData, this_set, XContainer_memory(this_set));
            }
            XContainer_free(this_set, buckets);
        }
        XContainerDataPtr(this_set) = NULL;
    }
    XContainerSize(this_set) = 0;
    XContainerCapacity(this_set) = 0;
}

XVector* VXSetBase_keys(const XSetBase* this_set)
{
    XVector* v = XVector_create_ex(XContainer_memory_type(this_set), XContainerTypeSize(this_set), true);
    for_each_iterator(this_set, XHashSet, it) {
        XVector_push_back_1_base(v, XHashSet_iterator_data(&it));
    }
    return v;
}

XHashSet* XHashSet_create_ex(XMemoryType memory, const size_t keyTypeSize, XHashFunc hash, XCompare compare, bool useCow)
{
    if (keyTypeSize == 0 || hash == NULL || compare == NULL) return NULL;
    XHashSet* set = XMemory_malloc(sizeof(XHashSet), memory);
    if (!set) return NULL;
    XHashSet_init(set, keyTypeSize, hash, compare, useCow);
    Set_Class_Memory(set, memory); Set_Class_IsHeap(set, true);
    return set;
}

void XHashSet_init(XHashSet* this_set, const size_t keyTypeSize, XHashFunc hash, XCompare compare, bool useCow)
{
    if (!this_set) return;
    XSetBase_init(&this_set->m_class, keyTypeSize, compare, useCow);
    XClassSetVtable(this_set, XHashSet);
    this_set->m_hash = hash;
    XContainerDataPtr(this_set) = NULL;  // 初始化为空，首次插入时会分配
}

/* ============================== Qt 6.8 命名对齐: reserve/squeeze ============================== */

bool XHashSet_reserve_base(XHashSet* this_set, size_t size)
{
    if (!this_set) return false;
    // 期望桶数 = ceil(size / DEFAULT_LOAD_FACTOR)，保证插入 size 个元素不会立即触发再次扩容
    size_t need = (size_t)((double)size / (double)DEFAULT_LOAD_FACTOR) + 1;
    if (need < DEFAULT_CAPACITY) need = DEFAULT_CAPACITY;
    size_t cur = XContainerCapacity(this_set);
    if (need <= cur) return true;  // 已满足需求，不缩小
    // 桶数上取到 2 的幂（与内部 *2 扩容序列对齐，避免下一次插入立即再次 resize）
    size_t pow2 = DEFAULT_CAPACITY;
    while (pow2 < need) pow2 <<= 1;
    // 首次插入前桶尚未分配：需先分配再 resize
    if (cur == 0) {
        if (XContainerIsCow(this_set)) {
            XSharedData* sd = XSharedData_create_ex(NULL, DEFAULT_CAPACITY * sizeof(XRBTreeNode*), XContainer_memory(this_set));
            if (!sd) return false;
            XMemset(sd->data, 0, DEFAULT_CAPACITY * sizeof(XRBTreeNode*));
            XContainerSetDataPtr(this_set, sd);
        } else {
            void* p = XContainer_malloc(this_set, DEFAULT_CAPACITY * sizeof(XRBTreeNode*));
            if (!p) return false;
            XMemset(p, 0, DEFAULT_CAPACITY * sizeof(XRBTreeNode*));
            XContainerDataPtr(this_set) = p;
        }
        XContainerCapacity(this_set) = DEFAULT_CAPACITY;
    }
    return XHashSet_resize(this_set, pow2);
}

void XHashSet_squeeze_base(XHashSet* this_set)
{
    if (!this_set) return;
    size_t cur = XContainerCapacity(this_set);
    if (cur <= DEFAULT_CAPACITY) return;
    size_t sz = XContainerSize(this_set);
    // 目标 = 满足元素个数所需的最小 2 的幂桶数（不低于 DEFAULT_CAPACITY）
    size_t need = (size_t)((double)sz / (double)DEFAULT_LOAD_FACTOR) + 1;
    if (need < DEFAULT_CAPACITY) need = DEFAULT_CAPACITY;
    size_t pow2 = DEFAULT_CAPACITY;
    while (pow2 < need) pow2 <<= 1;
    if (pow2 >= cur) return;  // 已经是最紧凑规格
    (void)XHashSet_resize(this_set, pow2);
}

#endif
