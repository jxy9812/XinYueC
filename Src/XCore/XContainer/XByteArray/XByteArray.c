#include "XByteArray.h"
#include "XVariant.h"
#include "XMemory.h"
#include "XVariantTypeOps.h"
#if XByteArray_ON
#include "XString.h"
#include "XByteArrayView.h"
#include "XBase64.h"
#include "XStringUtils.h" /* strlen 直出改经 XStrlen（外部依赖约束） */
#include <string.h>

/* 第三方压缩库编译开关（第三方库集成规范：仅当启用对应库时才编译压缩解压实现；
 * 缺省值沿用仓库内 XGUI_REMOTE_ZLIB_ON 的登记做法置 1，工程配置可覆盖） */
#ifndef XByteArray_USE_ZLIB
#define XByteArray_USE_ZLIB 1
#endif
#if XByteArray_USE_ZLIB
#include "zlib.h"
#endif

XVARIANT_TYPE_OPS_DEFINE(XByteArray, sizeof(XByteArray), XClass_copy_base,
	XClass_move_base, XByteArray_clear_base, XClass_deinit_base,
	XByteArray_compare, "XByteArray");
uint8_t * XByteArray_data(XByteArray* other);

XVariant* XByteArray_toVariant(const XByteArray* array)
{
	XVariant* var;
	if (!array)
		return NULL;
	var = XVariant_create(NULL, sizeof(XByteArray), XVariantType_ByteArray);
	if (!var)
		return NULL;
	XByteArray_init((XByteArray*)XVariant_data(var), true);
	XClassCopy(XVariant_data(var), array);
	return var;
}

XVariant* XByteArray_toVariant_move(XByteArray* array)
{
	XVariant* var;
	if (!array)
		return NULL;
	var = XVariant_create(NULL, sizeof(XByteArray), XVariantType_ByteArray);
	if (!var)
		return NULL;
	XByteArray_init((XByteArray*)XVariant_data(var), true);
	XClassMove(XVariant_data(var), array);
	return var;
}

XVariant* XByteArray_toVariant_ref(XByteArray* array)
{
	XVariant* var;
	if (!array)
		return NULL;
	var = XVariant_create(NULL, 0, XVariantType_ByteArray);
	if (!var)
		return NULL;
	XVariant_setDataRef(var, array, sizeof(XByteArray), XVariantType_ByteArray);
	return var;
}

XByteArray* XByteArray_fromVariant(const XVariant* var)
{
	return XByteArray_create_copy(XByteArray_fromVariant_ref(var));
}

XByteArray* XByteArray_fromVariant_ref(const XVariant* var)
{
	return (XByteArray*)XVariant_toRef(var, XVariantType_ByteArray);
}

static bool XByteArray_prepareVariant(XVariant* var)
{
	if (!var)
		return false;
	if (var->m_type != XVariantType_ByteArray)
	{
		XClassDeinit(var);
		var->m_data = XMalloc_System(sizeof(XByteArray));
		if (!var->m_data)
		{
			var->m_dataSize = 0;
			return false;
		}
		var->m_dataSize = sizeof(XByteArray);
		XByteArray_init((XByteArray*)var->m_data, true);
		var->m_type = XVariantType_ByteArray;
	}
	else if (!var->m_data || var->m_dataSize != sizeof(XByteArray))
	{
		if (var->m_data)
			XFree_System(var->m_data);
		var->m_data = XMalloc_System(sizeof(XByteArray));
		if (!var->m_data)
		{
			var->m_dataSize = 0;
			return false;
		}
		var->m_dataSize = sizeof(XByteArray);
		XByteArray_init((XByteArray*)var->m_data, true);
	}
	return true;
}

void XByteArray_setVariant(XVariant* var, const XByteArray* array)
{
	if (!array || !XByteArray_prepareVariant(var))
		return;
	XClassCopy(XVariant_data(var), array);
}

void XByteArray_setVariant_move(XVariant* var, XByteArray* array)
{
	if (!array || !XByteArray_prepareVariant(var))
		return;
	XClassMove(XVariant_data(var), array);
}

