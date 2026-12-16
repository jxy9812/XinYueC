#include "XVariant.h"
#include "XMemory.h"
#include "XClass.h"
#include "XString.h"
#include "XAlgorithm.h" /* XSwap（防 C4013 隐式声明）。 */
#include <string.h>
#include <stdlib.h>


#define XVariant_DataPtr(Var)    (((XVariant*)Var)->m_data)
//#define XVariant_DataPtr(Var)  (&(((XVariant*)Var)->data))
#define XVariant_Data(Var,Type)   (*((Type*)XVariant_DataPtr(Var)))

#define TO_VALUE(var,t) \
switch (var->m_type)\
{\
case XVariantType_Uint8:	return (t)XVariant_Data(var, uint8_t);\
case XVariantType_Uint16:	return (t)XVariant_Data(var, uint16_t);\
case XVariantType_Uint32:	return (t)XVariant_Data(var, uint32_t);\
case XVariantType_Uint64:	return (t)XVariant_Data(var, uint64_t);\
case XVariantType_Int8:		return (t)XVariant_Data(var, int8_t);\
case XVariantType_Int16:	return (t)XVariant_Data(var, int16_t);\
case XVariantType_Int32:	return (t)XVariant_Data(var, int32_t);\
case XVariantType_Int64:	return (t)XVariant_Data(var, int64_t);\
case XVariantType_Bool:		return (t)XVariant_Data(var, bool);\
case XVariantType_Char:		return (t)XVariant_Data(var, char);\
case XVariantType_UChar:	return (t)XVariant_Data(var, unsigned char);\
case XVariantType_Int:		return (t)XVariant_Data(var, int);\
case XVariantType_Size_t:	return (t)XVariant_Data(var, size_t);\
case XVariantType_Ptr:		return (t)XVariant_Data(var, void*);\
case XVariantType_Float:	return (t)XVariant_Data(var, float);\
case XVariantType_Double:	return (t)XVariant_Data(var, double);\
default:return 0;\
}
static void VXVariant_move(XVariant* var, XVariant* src);
static void VXVariant_copy(XVariant* var, const XVariant* src);
static void VXVariant_deinit(XVariant* var);
XVtable* XVariant_class_init()
{
	XVTABLE_INIT_DEFAULT(XVariant)
	// 继承类
	XVTABLE_INHERIT_XCLASS(XClass);
	//重载
	XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXVariant_move);
	XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXVariant_copy);
	XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXVariant_deinit);
	XCLASS_SHOW_SIZE_DEFAULT(XVariant);
	return XVTABLE_DEFAULT;
}

/* ==================== 内部工具：栈对象守卫 ==================== */

/** @brief 类型编号白名单：0..XVariantType_User 是 XVariantType 的全部
 *         合法取值（XVariantTypeOps.h:16-55，NULL=0 … User=37）。
 * @details 扩展类型的操作表按 [ExtensionFirst, User) 线性索引
 *          （XVariantTypeOps.c:48-53）；User 本身没有操作表 ⇒ 按裸字节
 *          深拷贝/释放（memcpy + XFree_System），仍然可用。
 *          白名单只回答「这个整数是不是本枚举的合法取值」，**不**用于
 *          判断 m_data 指向的内存是否可释放。 */
static bool xvariant_typeKnown(int type)
{
	return type >= (int)XVariantType_NULL && type <= (int)XVariantType_User;
}

/* 编译期断言：白名单上界 User=37 与 XVariantTypeOps 表容量绑定在一起
 * （C99；MSVC 默认 C 模式不认 _Static_assert，用负数组长度 typedef）。 */
typedef char xvariant_assert_user_is_37[(XVariantType_User == 37) ? 1 : -1];

