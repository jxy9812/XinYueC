#include "XPrintf.h"
#include "XBalancedBinaryTree.h"
#include "XMemory.h"
#include "XContainer.h"
#include "XStack.h"
#include <string.h>
size_t XBBTreeNode_typeSize()
{
	return sizeof(XBBTreeNode)-sizeof(XBTreeNode) + XBTreeNode_typeSize();
}
XBBTreeNode* XBBTree_create(const char* pvData, const size_t TypeSize)
{
	return XBBTree_create_ex(pvData, TypeSize,
		XMemory_method(XCLASS_DEFAULT_MEMORY_TYPE));
}

XBBTreeNode* XBBTree_create_ex(const char* pvData, const size_t TypeSize, XMemory* memory)
{
	//分配 [结构体][孩子指针槽][用户数据] 连续内存，与 XRBTree_create 保持一致
	//原先仅分配 sizeof(XBBTreeNode)（无孩子指针槽与数据空间），XTreeNode_init 的 memset/memcpy 会越界写
	if (!memory)
		memory = XMemory_method(XCLASS_DEFAULT_MEMORY_TYPE);
	XBBTreeNode* nodes = memory && memory->malloc
		? (XBBTreeNode*)memory->malloc(XBBTreeNode_typeSize() + TypeSize) : NULL;
	if (nodes == NULL)
		return NULL;
	XBTreeNode_init(nodes, XBBTreeNode_typeSize(), pvData, TypeSize);
	nodes->maxLayer = 1;
	return nodes;
}

/*                                                  删除函数                                                       */
//删除的是叶子节点
static void leaf_erase(XBBTreeNode** this_root, XBBTreeNode* eraseNode, XMemory* memory)
{

	if (XBTreeNode_GetParent(eraseNode) == NULL)//是叶子也是根
	{
		XTreeNode_delete(eraseNode, memory);
		*this_root = NULL;
		return;
	}
	XBBTreeNode* temp = XBTreeNode_GetParent(eraseNode);

	XBBTreeNode** parent = XTreeNode_childrenParent_ref(eraseNode);
	if (parent)
		*parent = NULL;
	XTreeNode_delete(eraseNode, memory);
	XBBTree_SetLayerNumberAll(this_root, temp);
}
//删除的是只有一个孩子
static void OneChild_erase(XBBTreeNode** this_root, XBBTreeNode* eraseNode, XMemory* memory)
{
	XBBTreeNode* ChildNode = NULL;//孩子节点
	XBBTreeNode* eraseLeft = XBTreeNode_GetLChild(eraseNode);
	XBBTreeNode* eraseRight = XBTreeNode_GetRChild(eraseNode);
	if (eraseLeft != NULL)
		ChildNode = eraseLeft;
	if (eraseRight != NULL)
		ChildNode = eraseRight;

	if (eraseNode == *this_root)//也是根
	{
		XBBTreeNode** parent = XTreeNode_childrenParent_ref(eraseNode);
		if (parent)
			*parent = NULL;
		XTreeNode_delete(eraseNode, memory);
		*this_root = ChildNode;
		return;
	}
	XBBTreeNode* currentParent = XBTreeNode_GetParent(eraseNode);//要删除节点的父节点
	XBBTreeNode** temp = XTreeNode_childrenParent_ref(eraseNode);

	XBBTreeNode** parent = XTreeNode_childrenParent_ref(eraseNode);
	if (parent)
		*parent = NULL;
	XTreeNode_delete(eraseNode, memory);
	*temp = ChildNode;//将父节点的指针指向新的孩子;
	XBTreeNode_GetParent(ChildNode) = currentParent;//孩子的指针也指向新的父节点
	XBBTree_SetLayerNumberAll(this_root, currentParent);
}
//删除的是有两个孩子
static void TwoChild_erase(XBBTreeNode** this_root, XBBTreeNode* eraseNode, size_t dataSize, XMemory* memory)
{
	XBBTreeNode* LeftChildNode = XBTreeNode_GetLChild(eraseNode);//左孩子节点
	XBBTreeNode* rightChildNode = XBTreeNode_GetRChild(eraseNode);//右孩子节点
	XBBTreeNode* preCursor = LeftChildNode;
	XBBTreeNode* LPparent = eraseNode;


	if (XBTreeNode_GetRChild(preCursor) == NULL)//LeftChildNode的孩子不存在右子树的情况
	{
		//size_t dataSize = ((XTreeNode*)eraseNode)->dataSize;
		//XFree_System(XTreeNode_GetDataPtr(eraseNode));//释放其数据
		//与左子树数据交换
		//XTreeNode_SetDataPtr(eraseNode, XTreeNode_GetDataPtr(preCursor));
		//XTreeNode_SetDataPtr(preCursor,NULL);
		XMemcpy(XTreeNode_GetDataPtr(eraseNode), XTreeNode_GetDataPtr(preCursor), dataSize);

		XBBTreeNode* freeNode = preCursor;
		preCursor = XBTreeNode_GetLChild(preCursor);//左子树的左子树
		XTreeNode_delete(freeNode, memory);
		XBTreeNode_SetLChild(LPparent, preCursor);//开始建立新的父子关系
		if (preCursor != NULL)
			XBTreeNode_SetParent(preCursor, LPparent);
	}
	else
	{
		while (XBTreeNode_GetRChild(preCursor) != NULL)//向右边找
		{
			preCursor = XBTreeNode_GetRChild(preCursor);
		}
		//XFree_System(XTreeNode_GetDataPtr(eraseNode));//释放其数据
		//与左子树数据交换
		//size_t dataSize = ((XTreeNode*)eraseNode)->dataSize;
		if (dataSize > 0)
		{
			//char* tempBuffer = XMalloc_System(dataSize); //创建临时缓冲区
			//memcpy(tempBuffer, XTreeNode_GetDataPtr(eraseNode), dataSize);
			XMemcpy(XTreeNode_GetDataPtr(eraseNode), XTreeNode_GetDataPtr(preCursor), dataSize);
			//memcpy(XTreeNode_GetDataPtr(LPreplace), tempBuffer, dataSize);
			//XFree_System(dataSize);
		}
		//XTreeNode_SetDataPtr(eraseNode, XTreeNode_GetDataPtr(preCursor));
		//XTreeNode_SetDataPtr(preCursor,NULL);

		LPparent = XBTreeNode_GetParent(preCursor);
		XBBTreeNode* freeNode = preCursor;
		preCursor = XBTreeNode_GetLChild(preCursor);//左子树的左子树
		XTreeNode_delete(freeNode, memory);
		XBTreeNode_SetRChild(LPparent, preCursor);//开始建立新的父子关系
		if (preCursor != NULL)
			XBTreeNode_SetParent(preCursor, LPparent);
	}

	XBBTree_SetLayerNumberAll(this_root, LPparent);

}