void XByteArray_setVariant_ref(XVariant* var, XByteArray* array)
{
	if (!var || !array)
		return;
	XVariant_setDataRef(var, array, sizeof(XByteArray), XVariantType_ByteArray);
}

void XByteArray_setVariant_data(XVariant* var, const void* data, size_t size)
{
	if (!data || size == 0 || !XByteArray_prepareVariant(var))
		return;
	XByteArray_resize_base(XVariant_data(var), size);
	XMemcpy(XByteArray_data(XVariant_data(var)), data, size);
}

XVariant* XByteArray_toVariant_data(const void* data, size_t size)
{
	XVariant* var;
	if (!data || size == 0)
		return NULL;
	var = XVariant_create(NULL, sizeof(XByteArray), XVariantType_ByteArray);
	if (!var)
		return NULL;
	XByteArray_init((XByteArray*)XVariant_data(var), true);
	XByteArray_resize_base(XVariant_data(var), size);
	XMemcpy(XByteArray_data(XVariant_data(var)), data, size);
	return var;
}

XByteArray* XByteArray_create_ex(XMemoryType memory, bool useCow)
{
	XByteArray* array = XMemory_malloc(sizeof(XByteArray), memory);
	if (array == NULL)
		return NULL;
	XByteArray_init(array, useCow);
	Set_Class_Memory(array, memory); Set_Class_IsHeap(array, true);
	return array;
}

XByteArray* XByteArray_create_with_data(const char* data,size_t size)
{
	XByteArray* array=XByteArray_create();
	if (!array)return NULL;
	//if (size != 0)
	//{
	//	XVector_resize_base(array, size);
	//}
	XByteArray_push_back_2(array,data,size);
	return array;
}

XByteArray* XByteArray_create_utf8(const char* utf8)
{
	if (!utf8)return NULL;
	XByteArray* array = XByteArray_create();
	XByteArray_append_utf8(array,utf8);
	return array;
}

XByteArray* XByteArray_create_copy(const XByteArray* other)
{
	if (other == NULL)
		return NULL;
	XByteArray* v = XByteArray_create_ex(XContainer_memory_type((const XContainer*)other), true);
	if (v == NULL)
		return NULL;
	XClassCopy(v, other);
	return v;
}

XByteArray* XByteArray_create_move(XByteArray* other)
{
	if (other == NULL)
		return NULL;
	XByteArray* v = XByteArray_create_ex(XContainer_memory_type((const XContainer*)other), true);
	if (v == NULL)
		return NULL;
	XClassMove(v, other);
	return v;
}

void XByteArray_init(XByteArray* array, bool useCow)
{
	if (array == NULL)
		return;
	XVector_init((XVector*)array, sizeof(uint8_t), useCow);
	XContainerSetCompare(array, Xuint8_t_compare);
}

bool XByteArray_push_front_1(XByteArray* array, const uint8_t byte)
{
	return XVector_push_front_1_base(array,&byte);
}

bool XByteArray_push_back_1(XByteArray* array, const uint8_t byte)
{
	return XVector_push_back_1_base(array, &byte);
}

bool XByteArray_insert_2(XByteArray* array, int64_t index, const uint8_t byte)
{
	return XVector_insert_2(array,index,&byte);
}

bool XByteArray_insert_1_base(XByteArray* array, int64_t index, uint8_t byte, size_t n)
{
	return XVector_insert_1_base(array, index, &byte,n);
}

bool XByteArray_append_utf8(XByteArray* array, const char* utf8)
{
	if (array == NULL || utf8 == NULL)
		return false;
	size_t len = XStrlen(utf8);
	if (len == 0)
		return false;
	return XByteArray_push_back_2(array,utf8,len);
}

bool XByteArray_find_base(const XByteArray* array, const uint8_t findVal, XByteArray_iterator* it)
{
	return XVector_find_base(array,&findVal,it);
}