/** @brief 「本类已初始化对象」判据（栈对象守卫的唯一入口）。
 * @details 三条同时成立才算已初始化：
 *          ① 虚表精确等于 XVariant 虚表；
 *          ② m_type 在类型白名单内（0..User=37）；
 *          ③ (m_data==NULL || m_dataSize>0)——「有大小无指针」不是正常
 *             形态：init 分配失败会把 dataSize 归零，deinit 会留下
 *             m_data==NULL/dataSize>0，两者都满足本式。
 *          只比虚表会误判：栈上同址复用上一轮对象、别的结构体首字段恰
 *          残留同一个 XVariant 虚表指针时，m_type/m_dataSize/m_data 仍是
 *          垃圾 ⇒ 被当成已初始化并 free（与 XTextFormat 的 xtf_typeKnown
 *          同型缺陷，2026-11-17 B3 批在 XVariant 侧根修）。
 * @note **不校验指针合法性**：m_data 非 NULL 且 m_dataSize>0 但指向非法
 *       地址的形态，在不引入未定义行为的前提下无法识别；白名单只负责
 *       挡住「m_type 是别的结构体首字段」这一类（0xA5/0xFF 填充、清零）。
 * @warning 判据内的 XVariant_class_init() 是懒建单例（首次调用才建表），
 *          不要把它挪到任何 static 初值里。 */
static bool xvariant_isInited(const XVariant* var)
{
	return var != NULL
		&& XClassGetVtable((XClass*)var) == XVariant_class_init()
		&& xvariant_typeKnown(var->m_type)
		&& (var->m_data == NULL || var->m_dataSize > 0);
}

XVariant* XVariant_create_ex(XMemoryType memory, void* data, size_t dataSize, int type)
{
	XVariant* var = (XVariant*)XMemory_malloc(sizeof(XVariant), memory);
	if (!var) return NULL;
	/* 重要：必须先把 var 清零，避免 XVariant_init 读到未初始化的 m_data 等指针 */
	XMemset(var, 0, sizeof(XVariant));
	XVariant_init(var, data, dataSize, type);
	Set_Class_Memory(var, memory); Set_Class_IsHeap(var, true);
	return var;
}

XVariant* XVariant_create_copy(const XVariant* copy)
{
	if (!copy)return NULL;
	XVariant* var = XVariant_create_null();
	if (var && copy)
		XClassCopy(var, copy);
	return var;
}

XVariant* XVariant_create_move(XVariant* move)
{
	XVariant* var = XVariant_create_null();
	if (var && move)
		XClassMove(var, move);
	return var;
}

void XVariant_init(XVariant* var, void* data, size_t dataSize, int type)
{
	if (var == NULL)
		return;
	/* 0) 库层防呆（根修未清零栈结构误 free）：仅当 xvariant_isInited 的三条
	 *    判据同时成立（虚表精确相等 + m_type 在白名单内 + (m_data==NULL ||
	 *    m_dataSize>0)），旧 m_data 才属于本类托管、可安全释放；任一条不
	 *    成立（未清零栈结构、同址复用的别类残值、0xA5/0xFF 填充）⇒ 先整块
	 *    清零，**不释放任何指针**（m_data 可能是栈垃圾/野指针）。
	 *    语义不变：已初始化对象重复 init 仍先释放旧数据（防泄漏契约保持）。 */
	if (!xvariant_isInited(var))
	{
		XMemset(var, 0, sizeof(XVariant));
	}
	else if (var->m_data && var->m_dataSize > 0)
	{
		XFree_System(var->m_data);
		var->m_data = NULL;
		var->m_dataSize = 0;
	}
	/* 1) 初始化基类虚函数表 */
	XClass_init(var);
	XClassGetVtable(var) = XVariant_class_init();
	if (dataSize > 0)
	{
		var->m_data = XMalloc_System(dataSize);
		if (var->m_data == NULL)
		{
			/* 分配失败：保持 m_data=NULL，绝不释放 var —— 它是调用方传入的 */
			var->m_dataSize = 0;
			var->m_type = type;
			return;
		}
		if (data != NULL)
			XMemcpy(var->m_data, data, dataSize);
	}
	else
	{
		var->m_data = NULL;
	}
	var->m_type = type;
	var->m_dataSize = dataSize;
}

XVariant* XVariant_create_null()
{
	return XVariant_create(NULL, 0,XVariantType_NULL);
}

XVariant* XVariant_create_uint8(uint8_t val)
{
	return XVariant_Create(val, XVariantType_Uint8);
}

XVariant* XVariant_create_uint16(uint16_t val)
{
	return XVariant_Create(val, XVariantType_Uint16);
}

XVariant* XVariant_create_uint32(uint32_t val)
{
	return XVariant_Create(val, XVariantType_Uint32);
}

