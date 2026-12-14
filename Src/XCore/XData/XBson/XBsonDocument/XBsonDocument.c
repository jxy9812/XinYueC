#include "XBsonDocument.h"
#include "XBsonArray.h"
#include "XJsonObject.h"
#include "XMemory.h"
#include "XVariantTypeOps.h"
#include <limits.h>
#include <string.h>

XVARIANT_TYPE_OPS_DEFINE(XBsonDocument, sizeof(XBsonDocument), XClass_copy_base,
	XClass_move_base, XBsonDocument_clear_base, XClass_deinit_base,
	NULL, "XBsonDocument");

/* BSON 文档保持元素原始顺序，并允许同名键重复出现。 */
static bool XBsonDocument_keyEquals(const XString* left, const XString* right)
{
	return left && right && XString_compare(left, right) == XCompare_Equality;
}

/* 库内无 memchr 原语（string.h 白名单仅 memcpy/memset/memmove/memcmp），
   本地扫描检测缓冲区内嵌 NUL，避免越白名单依赖（外部依赖约束）。 */
static bool XBsonDocument_bufferHasNul(const char* data, size_t length)
{
	for (size_t i = 0; i < length; ++i) {
		if (data[i] == '\0') return true;
	}
	return false;
}

void XBsonElement_init(XBsonElement* element)
{
	if (!element) return;
	XMemset(element, 0, sizeof(*element));
	XString_init(&element->m_key);
	XBsonValue_init(&element->m_value, (XBsonType)0);
}

void XBsonElement_deinit(XBsonElement* element)
{
	if (!element) return;
	if (!XClassIsVtableNull(&element->m_key))
		XClassDeinit(&element->m_key);
	XBsonValue_deinit(&element->m_value);
}

void XBsonElement_copy(XBsonElement* dest, const XBsonElement* src)
{
	if (!dest || !src || dest == src) return;
	if (XClassIsVtableNull(&dest->m_key))
		XString_init(&dest->m_key);
	else
		XClassDeinit(&dest->m_key);
	XClassCopy(&dest->m_key, &src->m_key);
	XBsonValue_copy(&dest->m_value, &src->m_value);
}

void XBsonElement_move(XBsonElement* dest, XBsonElement* src)
{
	if (!dest || !src || dest == src) return;
	if (XClassIsVtableNull(&dest->m_key))
		XString_init(&dest->m_key);
	else
		XClassDeinit(&dest->m_key);
	XClassMove(&dest->m_key, &src->m_key);
	XBsonValue_move(&dest->m_value, &src->m_value);
}

const XString* XBsonElement_key_const(const XBsonElement* element)
{
	return element ? &element->m_key : NULL;
}

const XBsonValue* XBsonElement_value_const(const XBsonElement* element)
{
	return element ? &element->m_value : NULL;
}

XBsonValue* XBsonElement_value(XBsonElement* element)
{
	return element ? &element->m_value : NULL;
}

XBsonDocument* XBsonDocument_create_ex(XMemoryType memory)
{
	XBsonDocument* doc = (XBsonDocument*)XMemory_malloc(sizeof(XBsonDocument), memory);
	if (!doc) return NULL;
	XBsonDocument_init(doc);
	Set_Class_Memory(doc, memory); Set_Class_IsHeap(doc, true);
	return doc;
}

XBsonDocument* XBsonDocument_create_copy(const XBsonDocument* other)
{
	if (!other) return NULL;
	XBsonDocument* doc = XBsonDocument_create();
	if (!doc) return NULL;
	XClassCopy(doc, other);
	return doc;
}

XBsonDocument* XBsonDocument_create_move(XBsonDocument* other)
{
	if (!other) return NULL;
	XBsonDocument* doc = XBsonDocument_create();
	if (!doc) return NULL;
	XClassMove(doc, other);
	return doc;
}

void XBsonDocument_init(XBsonDocument* doc)
{
	if (!doc) return;
	XVector_init((XVector*)doc, sizeof(XBsonElement), true);
	XContainerSetDataCopyMethod(doc, XBsonElement_copy);
	XContainerSetDataMoveMethod(doc, XBsonElement_move);
	XContainerSetDataDeinitMethod(doc, XBsonElement_deinit);
}

