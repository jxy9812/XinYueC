#include"XVtable.h"
#include"XContainer.h"
#include "XMemory.h"
#include"XClass.h"
#include<stdlib.h>
#include<string.h>
#define VECTORNUM 4//初始数组大小
//检测是否需要扩容
static void XVtableEnlargeCapacity(XVtable* this_vtable)
{
	if (ISNULL(this_vtable, "")|| this_vtable->m_isStack)
		return;
	if (this_vtable->m_capacity == 0)
	{
		this_vtable->m_data = XMalloc_System(sizeof(void*)* VECTORNUM);
		if (this_vtable->m_data == NULL)
		{
			XERROR_PRINTF("动态创建虚函数表失败\n");
			exit(-1);
		}
		else
		{
			this_vtable->m_capacity = VECTORNUM;
		}
	}
	else if (this_vtable->m_capacity == this_vtable->m_size)//空间已满需要扩容
	{
		/*if (ISNULL(!this_vtable->m_isStack, "栈上空间满了，无法自动扩容\n"))
			return;*/
		void* m_data = XRealloc_System(this_vtable->m_data, this_vtable->m_capacity * sizeof(void*) * 1.5);
		if (m_data == NULL)
		{
			XERROR_PRINTF("扩容失败虚函数失败\n");
			exit(-1);
		}
		else
		{
			this_vtable->m_data = m_data;
			this_vtable->m_capacity *= 1.5;
		}
	}
}
XVtable* XVtable_create()
{
	XVtable* this_vtable = XMalloc_System(sizeof(XVtable));
	XVtable_init(this_vtable);
	return this_vtable;
}

void XVtable_init_stack(XVtable* this_vtable, void** data, size_t size)
{
	if (ISNULL(this_vtable, ""))
		return;
	this_vtable->m_data = data;
	this_vtable->m_capacity = size;
	this_vtable->m_size = 0;
	this_vtable->m_parent = NULL;
#if XCLASS_VTABLE_NAME_ON
	this_vtable->m_name = NULL;
#endif
	this_vtable->m_isStack = true;
}

void XVtable_init(XVtable* this_vtable)
{
	if (ISNULL(this_vtable, ""))
		return;
	this_vtable->m_data = NULL;
	this_vtable->m_capacity = 0;
	this_vtable->m_size = 0;
	this_vtable->m_parent = NULL;
#if XCLASS_VTABLE_NAME_ON
	this_vtable->m_name = NULL;
#endif
	this_vtable->m_isStack = false;
	//XVtableEnlargeCapacity(this_vtable);
}

void XVtable_insert(XVtable* this_vtable, int64_t index, const void* func)
{
	if (ISNULL(this_vtable, "") || index < 0 || ISNULL(func, ""))
		return;
	void** ptr = this_vtable->m_data + index;
	size_t typeSize = sizeof(void*);
	if (!XVtable_empty(this_vtable) && ptr >= this_vtable->m_data && (index == 0 || ptr <= this_vtable->m_data + (index - 1)))
	{
		int64_t size = (char*)(&this_vtable->m_data[this_vtable->m_size - 1]) - (char*)ptr + typeSize;
		void* temp = XMalloc_System(size);
		XMemcpy(temp, ptr, size);
		int64_t sizen = ((char*)ptr - (char*)this_vtable->m_data) / typeSize;
		for (size_t i = 0; i < 1; i++)
		{
			XVtableEnlargeCapacity(this_vtable);
			XMemcpy(this_vtable->m_data + sizen, &func, typeSize);
			sizen++;
			this_vtable->m_size++;
		}
		XMemcpy(this_vtable->m_data + sizen, temp, size);
		XFree_System(temp);
	}
}