int32_t XByteArray_compare(const XByteArray* lhs, const XByteArray* rhs)
{
    /* 委托给 XByteArrayView_compare（大小写敏感） */
    XByteArrayView lv = XByteArrayView_create_bytearray(lhs);
    XByteArrayView rv = XByteArrayView_create_bytearray(rhs);
    return XByteArrayView_compare(&lv, &rv, 1);
}

XByteArray* XByteArray_to16HexUtf8(XByteArray* array)
{
	if (array == NULL || XByteArray_isEmpty_base(array))
		return NULL;
	XByteArray* bytes = XByteArray_create();
	if (bytes == NULL)
		return NULL;
	const char* hex = "0123456789ABCDEF";
	uint8_t temp[4];
	for (size_t i = 0; i < XByteArray_size_base(array); i++)
	{
		uint8_t byte = XByteArray_at_base(array, i);
		/* 手工十六进制格式化（外部依赖约束：不经 stdio） */
		temp[0] = (uint8_t)hex[(byte >> 4) & 0xF];
		temp[1] = (uint8_t)hex[byte & 0xF];
		temp[2] = ' ';
		temp[3] = 0;
		if (!XByteArray_push_back_2(bytes,temp,3))
		{
			XClassDelete(bytes);
			return NULL;
		}
	}
	XByteArray_back_base(bytes) = 0;
	return bytes;
}
XString* XByteArray_to16HexString(XByteArray* array)
{
	if (array == NULL || XByteArray_isEmpty_base(array))
		return NULL;
	XString* str = XString_create();
	const char* hex = "0123456789ABCDEF";
	uint8_t temp[4];
	for (size_t i = 0; i < XByteArray_size_base(array); i++)
	{
		uint8_t byte = XByteArray_at_base(array, i);
		/* 手工十六进制格式化（外部依赖约束：不经 stdio） */
		temp[0] = (uint8_t)hex[(byte >> 4) & 0xF];
		temp[1] = (uint8_t)hex[byte & 0xF];
		temp[2] = ' ';
		temp[3] = 0;
		XString_append_with_length_utf8(str, temp,3);
	}
	return str;
}

XByteArray* XByteArray_toBase64(XByteArray* array)
{
	if (array == NULL || XByteArray_isEmpty_base(array))
		return NULL;
	XByteArray* base64 = XByteArray_create();
	if (base64 == NULL)
		return NULL;
	XByteArray_resize_base(base64, XBase64_encoded_size(XContainerSize(array)));
	size_t len = XContainerSize(base64);
	if (XBase64_encode(XByteArray_data(array), XContainerSize(array), XByteArray_data(base64), &len) != 0)
	{
		XClassDelete(base64);
		return NULL;
	}
	XContainerSize(base64) = len;
	return base64;
}
XByteArray* XByteArray_fromBase64(XByteArray* base64)
{
	if (base64 == NULL || XByteArray_isEmpty_base(base64))
		return NULL;
	XByteArray* data = XByteArray_create();
	if (data == NULL)
		return NULL;
	XByteArray_resize_base(data, XBase64_decoded_size(XByteArray_data(base64), XContainerSize(base64)));
	size_t len = XContainerSize(data);
	if (XBase64_decode(XByteArray_data(base64), XContainerSize(base64), XByteArray_data(data), &len) != 0)
	{
		XClassDelete(data);
		return NULL;
	}
	XContainerSize(data) = len;
	return data;
}