XVariant* XVariant_create_uint64(uint64_t val)
{
	return XVariant_Create(val, XVariantType_Uint64);
}

XVariant* XVariant_create_int8(int8_t val)
{
	return XVariant_Create(val, XVariantType_Int8);
}

XVariant* XVariant_create_int16(int16_t val)
{
	return XVariant_Create(val, XVariantType_Int16);
}

XVariant* XVariant_create_int32(int32_t val)
{
	return XVariant_Create(val, XVariantType_Int32);
}

XVariant* XVariant_create_int64(int64_t val)
{
	return XVariant_Create(val, XVariantType_Int64);
}

XVariant* XVariant_create_bool(bool val)
{
	return XVariant_Create(val, XVariantType_Bool);
}

XVariant* XVariant_create_char(char val)
{
	return XVariant_Create(val, XVariantType_Char);
}

XVariant* XVariant_create_uchar(unsigned char val)
{
	return XVariant_Create(val, XVariantType_UChar);
}

XVariant* XVariant_create_int(int val)
{
	return XVariant_Create(val, XVariantType_Int);
}

XVariant* XVariant_create_size_t(size_t val)
{
	return XVariant_Create(val, XVariantType_Size_t);
}

XVariant* XVariant_create_ptr(void* val)
{
	return XVariant_Create(val, XVariantType_Ptr);
}

XVariant* XVariant_create_float(float val)
{
	return XVariant_Create(val, XVariantType_Float);
}

XVariant* XVariant_create_double(double val)
{
	return XVariant_Create(val, XVariantType_Double);
}

//转引用
void* XVariant_toRef(const XVariant* var, XVariantType type)
{
	if (var == NULL || var->m_type != type || var->m_dataSize == 0)
		return NULL;
	return XVariant_DataPtr(var);
}
uint8_t XVariant_toUint8(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toUShort(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, uint8_t);
}

uint8_t* XVariant_toUint8_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Uint8);
}

uint16_t XVariant_toUint16(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toUShort(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, uint16_t);
}

uint16_t* XVariant_toUint16_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Uint16);
}

uint32_t XVariant_toUint32(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toULong(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, uint32_t);
}

uint32_t* XVariant_toUint32_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Uint32);
}

uint64_t XVariant_toUint64(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toULongLong(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, uint64_t);
}

uint64_t* XVariant_toUint64_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Uint64);
}

int8_t XVariant_toInt8(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toShort(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, int8_t);
}

int8_t* XVariant_toInt8_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Int8);
}

int16_t XVariant_toInt16(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toShort(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, int16_t);
}

int16_t* XVariant_toInt16_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Int16);
}

int32_t XVariant_toInt32(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toLong(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, int32_t);
}

int32_t* XVariant_toInt32_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Int32);
}

int64_t XVariant_toInt64(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toLongLong(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, int64_t);
}

int64_t* XVariant_toInt64_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Int64);
}

bool XVariant_toBool(const XVariant* var)
{
	if (var == NULL)
		return 0;
	TO_VALUE(var, bool);
}

bool* XVariant_toBool_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Bool);
}

char XVariant_toChar(const XVariant* var)
{
	if (var == NULL)
		return 0;
	TO_VALUE(var, char);
}

char* XVariant_toChar_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Char);
}

unsigned char XVariant_toUChar(const XVariant* var)
{
	if (var == NULL)
		return 0;
	TO_VALUE(var, unsigned char);
}

unsigned char* XVariant_toUChar_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_UChar);
}

int XVariant_toInt(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toInt(XVariant_DataPtr(var),NULL,10);
	TO_VALUE(var, int);
}

int* XVariant_toInt_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Int);
}

size_t XVariant_toSize_t(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toULongLong(XVariant_DataPtr(var), NULL, 10);
	TO_VALUE(var, size_t);
}

size_t* XVariant_toSize_t_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Size_t);
}

void* XVariant_toPtr(const XVariant* var)
{
	return (void*)XVariant_toSize_t(var);
}

void** XVariant_toPtr_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Ptr);
}