void XVtable_insert_array(XVtable* this_vtable, int64_t index, void* const* begin, size_t n)
{
	if (ISNULL(this_vtable, "") || index < 0 || ISNULL(begin, "") || n == 0)
		return;
	//XVtableEnlargeCapacity(this_vtable);
	void** ptr = this_vtable->m_data + index;
	size_t typeSize = sizeof(void*);
	if (!XVtable_empty(this_vtable) && ptr >= this_vtable->m_data && (index == 0 || ptr <= this_vtable->m_data + (index - 1)))
	{
		int64_t size = (char*)(&this_vtable->m_data[this_vtable->m_size-1]) - (char*)ptr + typeSize;
		void* temp = XMalloc_System(size);
		XMemcpy(temp, ptr, size);
		int64_t sizen = ((char*)ptr - (char*)this_vtable->m_data) / typeSize;
		for (size_t i = 0; i < n; i++)
		{
			XVtableEnlargeCapacity(this_vtable);
			XMemcpy(this_vtable->m_data + sizen, (char*)begin + i * typeSize, typeSize);
			sizen++;
			this_vtable->m_size++;
		}
		XMemcpy(this_vtable->m_data + sizen, temp, size);
		XFree_System(temp);
	}
	
}

void XVtable_append_array(XVtable* this_vtable, void* const* begin, size_t n)
{
	if (ISNULL(this_vtable, "") || ISNULL(begin, "") || n == 0)
		return;
	for (size_t i = 0; i < n; i++)
	{
		XVtable_push_back(this_vtable, begin[i]);
	}
}

void XVtable_append_vtable(XVtable* this_vtable, XVtable* table)
{
	if (ISNULL(this_vtable, "") || ISNULL(table, ""))
		return;
	/* 单继承语义：**首次**登记的父类即直接父类，后续追加不改写。
	 * 依据：所有 class_init 的形态都是 `XVTABLE_INIT_DEFAULT(本类)` +
	 * `XVTABLE_INHERIT_XCLASS(父类)` 一次；XJsonDocument/XDom 等手工建表
	 * 也是追加 XClass_class_init() 一次。重复追加属调用方异常，按首登
	 * 保留可查的父类，不影响槽位追加本身。 */
	if (!this_vtable->m_parent && this_vtable != table)
		this_vtable->m_parent = table;
	XVtable_append_array(this_vtable, table->m_data, table->m_size);
}

XVtable* XVtable_parent(XVtable* this_vtable)
{
	return this_vtable ? this_vtable->m_parent : NULL;
}

void XVtable_push_back(XVtable* this_vtable, const void* func)
{
	if (ISNULL(this_vtable, ""))
		return;
	XVtableEnlargeCapacity(this_vtable);
	/* [越界哨兵 2026-10-21] stack 模式容量定死=类枚举 END；INHERIT 追加
	 * 父槽超容量时此处原为静默越界写（毒化相邻类静态 vtable_data，呈现
	 * 为无关类虚调用 AV）。改为响亮报告并放弃写入，肇事类当场现形。 */
	if (this_vtable->m_isStack &&
	    this_vtable->m_size >= this_vtable->m_capacity)
	{
		XERROR_PRINTF("文件:%s 函数:%s 行号:%d vtable stack 槽位溢出：size=%d capacity=%d（类枚举 END 与实际追加槽数不一致，检查父类虚槽新增后子类头文件是否同步）\n",
			__FILE__, __func__, __LINE__,
			(int)this_vtable->m_size, (int)this_vtable->m_capacity);
		return;
	}
	char* ptr = (char*)this_vtable->m_data + this_vtable->m_size * sizeof(void*);
	XMemcpy(ptr, &func, sizeof(void*));
	++this_vtable->m_size;
}

void XVtable_pop_back(XVtable* this_vtable)
{
	if (XVtable_empty(this_vtable))
		return ;
	--this_vtable->m_size;
}

void XVtable_clear(XVtable* this_vtable)
{
	if (XVtable_empty(this_vtable))
		return;
	this_vtable->m_size = 0;
}

bool XVtable_empty(XVtable* this_vtable)
{
	if (ISNULL(this_vtable, ""))
		return true;
	return this_vtable->m_size==0;
}

size_t XVtable_size(XVtable* this_vtable)
{
	if (ISNULL(this_vtable, ""))
		return 0;
	return this_vtable->m_size;
}

void* XVtable_at(XVtable* this_vtable, size_t index)
{
	if (ISNULL(this_vtable, ""))
		return NULL;
	if (index + 1 > this_vtable->m_size)
	{
		return NULL;
	}
	return *(this_vtable->m_data + index);
}