XByteArray* XByteArray_toCompress(XByteArray* sData)
{
#if XByteArray_USE_ZLIB
	if (sData == NULL)
		return NULL;

	// 获取输入数据
	static const uint8_t empty_input = 0;
	const uint8_t* input_data = XByteArray_data(sData);
	uLongf input_len = XContainerSize(sData);
	if (!input_data) input_data = &empty_input;

	// 计算压缩缓冲区所需的最大大小
	uLongf output_len = compressBound(input_len);

	// 创建压缩结果缓冲区
	XByteArray* compressed = XByteArray_create();
	if (compressed == NULL)
		return NULL;
	if (!XByteArray_resize_base(compressed, output_len)) {
		XClassDelete(compressed);
		return NULL;
	}

	uint8_t* output_data = XByteArray_data(compressed);

	// 执行压缩
	int ret = compress(output_data, &output_len, input_data, input_len);
	if (ret != Z_OK)
	{
		XClassDelete(compressed);
		return NULL;
	}

	// 调整实际大小
	XContainerSize(compressed) = output_len;
	return compressed;
#else
	(void)sData;
	return NULL; /* 未启用 zlib（XByteArray_USE_ZLIB=0），压缩能力不可用 */
#endif
}
XByteArray* XByteArray_toDecompress(XByteArray* sData)
{
#if XByteArray_USE_ZLIB
	if (sData == NULL || XByteArray_isEmpty_base(sData))
		return NULL;

	// 获取压缩数据
	const uint8_t* input_data = XByteArray_data(sData);
	uLongf input_len = XContainerSize(sData);

	// 初始解压缓冲区大小（设为输入大小的4倍，可根据实际情况调整）
	uLongf output_len = input_len * 4;
	XByteArray* decompressed = XByteArray_create();
	if (decompressed == NULL)
		return NULL;
	if (!XByteArray_resize_base(decompressed, output_len))
	{
		XClassDelete(decompressed);
		return NULL;
	}

	int ret;
	const int max_attempts = 10; // 最大尝试次数，避免无限循环
	int attempts = 0;

	while (attempts < max_attempts)
	{
		uint8_t* output_data = XByteArray_data(decompressed);
		uLongf current_output_len = output_len;

		// 执行解压
		ret = uncompress(output_data, &current_output_len, input_data, input_len);

		if (ret == Z_OK)
		{
			// 解压成功，调整大小并返回
			XContainerSize(decompressed) = current_output_len;
			return decompressed;
		}
		else if (ret == Z_BUF_ERROR)
		{
			// 缓冲区不足，尝试更大的缓冲区
			output_len *= 2;
			if (!XByteArray_resize_base(decompressed, output_len))
			{
				XClassDelete(decompressed);
				return NULL;
			}
			attempts++;
		}
		else
		{
			// 其他错误（如数据损坏）
			XClassDelete(decompressed);
			return NULL;
		}
	}

	// 超过最大尝试次数
	XClassDelete(decompressed);
	return NULL;
#else
	(void)sData;
	return NULL; /* 未启用 zlib（XByteArray_USE_ZLIB=0），解压能力不可用 */
#endif
}

uint8_t* XByteArray_data(XByteArray* other)
{
	return XContainerDataAddr(other) ;
}



/* ============================== Qt 6.8 命名对齐: fill/truncate/chop/left/right/mid ============================== */

XByteArray* XByteArray_fill(XByteArray* array, uint8_t byte, int64_t size)
{
    if (array == NULL) return NULL;
    if (size >= 0) {
        if (!XByteArray_resize_base(array, (size_t)size))
            return NULL;
    }
    size_t n = XByteArray_size_base(array);
    uint8_t* d = XByteArray_data(array);
    if (d && n > 0) XMemset(d, byte, n);
    return array;
}

void XByteArray_truncate(XByteArray* array, int64_t pos)
{
    if (array == NULL) return;
    int64_t cur = (int64_t)XByteArray_size_base(array);
    if (pos <= 0) { XByteArray_clear_base(array); return; }
    if (pos >= cur) return;
    // 删除从 pos 起的所有元素
    XVector_remove_base((XVector*)array, pos, cur - pos);
}

void XByteArray_chop(XByteArray* array, int64_t n)
{
    if (array == NULL || n <= 0) return;
    int64_t cur = (int64_t)XByteArray_size_base(array);
    if (n >= cur) { XByteArray_clear_base(array); return; }
    XVector_remove_base((XVector*)array, cur - n, n);
}

XByteArray* XByteArray_left(const XByteArray* array, int64_t n)
{
    if (array == NULL) return NULL;
    /* 委托给 XByteArrayView_first_n 获取子视图，再拷贝到新容器 */
    XByteArrayView view = XByteArrayView_create_bytearray(array);
    XByteArrayView sub = XByteArrayView_first_n(&view, n);
    XByteArray* out = XByteArray_create();
    if (!out || sub.m_size == 0) return out;
    XByteArray_push_back_2(out, (const char*)sub.m_data, (size_t)sub.m_size);
    return out;
}