float XVariant_toFloat(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toFloat(XVariant_DataPtr(var), NULL);
	switch (var->m_type) {
	case XVariantType_Uint8: return (float)(*((uint8_t*)(((XVariant*)var)->m_data))); case XVariantType_Uint16: return (float)(*((uint16_t*)(((XVariant*)var)->m_data))); case XVariantType_Uint32: return (float)(*((uint32_t*)(((XVariant*)var)->m_data))); case XVariantType_Uint64: return (float)(*((uint64_t*)(((XVariant*)var)->m_data))); case XVariantType_Int8: return (float)(*((int8_t*)(((XVariant*)var)->m_data))); case XVariantType_Int16: return (float)(*((int16_t*)(((XVariant*)var)->m_data))); case XVariantType_Int32: return (float)(*((int32_t*)(((XVariant*)var)->m_data))); case XVariantType_Int64: return (float)(*((int64_t*)(((XVariant*)var)->m_data))); case XVariantType_Bool: return (float)(*((_Bool*)(((XVariant*)var)->m_data))); case XVariantType_Char: return (float)(*((char*)(((XVariant*)var)->m_data))); case XVariantType_UChar: return (float)(*((unsigned char*)(((XVariant*)var)->m_data))); case XVariantType_Int: return (float)(*((int*)(((XVariant*)var)->m_data))); case XVariantType_Size_t: return (float)(*((size_t*)(((XVariant*)var)->m_data))); case XVariantType_Float: return (float)(*((float*)(((XVariant*)var)->m_data))); case XVariantType_Double: return (float)(*((double*)(((XVariant*)var)->m_data))); default:return 0;
	};
}

float* XVariant_toFloat_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Float);
}

double XVariant_toDouble(const XVariant* var)
{
	if (var == NULL)
		return 0;
	if (var->m_type == XVariantType_String)
		return XString_toDouble(XVariant_DataPtr(var), NULL);
	switch (var->m_type) {
	case XVariantType_Uint8: return (double)(*((uint8_t*)(((XVariant*)var)->m_data))); case XVariantType_Uint16: return (double)(*((uint16_t*)(((XVariant*)var)->m_data))); case XVariantType_Uint32: return (double)(*((uint32_t*)(((XVariant*)var)->m_data))); case XVariantType_Uint64: return (double)(*((uint64_t*)(((XVariant*)var)->m_data))); case XVariantType_Int8: return (double)(*((int8_t*)(((XVariant*)var)->m_data))); case XVariantType_Int16: return (double)(*((int16_t*)(((XVariant*)var)->m_data))); case XVariantType_Int32: return (double)(*((int32_t*)(((XVariant*)var)->m_data))); case XVariantType_Int64: return (double)(*((int64_t*)(((XVariant*)var)->m_data))); case XVariantType_Bool: return (double)(*((_Bool*)(((XVariant*)var)->m_data))); case XVariantType_Char: return (double)(*((char*)(((XVariant*)var)->m_data))); case XVariantType_UChar: return (double)(*((unsigned char*)(((XVariant*)var)->m_data))); case XVariantType_Int: return (double)(*((int*)(((XVariant*)var)->m_data))); case XVariantType_Size_t: return (double)(*((size_t*)(((XVariant*)var)->m_data))); case XVariantType_Float: return (double)(*((float*)(((XVariant*)var)->m_data))); case XVariantType_Double: return (double)(*((double*)(((XVariant*)var)->m_data))); default:return 0;
	};
}

double* XVariant_toDouble_ref(const XVariant* var)
{
	return XVariant_toRef(var, XVariantType_Double);
}

