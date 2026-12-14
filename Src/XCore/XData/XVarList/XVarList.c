#include"XVarList.h"
#include<stdarg.h>
#include "XMemory.h"
#include<string.h>
#include "XPrintf.h"   /* printf 直出改经 XPrintf（输出重定向栈，约束文档时间/依赖规则） */
#include"XMultiPool.h"
#include"XVtable.h"
void XVarList_delete(XVarList* list)
{
    if (list)
    {
        if (list->argsDel)
            list->argsDel(list);
        if (list->m_free)
            list->m_free(list);
    }
}
XVarList* XVarList_create(uint8_t count, ...)
{
    if (count % 2 == 1)
    {
        return NULL;
    }
    va_list ap;       // 声明参数指针
    va_start(ap, count);  // 初始化 ap，指向第一个可变参数
    size_t sumTypeSize = 0;
    for (int i = 0; i < count; i++) 
    {
        if(i%2==0)
            sumTypeSize += va_arg(ap, int);
        else 
            va_arg(ap, void*);
        //XPrintf("%d\t", va_arg(ap, int));  // 获取 int 类型参数，累加
    }
    va_end(ap);  // 结束访问
    XVarList* list = NULL;
    if (XMultiPool_global())
    {
        list= XMultiPool_global_malloc(ALIGN_UP(sumTypeSize + sizeof(XVarList), sizeof(void*)));
        if(list)
            list->m_free = XMultiPool_global_free;
    }
    if (!list)
    {
        list = XMalloc_System(ALIGN_UP(sumTypeSize + sizeof(XVarList), sizeof(void*)));
        if (!list)return NULL;
        list->m_free = XFree_System;
    }
    if (!list)return NULL;

    XVarList_setArgsDel(list,NULL);
    list->m_size = sumTypeSize;
    XVarList_start(list);//指向开头
    uint8_t* ptr = *((uint8_t**)list);
    size_t typeSize = 0;
    va_start(ap, count);  // 初始化 ap，指向第一个可变参数
    for (int i = 0; i < count; i++)
    {
        if (i % 2 == 1)
        {
            //data= va_arg(ap, void*);
            XMemcpy(ptr, va_arg(ap, void*),typeSize);
            ptr += typeSize;
        }
        else
        {
            typeSize=va_arg(ap,int);
        }
    }
    va_end(ap);  // 结束访问
	return list;
}

XVarList* XVarList_create_copy(const XVarList* other)
{
    if (!other)
        return NULL;

    XVarList* list = XMalloc_System(ALIGN_UP(other->m_size + sizeof(XVarList), sizeof(void*)));
    if (!list)
        return NULL;

    list->m_free = XFree_System;
    list->argsDel = NULL;
    list->m_size = other->m_size;
    XMemcpy(list->data, other->data, other->m_size);
    XVarList_start(list);
    return list;
}