void* XBBTree_erase(XBBTreeNode** this_root, XCompare compare, XCompareRuleOne Rule, const void* pvData, size_t dataSize, XMemory* memory)
{
	if (ISNULL(this_root, ""))
		return NULL;
	XBBTreeNode* findRet = XBBTree_findNode(*this_root, compare, Rule, pvData);
	if (findRet == NULL)
		return NULL;//要删除的节点没找到
	size_t count = 0;
	if (XBTreeNode_GetLChild(findRet) != NULL)
		++count;
	if (XBTreeNode_GetRChild(findRet) != NULL)
		++count;
	if (count == 0)//叶子
		leaf_erase(this_root, findRet, memory);
	if (count == 1)//一个孩子
		OneChild_erase(this_root, findRet, memory);
	if (count == 2)//两个孩子
		TwoChild_erase(this_root, findRet,dataSize, memory);
	return NULL;
}
XBBTreeNode* XBBTree_findNode(XBBTreeNode* this_root, XCompare compare, XCompareRuleOne rule, void* pvData)
{
	if (this_root == NULL)//树是空的
		return NULL;
	XBBTreeNode* CurNode = this_root;//当前节点指针
	while (CurNode != NULL)
	{
		if (rule(compare, XTreeNode_GetDataPtr(CurNode), pvData)==XCompare_Equality)
		{
			return CurNode;
		}
		else if (rule(compare, XTreeNode_GetDataPtr(CurNode), pvData)==XCompare_Less)
		{
			CurNode = XBTreeNode_GetRChild(CurNode);
		}
		else
		{
			CurNode = XBTreeNode_GetLChild(CurNode);
		}
	}
	return NULL;
}
/*                                              插入                                           */
bool XBBTree_insertAlign(XBBTreeNode** this_root, XBBTreeNode* insertNode, XCompare compare, XCompareRuleTwo lessRule, const void* pvData, const size_t dataSize, XMemory* memory)
{
	//if (!XBTree_insertData(insertNode, pvData, 0))//插入数据

	if (pvData&&!XTreeNode_setData(insertNode,pvData, dataSize))
	{
		XTreeNode_delete(insertNode, memory);//插入失败释放创建的节点
		return false;
	}
	/* [残留链接清扫 2026-10-25] 入树前必须清空 insertNode 的父/子三指针。
	 * 下方空树分支不做链接直接返回，非空分支也要走到叶位才清孩子——
	 * 带残留指针入树的节点（定时器组会把脱离的周期节点重插回树）会在
	 * 树外还挂着一圈父子关系：重插首颗恰逢空树时，其过期链表残留的
	 * RChild 指向下一颗待重插节点，后者插入时顺着残留指针游走即自成环，
	 * insertAdjust 红红修复沿环走不出去（安卓真机 SpinLL 永旋实证），
	 * 删除路径则在脏父链上解引用空指针（SIGSEGV 同根）。 */
	XBTreeNode_SetParent(insertNode, NULL);
	XBTreeNode_SetLChild(insertNode, NULL);
	XBTreeNode_SetRChild(insertNode, NULL);
	if (this_root == NULL || *this_root == NULL)//如果没有根节点或根为空
	{
		return true;
	}
	//开始遍历,插入节点
	XBBTreeNode* currentNode = *this_root;

	while (currentNode != NULL)
	{
		//满足小于往左边放
		if (lessRule(compare, XTreeNode_GetDataPtr(insertNode), XTreeNode_GetDataPtr(currentNode))== XCompare_Less)
			//if (less(insertNode->XBTNode.data, currentNode->XBTNode.data))
		{
			XTreeNode** ppLChild = XTreeNode_child_ref(currentNode, XBTreeLChild);
			if (*ppLChild == NULL)//建立关系
			{
				*ppLChild = insertNode;
				XBTreeNode_SetParent(insertNode, currentNode);
				XBTreeNode_SetLChild(insertNode, NULL);
				XBTreeNode_SetRChild(insertNode, NULL);//清除残留子节点，防止形成环
				return true;
			}
			else
			{
				currentNode = *ppLChild;
			}
		}
		else//满足大于等于的情况
		{
			XTreeNode** ppRChild = XTreeNode_child_ref(currentNode, XBTreeRChild);
			if (*ppRChild == NULL)//建立关系
			{
				*ppRChild = insertNode;
				XBTreeNode_SetParent(insertNode, currentNode);
				XBTreeNode_SetLChild(insertNode, NULL);
				XBTreeNode_SetRChild(insertNode, NULL);//清除残留子节点，防止形成环
				return true;
			}
			else
			{
				currentNode = *ppRChild;
			}
		}
	}
	XTreeNode_delete(insertNode, memory);
	return false;
}
XBBTreeNode* XBBTree_insert(XBBTreeNode** this_root, XCompare compare, XCompareRuleTwo lessRule, const void* pvData, const size_t dataSize, XMemory* memory)
{
	if (ISNULL(compare, ""))
		return NULL;
	if (ISNULL(pvData, ""))
		return NULL;
	//创建一个新的节点
	XBBTreeNode* NewNode = XBBTree_create_ex(pvData, dataSize, memory);
	if (ISNULL(NewNode, ""))
		return NULL;
	bool flag = XBBTree_insertAlign(this_root, NewNode, compare, lessRule, pvData, dataSize, memory);
	if (!flag)
	{
		XPrintf("节点插入失败\n");
		return NULL;
	}
	XBBTree_SetLayerNumberAll(this_root, XBTreeNode_GetParent(NewNode));
	return NewNode;
}


