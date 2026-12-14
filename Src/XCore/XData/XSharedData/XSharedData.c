/**
 * @file XSharedData.c
 * @brief 隐式共享（Copy-On-Write）数据块实现
 */
#include "XSharedData.h"
#include "XMemory.h"
#include <string.h>
#include "XClassConfig.h"
#include "XVtable.h"
XSharedData* XSharedData_create(void* dataPtr, size_t  dataSize)
{
    return XSharedData_create_ex(dataPtr, dataSize,
        XMemory_method(XCLASS_DEFAULT_MEMORY_TYPE));
}

XSharedData* XSharedData_create_ex(void* dataPtr, size_t dataSize, XMemory* memory)
{
    if (!memory)
        memory = XMemory_method(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!memory || !memory->malloc)
        return NULL;

    XSharedData* sd = (XSharedData*)memory->malloc(
        ALIGN_UP(sizeof(XSharedData) + dataSize, sizeof(void*)));
    if (sd) 
    {
        XAtomic_store_int32(&sd->refCount, 1, XAtomic_MemoryOrder_Relaxed);
        if (dataPtr)
            XMemcpy(sd->data, dataPtr, dataSize);
        else
            XMemset(sd->data,0, dataSize);
    }
    return sd;
}

void XSharedData_addRef(XSharedData* sd)
{
    if (sd)
        XAtomic_fetch_add_int32(&sd->refCount, 1, XAtomic_MemoryOrder_Relaxed);
}

bool XSharedData_release(XSharedData* sd, XMemory* memory)
{
    if (!sd) return false;
    int32_t old = XAtomic_fetch_sub_int32(&sd->refCount, 1, XAtomic_MemoryOrder_Relaxed);
    if (old <= 1) {
        if (!memory)
            memory = XMemory_method(XCLASS_DEFAULT_MEMORY_TYPE);
        if (memory && memory->free)
            memory->free(sd);
        else
            XFree_System(sd);
        return true;
    }
    return false;
}

bool XSharedData_release_with(XSharedData* sd, void (*dataDeleter)(void* data, void* arg),
	void* arg, XMemory* memory)
{
    if (!sd) return false;
    int32_t old = XAtomic_fetch_sub_int32(&sd->refCount, 1, XAtomic_MemoryOrder_Relaxed);
    if (old <= 1) {
        if (dataDeleter && sd->data)
            dataDeleter(sd->data,arg);
        if (!memory)
            memory = XMemory_method(XCLASS_DEFAULT_MEMORY_TYPE);
        if (memory && memory->free)
            memory->free(sd);
        else
            XFree_System(sd);
        return true;
    }
    return false;
}

bool XSharedData_isShared(const XSharedData* sd)
{
    if (!sd) return false;
    return XAtomic_load_int32(&sd->refCount, XAtomic_MemoryOrder_Relaxed) > 1;
}

int32_t XSharedData_refCount(const XSharedData* sd)
{
    if (!sd) return 0;
    return XAtomic_load_int32(&sd->refCount, XAtomic_MemoryOrder_Relaxed);
}