XByteArray* XByteArray_right(const XByteArray* array, int64_t n)
{
    if (array == NULL) return NULL;
    /* 委托给 XByteArrayView_last_n 获取子视图，再拷贝到新容器 */
    XByteArrayView view = XByteArrayView_create_bytearray(array);
    XByteArrayView sub = XByteArrayView_last_n(&view, n);
    XByteArray* out = XByteArray_create();
    if (!out || sub.m_size == 0) return out;
    XByteArray_push_back_2(out, (const char*)sub.m_data, (size_t)sub.m_size);
    return out;
}

XByteArray* XByteArray_mid(const XByteArray* array, int64_t pos, int64_t n)
{
    if (array == NULL) return NULL;
    /* 委托给 XByteArrayView_mid 获取子视图，再拷贝到新容器 */
    XByteArrayView view = XByteArrayView_create_bytearray(array);
    XByteArrayView sub = XByteArrayView_mid(&view, pos, n);
    XByteArray* out = XByteArray_create();
    if (!out || sub.m_size == 0) return out;
    XByteArray_push_back_2(out, (const char*)sub.m_data, (size_t)sub.m_size);
    return out;
}



/* ============================== Qt 6.8 命名对齐 (重量项): 实现 ============================== */
/* 说明：标准库依赖仅保留 <string.h> 裸内存原语；stdlib/stdio/ctype 均已移除——
 *       stdlib/ctype 全文件未使用，格式化改由手工转换与库内 XString 承担（外部依赖约束）。 */

/* ---- replace ---- */
size_t XByteArray_replace(XByteArray* array,
    const uint8_t* before, size_t beforeLen,
    const uint8_t* after,  size_t afterLen)
{
    if (array == NULL || beforeLen == 0) return 0;
    size_t count = 0;
    size_t i = 0;
    for (;;) {
        size_t n = XByteArray_size_base(array);
        if (i + beforeLen > n) break;
        const uint8_t* d = XByteArray_data(array);
        if (XMemcmp(d + i, before, beforeLen) == 0) {
            /* 删除 before, 插入 after */
            XVector_remove_base((XVector*)array, (int64_t)i, (int64_t)beforeLen);
            if (afterLen > 0) {
                XVector_insert_1_base((XVector*)array, (int64_t)i, after, afterLen);
            }
            i += afterLen;
            ++count;
        } else {
            ++i;
        }
    }
    return count;
}

/* ---- split ---- */
XVector* XByteArray_split(const XByteArray* array, uint8_t sep)
{
    XVector* parts = XVector_create(sizeof(XByteArray*));
    if (!parts || !array) return parts;
    size_t n = XByteArray_size_base((XByteArray*)array);
    const uint8_t* d = XByteArray_data((XByteArray*)array);
    size_t start = 0;
    for (size_t i = 0; i <= n; ++i) {
        if (i == n || d[i] == sep) {
            XByteArray* piece = XByteArray_create();
            if (i > start) {
                XByteArray_push_back_2(piece, (const char*)(d + start), i - start);
            }
            if (!XVector_push_back_1_base(parts, &piece))
            {
                /* 入容器失败：piece 无人接管，须连同已收集结果一并释放 */
                XClassDelete(piece);
                XByteArray_split_free(parts);
                return NULL;
            }
            start = i + 1;
        }
    }
    return parts;
}

void XByteArray_split_free(XVector* parts)
{
    if (!parts) return;
    size_t n = XVector_size_base(parts);
    for (size_t i = 0; i < n; ++i) {
        XByteArray** pp = (XByteArray**)XVector_at_base(parts, i);
        if (pp && *pp) XClassDelete(*pp);
    }
    XClassDelete(parts);
}