/* 有序元素追加和兼容旧 insert 接口。 */
bool XBsonDocument_append(XBsonDocument* doc, const XString* key,
                          const XBsonValue* value)
{
	const char* key_utf8 = key ? XString_toUtf8(key) : NULL;
	size_t key_length = key ? XString_toUtf8_length(key) : 0;
	if (!doc || !key || !value || !key_utf8 ||
		XBsonDocument_bufferHasNul(key_utf8, key_length))
		return false;
	XBsonElement element;
	XBsonElement_init(&element);
	XClassCopy(&element.m_key, key);
	XBsonValue_copy(&element.m_value, value);
	bool result = XVector_push_back_move_1_base((XVector*)doc, &element);
	XBsonElement_deinit(&element);
	return result;
}

bool XBsonDocument_append_move(XBsonDocument* doc, XString* key,
                               XBsonValue* value)
{
	const char* key_utf8 = key ? XString_toUtf8(key) : NULL;
	size_t key_length = key ? XString_toUtf8_length(key) : 0;
	if (!doc || !key || !value || !key_utf8 ||
		XBsonDocument_bufferHasNul(key_utf8, key_length))
		return false;
	XBsonElement element;
	XBsonElement_init(&element);
	XClassMove(&element.m_key, key);
	XBsonValue_move(&element.m_value, value);
	bool result = XVector_push_back_move_1_base((XVector*)doc, &element);
	XBsonElement_deinit(&element);
	return result;
}

bool XBsonDocument_insert_base(XBsonDocument* doc, const XString* key,
                               const XBsonValue* value)
{
	return XBsonDocument_append(doc, key, value);
}

bool XBsonDocument_insert_move_base(XBsonDocument* doc, XString* key,
                                    XBsonValue* value)
{
	return XBsonDocument_append_move(doc, key, value);
}

static bool XBsonDocument_appendUtf8(XBsonDocument* doc, const char* key,
                                     const XBsonValue* value, bool moveValue)
{
	if (!doc || !key || !value) return false;
	XString_Init_Utf8(name, key);
	bool result = moveValue
		? XBsonDocument_append_move(doc, name, (XBsonValue*)value)
		: XBsonDocument_append(doc, name, value);
	XClassDeinit(name);
	return result;
}

/**
 * @brief 指针接管追加的公共实现。
 * @details 调用即接管 value 的内容：成功时 value 已被移空；失败时资源由
 *          element 或本函数释放，调用方不得再访问源对象。
 */
static bool XBsonDocument_appendRefValue(XBsonDocument* doc, const char* key,
                                         XBsonValue* value)
{
	XString_Init_Utf8(name, key);
	const char* key_utf8 = XString_toUtf8(name);
	size_t key_length = XString_toUtf8_length(name);
	if (!key_utf8 || XBsonDocument_bufferHasNul(key_utf8, key_length)) {
		XClassDeinit(name);
		XBsonValue_deinit(value);
		return false;
	}
	XBsonElement element;
	XBsonElement_init(&element);
	XClassMove(&element.m_key, name);
	XBsonValue_move(&element.m_value, value);
	bool result = XVector_push_back_move_1_base((XVector*)doc, &element);
	/* push 失败时 element 仍持有资源，由 deinit 释放；成功时已被移空。 */
	XBsonElement_deinit(&element);
	XClassDeinit(name);
	return result;
}

bool XBsonDocument_insert_keyUtf8_string_ref(XBsonDocument* doc,
                                             const char* key,
                                             XString* strValue)
{
	XBsonValue value;
	if (!strValue)
		return false;   /* NULL 入参不接管（AGENTS.md set/insert*_ref 三态） */
	XMemset(&value, 0, sizeof(value));
	value.type = XBSON_TYPE_STRING;
	value.data.str = strValue;   /* 指针接管：零分配 */
	if (!doc || !key) {
		/* 接管即失所有权 ⇒ 参数非法时的失败也由被调方释放（头注契约）。 */
		XBsonValue_deinit(&value);
		return false;
	}
	return XBsonDocument_appendRefValue(doc, key, &value);
}