const size_t XBBTree_GetLayerNumberThis(const XBBTreeNode* this_root)
{
	if (this_root != NULL)
		return this_root->maxLayer;
	return 0;
}
const size_t XBBTree_GetLayerNumberChild(const XBBTreeNode* this_root)
{
	size_t left = XBBTree_GetLayerNumberThis(XBTreeNode_GetLChild(this_root));
	size_t right = XBBTree_GetLayerNumberThis(XBTreeNode_GetRChild(this_root));
	return (left > right) ? left : right;
}
const size_t XBBTree_SetLayerNumberThis(XBBTreeNode* this_root)
{
	return this_root->maxLayer = 1 + XBBTree_GetLayerNumberChild(this_root);;
}
const size_t XBBTree_SetLayerNumberAll(XBBTreeNode** this_root, XBBTreeNode* currentNode)
{
	size_t count = 0;//向上调整一共经历了多少个节点
	//循环返回父节点设置层数
	while (currentNode != NULL)
	{
		currentNode->maxLayer = 1 + XBBTree_GetLayerNumberChild(currentNode);
		currentNode = XBBTree_Spin(this_root, currentNode);
		currentNode = XBTreeNode_GetParent(currentNode);
		++count;
	}
	return count;
}


//右旋
XBBTreeNode* XBBTree_SpinRR(XBBTreeNode** this_root, XBBTreeNode* nodes)
{
	XBBTreeNode* NewNode = XBTree_SpinRR(this_root, nodes);
	if (ISNULL(NewNode, ""))
		return NULL;
	XBBTree_SetLayerNumberThis(nodes);
	XBBTree_SetLayerNumberThis(NewNode);
	return NewNode;
}
//左旋
XBBTreeNode* XBBTree_SpinLL(XBBTreeNode** this_root, XBBTreeNode* nodes)
{
	XBBTreeNode* NewNode = XBTree_SpinLL(this_root, nodes);
	if (ISNULL(NewNode, ""))
		return NULL;
	XBBTree_SetLayerNumberThis(nodes);
	XBBTree_SetLayerNumberThis(NewNode);
	return NewNode;
}
//右左旋
XBBTreeNode* XBBTree_SpinRL(XBBTreeNode** this_root, XBBTreeNode* nodes)
{
	if (ISNULL(nodes, ""))
		return NULL;
	XBBTreeNode** ppThisRootRightChild = XTreeNode_child_ref(nodes, XBTreeRChild);
	/**ppThisRootRightChild = */XBBTree_SpinRR(this_root, *ppThisRootRightChild);
	return XBBTree_SpinLL(this_root, nodes);
}
//左右旋
XBBTreeNode* XBBTree_SpinLR(XBBTreeNode** this_root, XBBTreeNode* nodes)
{
	if (ISNULL(nodes, ""))
		return NULL;
	XBBTreeNode** ppThisRootLeftChild = XTreeNode_child_ref(nodes, XBTreeLChild);
	/**ppThisRootLeftChild =*/ XBBTree_SpinLL(this_root, *ppThisRootLeftChild);
	return XBBTree_SpinRR(this_root, nodes);
}