/* ---- trimmed / simplified ---- */
static int XByteArray_is_space(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

XByteArray* XByteArray_trimmed(const XByteArray* array)
{
    if (!array) return XByteArray_create();
    /* 委托给 XByteArrayView_trimmed 获取修剪后的子视图，再拷贝到新容器 */
    XByteArrayView view = XByteArrayView_create_bytearray(array);
    XByteArrayView sub = XByteArrayView_trimmed(&view);
    XByteArray* out = XByteArray_create();
    if (!out || sub.m_size == 0) return out;
    XByteArray_push_back_2(out, (const char*)sub.m_data, (size_t)sub.m_size);
    return out;
}

XByteArray* XByteArray_simplified(const XByteArray* array)
{
    XByteArray* out = XByteArray_create();
    if (!array || !out) return out;
    size_t n = XByteArray_size_base((XByteArray*)array);
    const uint8_t* d = XByteArray_data((XByteArray*)array);
    size_t i = 0;
    while (i < n && XByteArray_is_space(d[i])) ++i;
    bool prevSpace = false;
    for (; i < n; ++i) {
        if (XByteArray_is_space(d[i])) {
            prevSpace = true;
        } else {
            if (prevSpace) {
                uint8_t sp = ' ';
                XByteArray_push_back_1(out, sp);
                prevSpace = false;
            }
            XByteArray_push_back_1(out, d[i]);
        }
    }
    return out;
}

/* ---- toUpper / toLower ---- */
XByteArray* XByteArray_toUpper(XByteArray* array)
{
    if (!array) return NULL;
    size_t n = XByteArray_size_base(array);
    uint8_t* d = XByteArray_data(array);
    for (size_t i = 0; i < n; ++i) {
        if (d[i] >= 'a' && d[i] <= 'z') d[i] = (uint8_t)(d[i] - 'a' + 'A');
    }
    return array;
}

XByteArray* XByteArray_toLower(XByteArray* array)
{
    if (!array) return NULL;
    size_t n = XByteArray_size_base(array);
    uint8_t* d = XByteArray_data(array);
    for (size_t i = 0; i < n; ++i) {
        if (d[i] >= 'A' && d[i] <= 'Z') d[i] = (uint8_t)(d[i] - 'A' + 'a');
    }
    return array;
}

/* ---- toLongLong / toInt / toDouble ---- */
int64_t XByteArray_toLongLong(const XByteArray* array, bool* ok, int base)
{
    /* 委托给 XByteArrayView_toLongLong，消除重复的 strtoll 实现 */
    XByteArrayView view = XByteArrayView_create_bytearray(array);
    return XByteArrayView_toLongLong(&view, ok, base);
}

int32_t XByteArray_toInt(const XByteArray* array, bool* ok, int base)
{
    /* 委托给 XByteArrayView_toInt，消除重复的数值转换代码 */
    XByteArrayView view = XByteArrayView_create_bytearray(array);
    return XByteArrayView_toInt(&view, ok, base);
}

double XByteArray_toDouble(const XByteArray* array, bool* ok)
{
    /* 委托给 XByteArrayView_toDouble */
    XByteArrayView view = XByteArrayView_create_bytearray(array);
    return XByteArrayView_toDouble(&view, ok);
}

/* ---- setNum ---- */
XByteArray* XByteArray_setNum_i64(XByteArray* array, int64_t value, int base)
{
    if (!array) return NULL;
    XByteArray_clear_base(array);
    if (base < 2 || base > 36) base = 10;
    char buf[80];
    /* 手动按 base 转换（十进制输出与 %lld 一致；格式化不经 stdio，见外部依赖约束） */
    char tmp[80]; int idx = 0;
    uint64_t uv;
    bool neg = false;
    if (value < 0) { neg = true; uv = (uint64_t)(-(value + 1)) + 1; }
    else           { uv = (uint64_t)value; }
    if (uv == 0) tmp[idx++] = '0';
    while (uv > 0) {
        int r = (int)(uv % (uint64_t)base);
        tmp[idx++] = (char)(r < 10 ? ('0' + r) : ('a' + r - 10));
        uv /= (uint64_t)base;
    }
    int p = 0;
    if (neg) buf[p++] = '-';
    while (idx > 0) buf[p++] = tmp[--idx];
    buf[p] = 0;
    XByteArray_push_back_2(array, buf, (size_t)p);
    return array;
}

XByteArray* XByteArray_setNum_i32(XByteArray* array, int32_t value, int base)
{
    return XByteArray_setNum_i64(array, (int64_t)value, base);
}

XByteArray* XByteArray_setNum_double(XByteArray* array, double value, char fmt, int prec)
{
    if (!array) return NULL;
    XByteArray_clear_base(array);
    if (prec < 0) prec = 6;
    char f = (fmt == 'e' || fmt == 'E' || fmt == 'f' || fmt == 'F' || fmt == 'g' || fmt == 'G') ? fmt : 'g';
    /* 手工构造 "%.<prec><f>" 格式串，实际格式化交由库内 XString（外部依赖约束：不经 stdio） */
    char pattern[16];
    int n = 0;
    pattern[n++] = '%';
    pattern[n++] = '.';
    if (prec == 0) {
        pattern[n++] = '0';
    } else {
        char digits[12]; int m = 0; /* int 最多 10 位数字，12 防御性冗余 */
        int pv = prec;
        while (pv > 0) { digits[m++] = (char)('0' + (pv % 10)); pv /= 10; }
        while (m > 0) pattern[n++] = digits[--m];
    }
    pattern[n++] = f;
    pattern[n] = 0;
    XString_Init_Fmt_Utf8(num, pattern, value);
    const char* utf8 = XString_toUtf8(num);
    size_t len = XString_toUtf8_length(num);
    if (utf8 && len > 0)
        XByteArray_push_back_2(array, utf8, len);
    XClassDeinit(num);
    return array;
}

/* ---- toPercentEncoding / fromPercentEncoding ---- */
static int XByteArray_hexval(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

XByteArray* XByteArray_toPercentEncoding(const XByteArray* array)
{
    XByteArray* out = XByteArray_create();
    if (!array || !out) return out;
    size_t n = XByteArray_size_base((XByteArray*)array);
    const uint8_t* d = XByteArray_data((XByteArray*)array);
    const char* hex = "0123456789ABCDEF";
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = d[i];
        bool safe = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                 || c == '-' || c == '.' || c == '_' || c == '~';
        if (safe) {
            XByteArray_push_back_1(out, c);
        } else {
            uint8_t triplet[3] = { '%', (uint8_t)hex[(c >> 4) & 0xF], (uint8_t)hex[c & 0xF] };
            XByteArray_push_back_2(out, (const char*)triplet, 3);
        }
    }
    return out;
}

XByteArray* XByteArray_fromPercentEncoding(const XByteArray* array)
{
    XByteArray* out = XByteArray_create();
    if (!array || !out) return out;
    size_t n = XByteArray_size_base((XByteArray*)array);
    const uint8_t* d = XByteArray_data((XByteArray*)array);
    for (size_t i = 0; i < n; ) {
        uint8_t c = d[i];
        if (c == '%' && i + 2 < n) {
            int hi = XByteArray_hexval(d[i+1]);
            int lo = XByteArray_hexval(d[i+2]);
            if (hi >= 0 && lo >= 0) {
                uint8_t b = (uint8_t)((hi << 4) | lo);
                XByteArray_push_back_1(out, b);
                i += 3;
                continue;
            }
        }
        if (c == '+') { XByteArray_push_back_1(out, ' '); ++i; continue; }
        XByteArray_push_back_1(out, c);
        ++i;
    }
    return out;
}

/* ---- compare with case sensitivity ---- */
int32_t XByteArray_compareCS(const XByteArray* lhs, const XByteArray* rhs, int cs)
{
    /* 委托给 XByteArrayView_compare */
    XByteArrayView lv = XByteArrayView_create_bytearray(lhs);
    XByteArrayView rv = XByteArrayView_create_bytearray(rhs);
    return XByteArrayView_compare(&lv, &rv, cs);
}

#endif