bool XBsonDocument_insert_keyUtf8_array_ref(XBsonDocument* doc,
                                            const char* key,
                                            XBsonArray* array)
{
	XBsonValue value;
	if (!array)
		return false;   /* NULL 入参不接管 */
	XMemset(&value, 0, sizeof(value));
	value.type = XBSON_TYPE_ARRAY;
	value.data.arr = array;      /* 指针接管：零分配 */
	if (!doc || !key) {
		XBsonValue_deinit(&value);
		return false;
	}
	return XBsonDocument_appendRefValue(doc, key, &value);
}

bool XBsonDocument_insert_keyUtf8_document_ref(XBsonDocument* doc,
                                               const char* key,
                                               XBsonDocument* newDoc)
{
	XBsonValue value;
	if (!newDoc)
		return false;   /* NULL 入参不接管 */
	XMemset(&value, 0, sizeof(value));
	value.type = XBSON_TYPE_DOCUMENT;
	value.data.doc = newDoc;     /* 指针接管：零分配 */
	if (!doc || !key) {
		XBsonValue_deinit(&value);
		return false;
	}
	return XBsonDocument_appendRefValue(doc, key, &value);
}

bool XBsonDocument_insert_keyUtf8_value(XBsonDocument* doc, const char* key,
                                        XBsonValue* value)
{
	return XBsonDocument_appendUtf8(doc, key, value, false);
}

bool XBsonDocument_insert_keyUtf8_value_move(XBsonDocument* doc,
                                             const char* key,
                                             XBsonValue* value)
{
	return XBsonDocument_appendUtf8(doc, key, value, true);
}