static void setValue(XVariant* var, void* data, size_t size, int type)
{
	if (var == NULL)
		return;
	if (var->m_data && var->m_type != type)
	{
		XClassDeinit(var);
	}
	if (size == 0 && var->m_data)
	{
		/* 目标值**无载荷**（置 NULL）：必须**释放旧载荷并归零**。
		 * 改前此路径只把 m_dataSize 归零、保留 m_data ⇒ 产出「有指针
		 * 无大小」的畸形态（m_data!=NULL && m_dataSize==0）⇒ 后续
		 * xvariant_isInited 的条件③不成立 ⇒ `XVariant_setDataRef` 走
		 * 「未初始化」支路 ⇒ 旧载荷被整块清零**丢弃**（旧代码会
		 * XClassDeinit 释放它 ⇒ 改后反而漏）。复核意见（B4 批第三条）
		 * 实测：畸形态下 setDataRef 净漏 +24 字节（4 字节载荷的
		 * usable 大小）⇒ 修在此处：畸形态不再由库内产生。
		 * 注：size==0 的唯一调用点是 `XVariant_setValue_null`
		 * （本文件 setValue_null）⇒ 语义即「置空」。
		 * 释放前提：**目标确是一个 XVariant**（虚表即 XVariant 虚表）
		 * ⇒ 旧载荷是库内托管块，可安全释放；否则（未初始化栈对象 /
		 * 别类残留，虚表是垃圾）**只清指针、绝不 free**（沿用本文件
		 * 栈对象守卫的一贯口径）。 */
		if (XClassGetVtable((XClass*)var) == XVariant_class_init())
			XClassDeinit(var);
		else
			var->m_data = NULL;
		var->m_dataSize = 0;
		var->m_type = type;
		return;
	}
	if (var->m_data == NULL || var->m_dataSize != size)
	{
		if(size>0&& var->m_data==NULL)
		{
			var->m_data = XMalloc_System(size);
		}
		if (var->m_data == NULL&&size>0)
		{//失败
			var->m_dataSize = 0;
			return;
		}
		var->m_dataSize = size;
	}
	if(XVariant_DataPtr(var)&&data&&size)
		XMemcpy(XVariant_DataPtr(var), data, size);
	var->m_type = type;
}
void XVariant_setValue(XVariant* var,const XVariant* newVar)
{
	/*if (var == NULL || newVar == NULL||newVar->m_data==NULL||newVar->m_dataSize==0)
		return;*/
	return XClassCopy(var, newVar);
		//setValue(var,NULL,);
}

void XVariant_setValue_null(XVariant* var)
{
	setValue(var, NULL, 0, XVariantType_NULL);
}
void XVariant_setValue_uint8(XVariant* var, uint8_t val)
{
	setValue(var,&val,sizeof(uint8_t), XVariantType_Uint8);
}

void XVariant_setValue_uint16(XVariant* var, uint16_t val)
{
	setValue(var, &val, sizeof(uint16_t), XVariantType_Uint16);
}

void XVariant_setValue_uint32(XVariant* var, uint32_t val)
{
	setValue(var, &val, sizeof(uint32_t), XVariantType_Uint32);
}

void XVariant_setValue_uint64(XVariant* var, uint64_t val)
{
	setValue(var, &val, sizeof(uint64_t), XVariantType_Uint64);
}

void XVariant_setValue_int8(XVariant* var, int8_t val)
{
	setValue(var, &val, sizeof(int8_t), XVariantType_Int8);
}

void XVariant_setValue_int16(XVariant* var, int16_t val)
{
	setValue(var, &val, sizeof(int16_t), XVariantType_Int16);
}

void XVariant_setValue_int32(XVariant* var, int32_t val)
{
	setValue(var, &val, sizeof(int32_t), XVariantType_Int32);
}

void XVariant_setValue_int64(XVariant* var, int64_t val)
{
	setValue(var, &val, sizeof(int64_t), XVariantType_Int64);
}

void XVariant_setValue_bool(XVariant* var, bool val)
{
	setValue(var, &val, sizeof(bool), XVariantType_Bool);
}

void XVariant_setValue_char(XVariant* var, char val)
{
	setValue(var, &val, sizeof(char), XVariantType_Char);
}

void XVariant_setValue_uchar(XVariant* var, unsigned char val)
{
	setValue(var, &val, sizeof( unsigned char), XVariantType_UChar);
}

void XVariant_setValue_int(XVariant* var, int val)
{
	setValue(var, &val, sizeof(int), XVariantType_Int);
}

void XVariant_setValue_size_t(XVariant* var, size_t val)
{
	setValue(var, &val, sizeof(size_t), XVariantType_Size_t);
}

void XVariant_setValue_ptr(XVariant* var, void* val)
{
	setValue(var, &val, sizeof(void*), XVariantType_Ptr);
}

void XVariant_setValue_float(XVariant* var, float val)
{
	setValue(var, &val, sizeof(float), XVariantType_Float);
}