XBBTreeNode* XBBTree_Spin(XBBTreeNode** this_root, XBBTreeNode* nodes)
{
	if (ISNULL(nodes, ""))
		return NULL;
	size_t leftLayer = XBBTree_GetLayerNumberThis(XBTreeNode_GetLChild(nodes));
	size_t rightLayer = XBBTree_GetLayerNumberThis(XBTreeNode_GetRChild(nodes));
	XBBTreeNode* newNode = nodes;
	if (abs(leftLayer - rightLayer) > 1)
	{
		XBBTreeNode* centre = NULL;
		if (leftLayer > rightLayer)//左边比右边高度大于1(右旋/左右旋)
		{
			centre = XBTreeNode_GetLChild(nodes);
			size_t centreLeft = XBBTree_GetLayerNumberThis(XBTreeNode_GetLChild(centre));
			size_t centreRight = XBBTree_GetLayerNumberThis(XBTreeNode_GetRChild(centre));
			if (centreLeft > centreRight)//左大于右(右旋)
				newNode = XBBTree_SpinRR(this_root, nodes);
			else
				newNode = XBBTree_SpinLR(this_root, nodes);
		}
		else//左旋/右左旋
		{
			centre = XBTreeNode_GetRChild(nodes);
			size_t centreLeft = XBBTree_GetLayerNumberThis(XBTreeNode_GetLChild(centre));
			size_t centreRight = XBBTree_GetLayerNumberThis(XBTreeNode_GetRChild(centre));
			if (centreLeft < centreRight)//右大于左(左旋)
				newNode = XBBTree_SpinLL(this_root, nodes);
			else
				newNode = XBBTree_SpinRL(this_root, nodes);
		}

	}
	return newNode;
}