bool XBsonDocument_insert_keyUtf8_double(XBsonDocument* doc, const char* key,
                                         double d)
{
	if (!doc || !key) return false;
	XBsonValue_Init(value, XBSON_TYPE_DOUBLE);
	value->data.dbl = d;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_deinit(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_int32(XBsonDocument* doc, const char* key,
                                        int32_t i)
{
	if (!doc || !key) return false;
	XBsonValue_Init(value, XBSON_TYPE_INT32);
	value->data.int32 = i;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_deinit(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_int64(XBsonDocument* doc, const char* key,
                                        int64_t i)
{
	if (!doc || !key) return false;
	XBsonValue_Init(value, XBSON_TYPE_INT64);
	value->data.int64 = i;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_deinit(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_string(XBsonDocument* doc, const char* key,
                                         const XString* strValue)
{
	if (!doc || !key || !strValue) return false;
	XBsonValue* value = XBsonValue_create_string(strValue);
	if (!value) return false;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_string_move(XBsonDocument* doc,
                                              const char* key,
                                              XString* strValue)
{
	if (!doc || !key || !strValue) return false;
	XBsonValue* value = XBsonValue_create_string(strValue);
	if (!value) return false;
	XClassDelete(value->data.str);
	value->data.str = XString_create_move(strValue);
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_utf8(XBsonDocument* doc, const char* key,
                                       const char* utf8)
{
	if (!doc || !key || !utf8) return false;
	XBsonValue* value = XBsonValue_create(XBSON_TYPE_STRING);
	if (!value) return false;
	XBsonValue_setString_utf8(value, utf8);
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_null(XBsonDocument* doc, const char* key)
{
	if (!doc || !key) return false;
	XBsonValue* value = XBsonValue_create_null();
	if (!value) return false;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_bool(XBsonDocument* doc, const char* key,
                                       bool b)
{
	if (!doc || !key) return false;
	XBsonValue* value = XBsonValue_create_bool(b);
	if (!value) return false;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_array(XBsonDocument* doc, const char* key,
                                        const XBsonArray* array)
{
	if (!doc || !key || !array) return false;
	XBsonValue* value = XBsonValue_create_array(array);
	if (!value) return false;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_array_move(XBsonDocument* doc,
                                             const char* key,
                                             XBsonArray* array)
{
	if (!doc || !key || !array) return false;
	XBsonValue* value = XBsonValue_create(XBSON_TYPE_ARRAY);
	if (!value) return false;
	XClassMove(value->data.arr, array);
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_document(XBsonDocument* doc, const char* key,
                                           const XBsonDocument* newDoc)
{
	if (!doc || !key || !newDoc) return false;
	XBsonValue* value = XBsonValue_create_document(newDoc);
	if (!value) return false;
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_keyUtf8_document_move(XBsonDocument* doc,
                                                const char* key,
                                                XBsonDocument* newDoc)
{
	if (!doc || !key || !newDoc) return false;
	XBsonValue* value = XBsonValue_create(XBSON_TYPE_DOCUMENT);
	if (!value) return false;
	XClassMove(value->data.doc, newDoc);
	bool result = XBsonDocument_insert_keyUtf8_value_move(doc, key, value);
	XBsonValue_delete(value);
	return result;
}

bool XBsonDocument_insert_value_move(XBsonDocument* doc, const XString* key,
                                     XBsonValue* value)
{
	if (!doc || !key || !value) return false;
	XString* key_copy = XString_create_copy(key);
	if (!key_copy) return false;
	bool result = XBsonDocument_append_move(doc, key_copy, value);
	XClassDelete(key_copy);
	return result;
}

XBsonElement* XBsonDocument_at_base(XBsonDocument* doc, int64_t index)
{
	return (XBsonElement*)XVector_at_base((const XVector*)doc, index);
}

const XBsonElement* XBsonDocument_at_const(const XBsonDocument* doc,
                                           int64_t index)
{
	return (const XBsonElement*)XVector_at_base((const XVector*)doc, index);
}

int64_t XBsonDocument_indexOf(const XBsonDocument* doc, const XString* key)
{
	if (!doc || !key) return -1;
	for (size_t i = 0; i < XBsonDocument_size_base(doc); ++i) {
		const XBsonElement* element = XBsonDocument_at_const(doc, (int64_t)i);
		if (element && XBsonDocument_keyEquals(&element->m_key, key))
			return (int64_t)i;
	}
	return -1;
}

XBsonValue* XBsonDocument_value_base(XBsonDocument* doc, const XString* key)
{
	int64_t index = XBsonDocument_indexOf(doc, key);
	XBsonElement* element = index >= 0 ? XBsonDocument_at_base(doc, index) : NULL;
	return element ? &element->m_value : NULL;
}

XBsonValue* XBsonDocument_value_keyUtf8(const XBsonDocument* doc, const char* key)
{
	if (!doc || !key) return NULL;
	XString_Init_Utf8(name, key);
	XBsonValue* value = XBsonDocument_value_base((XBsonDocument*)doc, name);
	XClassDeinit(name);
	return value;
}

XBsonValue* XBsonDocument_value_copy_keyUtf8(const XBsonDocument* doc,
                                             const char* key)
{
	if (!doc || !key) return NULL;
	XString_Init_Utf8(name, key);
	XBsonValue* value = XBsonDocument_value_base((XBsonDocument*)doc, name);
	XClassDeinit(name);
	return value ? XBsonValue_create_copy(value) : NULL;
}

size_t XBsonDocument_count_keyUtf8(const XBsonDocument* doc, const char* key)
{
	if (!doc || !key) return 0;
	XString_Init_Utf8(name, key);
	size_t count = 0;
	for (size_t i = 0; i < XBsonDocument_size_base(doc); ++i) {
		const XBsonElement* element = XBsonDocument_at_const(doc, (int64_t)i);
		if (element && XBsonDocument_keyEquals(&element->m_key, name)) ++count;
	}
	XClassDeinit(name);
	return count;
}

bool XBsonDocument_contains_keyUtf8(const XBsonDocument* doc, const char* key)
{
	return XBsonDocument_count_keyUtf8(doc, key) != 0;
}

bool XBsonDocument_removeAt(XBsonDocument* doc, int64_t index)
{
	if (!doc || index < 0 || (size_t)index >= XBsonDocument_size_base(doc))
		return false;
	XVector_removeAt_base((XVector*)doc, index);
	return true;
}

bool XBsonDocument_remove_keyUtf8(XBsonDocument* doc, const char* key)
{
	if (!doc || !key) return false;
	XString_Init_Utf8(name, key);
	int64_t index = XBsonDocument_indexOf(doc, name);
	XClassDeinit(name);
	return XBsonDocument_removeAt(doc, index);
}

size_t XBsonDocument_removeAll_keyUtf8(XBsonDocument* doc, const char* key)
{
	if (!doc || !key) return 0;
	XString_Init_Utf8(name, key);
	size_t removed = 0;
	for (size_t i = XBsonDocument_size_base(doc); i > 0; --i) {
		const XBsonElement* element = XBsonDocument_at_const(doc, (int64_t)(i - 1));
		if (element && XBsonDocument_keyEquals(&element->m_key, name)) {
			XVector_removeAt_base((XVector*)doc, (int64_t)(i - 1));
			++removed;
		}
	}
	XClassDeinit(name);
	return removed;
}

static void XBsonDocument_stringCopy(void* dest, const void* src)
{
	XString* d = (XString*)dest;
	if (!d || !src) return;
	if (XClassIsVtableNull(d)) XString_init(d);
	else XClassDeinit(d);
	XClassCopy(d, (const XString*)src);
}

static void XBsonDocument_stringMove(void* dest, void* src)
{
	XString* d = (XString*)dest;
	if (!d || !src) return;
	if (XClassIsVtableNull(d)) XString_init(d);
	else XClassDeinit(d);
	XClassMove(d, (XString*)src);
}

static void XBsonDocument_stringDeinit(void* data)
{
	if (data) XClassDeinit((XString*)data);
}

XVector* XBsonDocument_keys_base(const XBsonDocument* doc)
{
	if (!doc) return NULL;
	XVector* keys = XVector_create(sizeof(XString));
	if (!keys) return NULL;
	XContainerSetDataCopyMethod(keys, XBsonDocument_stringCopy);
	XContainerSetDataMoveMethod(keys, XBsonDocument_stringMove);
	XContainerSetDataDeinitMethod(keys, XBsonDocument_stringDeinit);
	for (size_t i = 0; i < XBsonDocument_size_base(doc); ++i) {
		const XBsonElement* element = XBsonDocument_at_const(doc, (int64_t)i);
		if (!element || !XVector_append_1_base(keys, (void*)&element->m_key)) {
			XClassDelete(keys);
			return NULL;
		}
	}
	return keys;
}

XJsonObject* XBsonDocument_toJsonObject(const XBsonDocument* bson_obj)
{
	if (!bson_obj) return NULL;
	XJsonObject* json_obj = XJsonObject_create();
	if (!json_obj) return NULL;
	for (size_t i = 0; i < XBsonDocument_size_base(bson_obj); ++i) {
		const XBsonElement* element = XBsonDocument_at_const(bson_obj, (int64_t)i);
		XJsonValue* json_val = element ? XBsonValue_to_json(&element->m_value) : NULL;
		if (!element || !json_val) continue;
		const char* key = XString_toUtf8(&element->m_key);
		if (XJsonObject_contains_keyUtf8(json_obj, key))
			XJsonObject_remove_keyUtf8(json_obj, key);
		if (!XJsonObject_insert_value_move(json_obj, &element->m_key, json_val)) {
			XJsonValue_delete(json_val);
			XClassDelete(json_obj);
			return NULL;
		}
		XJsonValue_delete(json_val);
	}
	return json_obj;
}

/* JSON 对象没有重复键，转换到 BSON 时仅生成一个同名元素。 */
XBsonDocument* XBsonDocument_fromJsonObject(const XJsonObject* json_obj)
{
	if (!json_obj) return NULL;
	XBsonDocument* bson_obj = XBsonDocument_create();
	if (!bson_obj) return NULL;
	for_each_iterator(json_obj, XMap, it) {
		XPair* pair = XMap_iterator_data(&it);
		const XString* key = XPair_first(pair);
		const XJsonValue* json_val = XPair_second(pair);
		XBsonValue* bson_val = XBsonValue_from_json(json_val);
		if (!bson_val || !XBsonDocument_append(bson_obj, key, bson_val)) {
			XBsonValue_delete(bson_val);
			XClassDelete(bson_obj);
			return NULL;
		}
		XBsonValue_delete(bson_val);
	}
	return bson_obj;
}

XByteArray* XBsonDocument_toJson(const XBsonDocument* bson_doc,
                                 XJsonDocumentFormat format)
{
	if (!bson_doc) return NULL;
	XJsonObject* json_obj = XBsonDocument_toJsonObject(bson_doc);
	if (!json_obj) return NULL;
	XByteArray* json = XJsonObject_toJson(json_obj, format);
	XClassDelete(json_obj);
	return json;
}

XString* XBsonDocument_toJson_string(const XBsonDocument* bson_doc,
                                     XJsonDocumentFormat format)
{
	if (!bson_doc) return NULL;
	XJsonObject* json_obj = XBsonDocument_toJsonObject(bson_doc);
	if (!json_obj) return NULL;
	XString* json = XJsonObject_toString(json_obj, format);
	XClassDelete(json_obj);
	return json;
}

XByteArray* XBsonDocument_toBson(const XBsonDocument* doc)
{
	if (!doc) return NULL;
	XByteArray* bytes = XByteArray_create();
	if (!bytes || !XByteArray_resize_base(bytes, 4)) {
		XClassDelete(bytes);
		return NULL;
	}
	for (size_t i = 0; i < XBsonDocument_size_base(doc); ++i) {
		const XBsonElement* element = XBsonDocument_at_const(doc, (int64_t)i);
		if (!element || !XBsonValue_serialize(&element->m_value,
				XString_toUtf8(&element->m_key), bytes)) {
			XClassDelete(bytes);
			return NULL;
		}
	}
	if (!XByteArray_push_back_1(bytes, 0x00) ||
		XByteArray_size_base(bytes) > INT32_MAX) {
		XClassDelete(bytes);
		return NULL;
	}
	uint32_t length = (uint32_t)XByteArray_size_base(bytes);
	XMemory_write_data(XContainerDataAddr(bytes), XBYTE_ORDER_LITTLE_ENDIAN,
		&length, sizeof(length));
	return bytes;
}

/* 解析完整 BSON 文档；失败时目标文档始终保持为空。 */
XBsonDocument* XBsonDocument_fromBson(XByteArray* data)
{
	if (!data || XByteArray_size_base(data) < 5) return NULL;
	XBsonDocument* doc = XBsonDocument_create();
	if (!doc) return NULL;
	if (!XBsonDocument_from_bytes(doc, XContainerDataAddr(data),
		XByteArray_size_base(data))) {
		XClassDelete(doc);
		return NULL;
	}
	return doc;
}

bool XBsonDocument_from_bytes(XBsonDocument* doc, const uint8_t* data,
                              size_t size)
{
	if (!doc) return false;
	XBsonDocument_clear_base(doc);
	if (!data || size < 5 || size > INT32_MAX) return false;
	uint32_t length = 0;
	XMemory_read_data(data, XBYTE_ORDER_LITTLE_ENDIAN, &length, sizeof(length));
	if (length != size || length < 5 || data[length - 1] != 0x00) return false;

	const uint8_t* ptr = data + sizeof(uint32_t);
	const uint8_t* end = data + length - 1;
	while (ptr < end) {
		XString* key = NULL;
		XBsonValue* value = XBsonValue_deserialize(&ptr, end, &key);
		if (!value || !key || !XBsonDocument_append_move(doc, key, value)) {
			XClassDelete(key);
			XBsonValue_delete(value);
			XBsonDocument_clear_base(doc);
			return false;
		}
		XClassDelete(key);
		XBsonValue_delete(value);
	}
	if (ptr != end) {
		XBsonDocument_clear_base(doc);
		return false;
	}
	return true;
}

static bool XBsonDocument_insertVariant(XVariantMap* map,
                                        const XString* key, XVariant* value)
{
	if (!map || !key || !value) return false;
	if (XMap_contains(map, key)) XMap_remove_base(map, key);
	return XMap_insert_valueMove_base(map, key, value);
}

XVariantMap* XBsonDocument_toVariantMap(const XBsonDocument* doc)
{
	if (!doc) return NULL;
	XVariantMap* map = XMap_create_XVariantMap();
	if (!map) return NULL;
	for (size_t i = 0; i < XBsonDocument_size_base(doc); ++i) {
		const XBsonElement* element = XBsonDocument_at_const(doc, (int64_t)i);
		XVariant* value = element ? XBsonValue_toVariant(&element->m_value) : NULL;
		if (!element || !value || !XBsonDocument_insertVariant(map,
			&element->m_key, value)) {
			XClassDelete(value);
			XClassDelete(map);
			return NULL;
		}
		XClassDelete(value);
	}
	return map;
}

XVariantMap* XBsonDocument_toVariantMap_move(XBsonDocument* doc)
{
	if (!doc) return NULL;
	XVariantMap* map = XMap_create_XVariantMap();
	if (!map) return NULL;
	for (size_t i = 0; i < XBsonDocument_size_base(doc); ++i) {
		XBsonElement* element = XBsonDocument_at_base(doc, (int64_t)i);
		XVariant* value = element ? XBsonValue_toVariant_move(&element->m_value) : NULL;
		if (!element || !value || !XBsonDocument_insertVariant(map,
			&element->m_key, value)) {
			XClassDelete(value);
			XClassDelete(map);
			return NULL;
		}
		XClassDelete(value);
	}
	XBsonDocument_clear_base(doc);
	return map;
}

XVariant* XBsonDocument_toVariant(const XBsonDocument* doc)
{
	if (!doc) return NULL;
	XVariant* var = XVariant_create(NULL, sizeof(XBsonDocument),
		XVariantType_BsonDocument);
	if (!var || !var->m_data) {
		XClassDelete(var);
		return NULL;
	}
	XBsonDocument_init((XBsonDocument*)var->m_data);
	XClassCopy((XBsonDocument*)var->m_data, doc);
	return var;
}

XVariant* XBsonDocument_toVariant_move(XBsonDocument* doc)
{
	if (!doc) return NULL;
	XVariant* var = XVariant_create(NULL, sizeof(XBsonDocument),
		XVariantType_BsonDocument);
	if (!var || !var->m_data) {
		XClassDelete(var);
		return NULL;
	}
	XBsonDocument_init((XBsonDocument*)var->m_data);
	XClassMove((XBsonDocument*)var->m_data, doc);
	return var;
}

XVariant* XBsonDocument_toVariant_ref(XBsonDocument* doc)
{
	if (!doc) return NULL;
	XVariant* var = XVariant_create(NULL, 0, XVariantType_BsonDocument);
	if (!var) return NULL;
	XVariant_setDataRef(var, doc, sizeof(XBsonDocument), XVariantType_BsonDocument);
	return var;
}

XBsonDocument* XBsonDocument_fromVariant(const XVariant* variant)
{
	XBsonDocument* source = (XBsonDocument*)XVariant_toRef(variant, XVariantType_BsonDocument);
	return source ? XBsonDocument_create_copy(source) : NULL;
}

XBsonDocument* XBsonDocument_fromVariant_ref(const XVariant* variant)
{
	return (XBsonDocument*)XVariant_toRef(variant, XVariantType_BsonDocument);
}

static bool XBsonDocument_prepareVariant(XVariant* variant)
{
	if (!variant)
		return false;
	if (variant->m_type != XVariantType_BsonDocument ||
		!variant->m_data || variant->m_dataSize != sizeof(XBsonDocument)) {
		if (variant->m_data)
			XClassDeinit(variant);
		variant->m_data = XMalloc_System(sizeof(XBsonDocument));
		if (!variant->m_data)
			return false;
		variant->m_dataSize = sizeof(XBsonDocument);
		XBsonDocument_init((XBsonDocument*)variant->m_data);
		variant->m_type = XVariantType_BsonDocument;
	}
	return true;
}

void XBsonDocument_setVariant(XVariant* variant, const XBsonDocument* doc)
{
	if (doc && XBsonDocument_prepareVariant(variant))
		XClassCopy((XBsonDocument*)variant->m_data, doc);
}

void XBsonDocument_setVariant_move(XVariant* variant, XBsonDocument* doc)
{
	if (doc && XBsonDocument_prepareVariant(variant))
		XClassMove((XBsonDocument*)variant->m_data, doc);
}

void XBsonDocument_setVariant_ref(XVariant* variant, XBsonDocument* doc)
{
	if (!variant || !doc)
		return;
	XVariant_setDataRef(variant, doc, sizeof(XBsonDocument), XVariantType_BsonDocument);
}