void XVariant_setValue_double(XVariant* var, double val)
{
	setValue(var, &val, sizeof(double), XVariantType_Double);
}

void VXVariant_copy(XVariant* var, const XVariant* src)
{
	const XVariantTypeOps* ops;
	if (var == NULL || src == NULL)
		return;
	/* 目标未初始化（XCalloc/栈裸存储/上一轮同址残值）一律按全新对象处理：
	 * 判据与 init 同源（xvariant_isInited 三条件）⇒ 「虚表残留相等 + m_type
	 * 是垃圾」的毒对象也走 init（整块清零、不 free 垃圾指针），不会被下面
	 * 按 m_type/m_dataSize 分支的 XClassDeinit 误释放。 */
	if (!xvariant_isInited(var))
	{
		XVariant_init(var, NULL,0, XVariantType_NULL);
		/* 【2026-11-02 根修】未初始化目标（XCalloc/栈裸存储）经 init 后
		 * 强制清空三元组：下方按 m_type/m_data 分支决定释放/分配，
		 * 脏值会走到错误分支（XString 嵌套时 refcount 减到栈垃圾段错）。 */
		var->m_type = XVariantType_NULL;
		var->m_data = NULL;
		var->m_dataSize = 0;
	}
	else if (var->m_type != src->m_type || var->m_dataSize != src->m_dataSize)
	{
		XClassDeinit(var);//
	}
	if (src->m_dataSize == 0)
	{
		if (var->m_data)
			XClassDeinit(var);
		var->m_data = NULL;
		var->m_dataSize = 0;
		var->m_type = src->m_type;
		return;
	}
	if (XVariant_DataPtr(var) == NULL)
	{
		var->m_data = XCalloc_System(1, src->m_dataSize);
		var->m_dataSize = src->m_dataSize;
		var->m_type = src->m_type;
	}
	ops = XVariantTypeOps_forType(src->m_type);
	if (ops)
	{
		if (ops->copy)
			ops->copy(XVariant_DataPtr(var), XVariant_DataPtr(src));
		else
			XMemcpy(XVariant_DataPtr(var), XVariant_DataPtr(src), src->m_dataSize);
		return;
	}
	XMemcpy(XVariant_DataPtr(var), XVariant_DataPtr(src), src->m_dataSize);
}

void VXVariant_move(XVariant* var, XVariant* src)
{
	if (var == NULL || src == NULL)
		return;
	if (var == src)
		return;
	/* 目标未初始化/残值对象与 copy 同口径：按 init 的三条判据识别，
	 * 非本类已初始化对象先整块清零（不 XClassDeinit 野 m_data）。 */
	if (!xvariant_isInited(var))
	{
		XVariant_init(var, NULL, 0, XVariantType_NULL);
	}
	/* Variant 的移动是整个数据对象的所有权转移，不需要逐字段移动。 */
	if (var->m_data != NULL && var->m_data != src->m_data)
		XClassDeinit(var);
	if (var->m_class.m_vtable == NULL)
		var->m_class = src->m_class;
	var->m_data = src->m_data;
	src->m_data = NULL;
	var->m_dataSize = src->m_dataSize;
	src->m_dataSize = 0;
	var->m_type = src->m_type;
	src->m_type = XVariantType_NULL;
}

void VXVariant_deinit(XVariant* var)
{
	const XVariantTypeOps* ops;
	/* 畸形态「m_dataSize>0 且 m_data==NULL」（init 分配失败、已 deinit、
	 * 或伪造的「有大小无指针」）没有可释放的载荷 ⇒ 这里直接返回，不做任何
	 * free；ops->deinit 也不会被喂 NULL 载荷。
	 * 其余语义保持：本函数只在正常对象上调用（XClass_deinit_base 已确认
	 * 虚表非 NULL），先按类型操作表析构载荷，再释放托管块。 */
	if (var == NULL|| XVariant_DataPtr(var)==NULL)
	{
		/* 畸形态也置死标记：本函数是对象死亡的唯一出口，两条路径都必须
		 * 让「同槽复用」的下一轮 init 认出对象已死（不释放残值）。 */
		if (var) var->m_type = XVariantType_Dead;
		return;
	}
	ops = XVariantTypeOps_forType(var->m_type);
	if (ops)
	{
		if (ops->deinit)
			ops->deinit(XVariant_DataPtr(var));
	}
	XFree_System(XVariant_DataPtr(var));
	XVariant_DataPtr(var) = NULL;
	/* [栈槽复用误 free 根修 2026-12-16] 写死标记（XVariantType_Dead，
	 * 白名单外）：原先只清载荷，vtable/m_type 残留 ⇒ 同栈槽被下一帧
	 * 复用时，init 的三判据仍成立而 m_data 已被别的帧局部量盖成任意
	 * 指针 ⇒ XFree_System(.text/栈地址) ⇒ glibc abort（Linux 实锅，
	 * 见 XVariant.h 哨兵注释）。白名单外的 m_type 使守卫必然失效。 */
	var->m_type = XVariantType_Dead;
}

bool XVariant_isValid(const XVariant* var)
{
	if (var == NULL) return false;
	return var->m_type != XVariantType_NULL;
}

void XVariant_clear(XVariant* var)
{
	const XVariantTypeOps* ops;
	/* 只就地清零载荷，不释放任何内存；畸形态「m_dataSize>0 且
	 * m_data==NULL」（以及 m_data 非 NULL 但 dataSize==0）在这里直接返回，
	 * 不触碰任何指针。 */
	if (var == NULL || XVariant_DataPtr(var) == NULL || var->m_dataSize == 0)
		return;
	ops = XVariantTypeOps_forType(var->m_type);
	if (ops)
	{
		if (ops->clear)
			ops->clear(XVariant_DataPtr(var));
		else
			XMemset(XVariant_DataPtr(var), 0, var->m_dataSize);
		return;
	}
	XMemset(XVariant_DataPtr(var), 0, var->m_dataSize);
}

void XVariant_swap(XVariant* var, XVariant* other)
{
	if (var == NULL || other == NULL)
		return;
	XMemory_swap(var,other,sizeof(XVariant));
}

int XVariant_type(XVariant* var)
{
	return var->m_type;
}

const char* XVariant_typeName(XVariant* var)
{
	const char* extensionName;
	if (var == NULL)
		return NULL;
	extensionName = XVariantTypeOps_nameForType(var->m_type);
	if (extensionName)
		return extensionName;
	switch (var->m_type)
	{
	case XVariantType_Uint8: return     "uint8_t";
	case XVariantType_Uint16:return     "uint16_t";
	case XVariantType_Uint32:return     "uint32_t";
	case XVariantType_Uint64:return     "uint64_t";
	case XVariantType_Int8: return      "int8_t";
	case XVariantType_Int16:return      "int16_t";
	case XVariantType_Int32:return      "int32_t";
	case XVariantType_Int64:return      "int64_t";
	case XVariantType_Bool:return       "bool";
	case XVariantType_Char:return       "char";
	case XVariantType_UChar:return	    "unsigned char";
	case XVariantType_Int:return	    "int";
	case XVariantType_Size_t:return	    "size_t";
	case XVariantType_Ptr:return        "void*";
	case XVariantType_Float:return	    "float";
	case XVariantType_Double:return	    "double";
	default:return NULL;
	}
}

int32_t XVariant_compare(XVariant* var, XVariant* cmp)
{
	const XVariantTypeOps* ops;
	if (var == NULL || cmp == NULL ||
		var->m_type != cmp->m_type ||
		var->m_dataSize != cmp->m_dataSize)
		return false;
	switch (var->m_type)
	{
	case XVariantType_Uint8:return Xuint8_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Uint16:return Xuint16_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Uint32:return Xuint32_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Uint64:return Xuint64_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Int8:return Xint8_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Int16:return Xint16_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Int32:return Xint32_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Int64:return Xint64_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Bool:return Xbool_compare(var->m_data, cmp->m_data);
	case XVariantType_Char:return Xchar_compare(var->m_data, cmp->m_data);
	case XVariantType_UChar:return Xunsigned_char_compare(var->m_data, cmp->m_data);
	case XVariantType_Int:return Xint_compare(var->m_data, cmp->m_data);
	case XVariantType_Size_t:return Xsize_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Ptr:return Xuintptr_t_compare(var->m_data, cmp->m_data);
	case XVariantType_Float:return Xfloat_compare(var->m_data, cmp->m_data);
	case XVariantType_Double:return Xdouble_compare(var->m_data, cmp->m_data);
	default:
	{
		ops = XVariantTypeOps_forType(var->m_type);
		if (ops && ops->compare)
			return ops->compare(var->m_data, cmp->m_data);
		return false;
	}
	}
}

void* XVariant_data(XVariant* var)
{
	if(var)
		return XVariant_DataPtr(var);
	return NULL;
}

size_t XVariant_dataSize(XVariant* var)
{
	if(var)
		return var->m_dataSize;
	return 0;
}

void XVariant_setDataRef(XVariant* var, void* data, size_t dataSize, int type)
{
	bool wasInited;
	if (!var)
		return;
	/* 【毒目标守卫，2026-11-18 B4 批根修】判据与 init/copy/move **同源**：
	 * xvariant_isInited 的三条同时成立（虚表精确等于 XVariant 虚表 +
	 * m_type 在白名单 0..User(=37) 内 + (m_data==NULL || m_dataSize>0)）。
	 * 旧实现只判 `if (var->m_data) XClassDeinit(var);` ⇒ 毒对象（虚表真 +
	 * 垃圾 m_type + 垃圾 m_data）上 m_data 非 NULL 就走 deinit ⇒
	 * VXVariant_deinit 按**垃圾 m_type** 查类型操作表、把 ops->deinit 喂给
	 * 垃圾指针，最后 XFree_System(垃圾指针) ⇒ **误 free 野指针**。
	 *
	 * 语义（本接口是「接管」语义，见 XVariant.h 的接口契约：成功后由
	 * Variant 负责外部数据的生命周期——不复制、不再释放外部块）：
	 *   - 目标**未初始化**（全新栈对象 / 毒对象 / 同址残值）：整块清零后
	 *     **直接接管**外部数据，**不释放任何指针**（m_data 可能是栈垃圾
	 *     或野指针）——与 XVariant_init 的「非已初始化分支」同款处理。
	 *   - 目标**已初始化**：先按**旧载荷**释放（XClassDeinit：旧类型的
	 *     ops->deinit + 释放托管块），再接管外部数据。
	 *   - 「同一指针自接管」（m_data == data）：只更新大小与类型，不释放
	 *     也不重取（否则会先释放自己再指向已释放的块）。
	 */
	wasInited = xvariant_isInited(var);
	if (!wasInited)
	{
		/* 类头位保全：目标若**虚表就是 XVariant 虚表**（是本类对象，
		   只是载荷三元组被毒化/畸变），整块清零**不得改变「谁负责释放
		   这个壳」**——保留 m_is_heap（堆壳归属位）与 m_memory（内存
		   方法），比照 Src/XGui/Graphics/XImage.c:802-816 的同款保全
		   写法。虚表不是本类的（全新栈对象 / 别的类残留）⇒ 不保留
		   （归属位归 0）。不保全的后果：堆 XVariant 经一次接管后
		   XClassDelete 只析构不释放壳 ⇒ 每次漏 sizeof(XVariant)=48
		   （usable 56）字节（复核意见实测 +56 字节）。 */
		XMemory* memory = NULL;
		bool isHeap = false;
		bool isOurClass =
			(XClassGetVtable((XClass*)var) == XVariant_class_init());
		if (isOurClass)
		{
			memory = Class_Memory(var);
			isHeap = Class_IsHeap(var) != 0;
		}
		XMemset(var, 0, sizeof(XVariant));
		XClass_init((XClass*)var);
		XClassGetVtable(var) = XVariant_class_init();
		if (isOurClass)
		{
			if (memory) Class_Memory(var) = memory;
			Class_IsHeap(var) = isHeap;
		}
		var->m_data = data;
		var->m_dataSize = data ? dataSize : 0;
		var->m_type = type;
		return;
	}
	if (var->m_data == data) {
		var->m_dataSize = data ? dataSize : 0;
		var->m_type = type;
		return;
	}
	if (var->m_data)
		XClassDeinit(var);
	var->m_data = data;
	var->m_dataSize = data ? dataSize : 0;
	var->m_type = type;
}
