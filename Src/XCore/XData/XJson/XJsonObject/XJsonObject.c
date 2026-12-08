#include "XJsonObject.h"
#include "XJsonArray.h"
#include "XJsonDocument.h"
#include "XMemory.h"
#include "XVariantTypeOps.h"
#include "XMap.h"
#include "XHashMap.h"
#include "XVector.h"
#include "XStack.h"

int32_t XJsonObject_compare(const XJsonObject* lhs, const XJsonObject* rhs)
{
    return XJsonObject_equals(lhs, rhs)
        ? XCompare_Equality : XCompare_Other;
}

XVARIANT_TYPE_OPS_DEFINE(XJsonObject, sizeof(XJsonObject), XClass_copy_base,
	XClass_move_base, XJsonObject_clear_base, XClass_deinit_base,
	XJsonObject_compare, "XJsonObject");

XJsonObject* XJsonObject_create_ex(XMemoryType memory)
{
	XJsonObject* object = (XJsonObject*)XMemory_malloc(sizeof(XJsonObject), memory);
	if (!object)
		return NULL;
    XJsonObject_init(object);
    Set_Class_Memory(object, memory); Set_Class_IsHeap(object, true);
	return object;
}

XJsonObject* XJsonObject_create_copy(XJsonObject* copy)
{
    XJsonObject* object = XJsonObject_create();
    if (object && copy)
        XClassCopy(object, copy);
    return object;
}

XJsonObject* XJsonObject_create_move(XJsonObject* move)
{
    XJsonObject* object = XJsonObject_create();
    if (object && move)
        XClassMove(object, move);
    return object;
}

void XJsonObject_init(XJsonObject* object)
{
    if (object == NULL)
        return;
    XMap_init(object, sizeof(XString), sizeof(XJsonValue), XString_compare, true);

    XMapBaseSetKeyCopyMethod(object, XClass_copy_base);
    XMapBaseSetKeyMoveMethod(object, XClass_move_base);
    XMapBaseSetKeyDeinitMethod(object, XClass_deinit_base);

    XContainerSetDataCopyMethod(object, XJsonValue_copy);
    XContainerSetDataMoveMethod(object, XJsonValue_move);
    XContainerSetDataDeinitMethod(object, XJsonValue_deinit);
}

bool XJsonObject_insert_keyUtf8_value(XJsonObject* object, const char* key, XJsonValue* value)
{
    if (object == NULL || key == NULL || value == NULL)
        return false;
    XString_Init_Utf8(str, key);
    bool ret=XMap_insert_keyMove_base(object, str, value);
    XClassDeinit(str);
    return ret;
}

bool XJsonObject_insert_keyUtf8_value_move(XJsonObject* object, const char* key, XJsonValue* value)
{
    if (object == NULL || key == NULL || value == NULL)
        return false;
    XString_Init_Utf8(str, key);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    return ret;
}

bool XJsonObject_insert_keyUtf8_double(XJsonObject* object, const char* key, double d)
{
    if (object == NULL || key == NULL )
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Double);
    value->data.number = d;
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_int(XJsonObject* object, const char* key, int64_t i)
{
    if (object == NULL || key == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Int);
    value->data.integer = i;
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_string(XJsonObject* object, const char* key, const XString* strValue)
{
    if (object == NULL || key == NULL || strValue == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_String);
    value->data.string = XString_create_copy(strValue);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_string_move(XJsonObject* object, const char* key, XString* strValue)
{
    if (object == NULL || key == NULL || strValue == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_String);
    /* 与全框架 *_move 语义统一：内容转移到目标，源留空壳，壳仍归调用方
       释放。不要直接把 strValue 指针交给 map——插入失败时源会被本函数
       释放，调用方既无法感知也无法继续使用。 */
    value->data.string = XString_create_move(strValue);
    if (value->data.string == NULL) {
        XClassDeinit(str);
        XJsonValue_deinit(value);
        return false;
    }
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

/**
 * @brief 指针接管插入的公共实现。
 * @details 调用即接管 value 的内容：成功时 value 已被移空；失败时 value
 *          仍持有入参（或已被 map 内部释放并清零），统一由这里 deinit。
 */
static bool XJsonObject_insertRefValue(XJsonObject* object, const char* key,
                                       XJsonValue* value)
{
    XString_Init_Utf8(str, key);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XJsonValue_deinit(value);
    XClassDeinit(str);
    return ret;
}

bool XJsonObject_insert_keyUtf8_string_ref(XJsonObject* object, const char* key,
                                           XString* strValue)
{
    if (strValue == NULL)
        return false;   /* NULL 入参不接管（AGENTS.md set/insert*_ref 三态） */
    XJsonValue_Init(value, XJsonValue_String);
    value->data.string = strValue;   /* 指针接管：零分配 */
    if (object == NULL || key == NULL) {
        /* 接管即失所有权 ⇒ 参数非法时的失败也由被调方释放（头注契约）。 */
        XJsonValue_deinit(value);
        return false;
    }
    return XJsonObject_insertRefValue(object, key, value);
}

bool XJsonObject_insert_keyUtf8_array_ref(XJsonObject* object, const char* key,
                                          XJsonArray* array)
{
    if (array == NULL)
        return false;
    XJsonValue_Init(value, XJsonValue_Array);
    value->data.array = array;       /* 指针接管：零分配 */
    if (object == NULL || key == NULL) {
        XJsonValue_deinit(value);
        return false;
    }
    return XJsonObject_insertRefValue(object, key, value);
}

bool XJsonObject_insert_keyUtf8_object_ref(XJsonObject* object, const char* key,
                                           XJsonObject* valueObj)
{
    if (valueObj == NULL)
        return false;
    XJsonValue_Init(value, XJsonValue_Object);
    value->data.object = valueObj;   /* 指针接管：零分配 */
    if (object == NULL || key == NULL) {
        XJsonValue_deinit(value);
        return false;
    }
    return XJsonObject_insertRefValue(object, key, value);
}

bool XJsonObject_insert_keyUtf8_utf8(XJsonObject* object, const char* key, const char* utf8)
{
    if (object == NULL || key == NULL || utf8 == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_String);
    value->data.string = XString_create_utf8(utf8);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_null(XJsonObject* object, const char* key)
{
    if (object == NULL || key == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Null);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_bool(XJsonObject* object, const char* key, bool b)
{
    if (object == NULL || key == NULL )
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Bool);
    value->data.boolean=b;
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_array(XJsonObject* object, const char* key, const XJsonArray* array)
{
    if (object == NULL || key == NULL || array == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Array);
    value->data.array = XJsonArray_create_copy(array);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_array_move(XJsonObject* object, const char* key, XJsonArray* array)
{
    if (object == NULL || key == NULL || array == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Array);
    value->data.array = XJsonArray_create_move(array);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_object(XJsonObject* object, const char* key, const XJsonObject* val)
{
    if (object == NULL || key == NULL || val == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Object);
    value->data.object = XJsonObject_create_copy(val);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_keyUtf8_object_move(XJsonObject* object, const char* key, XJsonObject* val)
{
    if (object == NULL || key == NULL || val == NULL)
        return false;
    XString_Init_Utf8(str, key);
    XJsonValue_Init(value, XJsonValue_Object);
    value->data.object = XJsonObject_create_move(val);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    XJsonValue_deinit(value);
    return ret;
}

bool XJsonObject_insert_value_move(XJsonObject* object, const XString* key, XJsonValue* value)
{
    if (object == NULL || key == NULL || value == NULL)
        return false;
    XString_Init_Utf8(str, NULL);
    XString_assign(str,key);
    bool ret = XJsonObject_insert_move_base(object, str, value);
    XClassDeinit(str);
    return ret;
}

bool XJsonObject_remove_keyUtf8(XJsonObject* object, const char* key)
{
    if (object == NULL || key == NULL)
        return false;
    XString_Init_Utf8(str,key);
    bool ret = XJsonObject_remove_base(object,str);
    XClassDeinit(str);
    return ret;
}

const XJsonValue* XJsonObject_value_keyUtf8(const XJsonObject* object,
                                            const char* key)
{
    XJsonValue* value;
    XString* string;
    if (!object || !key)
        return NULL;
    string = XString_create_utf8(key);
    if (!string)
        return NULL;
    value = XJsonObject_value_base((XJsonObject*)object, string);
    XClassDelete(string);
    return value;   /* 借用：指向对象内部，调用方不得释放/长期持有 */
}

XJsonValue* XJsonObject_value_copy_keyUtf8(const XJsonObject* object,
                                           const char* key)
{
    const XJsonValue* value = XJsonObject_value_keyUtf8(object, key);
    return value ? XJsonValue_create_copy((XJsonValue*)value) : NULL;
}

bool XJsonObject_contains_keyUtf8(const XJsonObject* object, const char* key)
{
    XString* string;
    bool contains;
    if (!object || !key)
        return false;
    string = XString_create_utf8(key);
    if (!string)
        return false;
    contains = XJsonObject_contains(object, string);
    XClassDelete(string);
    return contains;
}

XJsonValue* XJsonObject_take_keyUtf8(XJsonObject* object, const char* key)
{
    const XJsonValue* borrowed = XJsonObject_value_keyUtf8(object, key);
    XJsonValue* value;
    if (!borrowed)
        return XJsonValue_create_undefined();
    /* 先拷贝再移除：remove 会使借用指针失效。 */
    value = XJsonValue_create_copy((XJsonValue*)borrowed);
    if (!value)
        return XJsonValue_create_undefined();
    if (!XJsonObject_remove_keyUtf8(object, key)) {
        XJsonValue_delete(value);
        return XJsonValue_create_undefined();
    }
    return value;
}

bool XJsonObject_equals(const XJsonObject* left, const XJsonObject* right)
{
    XVector* keys;
    size_t index;
    bool equal = true;
    if (left == right)
        return true;
    if (!left || !right || XJsonObject_size_base(left) != XJsonObject_size_base(right))
        return false;
    keys = XJsonObject_keys_base(left);
    if (!keys)
        return XJsonObject_size_base(left) == 0;
    for (index = 0; index < XVector_size_base(keys); ++index) {
        XString* key = XVector_at_base(keys, (int64_t)index);
        if (!key || !XJsonObject_contains(right, key) ||
            !XJsonValue_equals(XJsonObject_value_base((XJsonObject*)left, key),
                                       XJsonObject_value_base((XJsonObject*)right, key))) {
            equal = false;
            break;
        }
    }
    XClassDelete(keys);
    return equal;
}

XJsonObject* XJsonObject_fromVariantMap(const XVariantMap* map)
{
    XJsonObject* object;
    XVector* keys;
    size_t index;
    if (!map)
        return NULL;
    object = XJsonObject_create();
    if (!object)
        return NULL;
    keys = XMap_keys_base(map);
    if (!keys) {
        XClassDelete(object);
        return NULL;
    }
    for (index = 0; index < XVector_size_base(keys); ++index) {
        XString* key = XVector_at_base(keys, (int64_t)index);
        XVariant* variant = key ? XMap_value_base((XVariantMap*)map, key) : NULL;
        XJsonValue* value = XJsonValue_fromVariant(variant);
        if (!key || !value || !XJsonObject_insert_value_move(object, key, value)) {
            if (value) XJsonValue_delete(value);
            XClassDelete(keys);
            XClassDelete(object);
            return NULL;
        }
        XJsonValue_delete(value);
    }
    XClassDelete(keys);
    return object;
}

XJsonObject* XJsonObject_fromVariantHash(const XVariantHashMap* hash)
{
    XJsonObject* object;
    XVector* keys;
    size_t index;
    if (!hash)
        return NULL;
    object = XJsonObject_create();
    if (!object)
        return NULL;
    keys = XMapBase_keys_base((const XMapBase*)hash);
    if (!keys) {
        XClassDelete(object);
        return NULL;
    }
    for (index = 0; index < XVector_size_base(keys); ++index) {
        XString* key = XVector_at_base(keys, (int64_t)index);
        XVariant* variant = key ? XMapBase_value_base((XMapBase*)hash, key) : NULL;
        XJsonValue* value = XJsonValue_fromVariant(variant);
        if (!key || !value || !XJsonObject_insert_value_move(object, key, value)) {
            if (value) XJsonValue_delete(value);
            XClassDelete(keys);
            XClassDelete(object);
            return NULL;
        }
        XJsonValue_delete(value);
    }
    XClassDelete(keys);
    return object;
}


// 对象序列化实现
XString* XJsonObject_toString(const XJsonObject* object, XJsonDocumentFormat format)
{
    XJsonDocument* doc = XJsonDocument_create();
	if (!doc)
		return NULL;
    //引用XJsonObject 
    doc->root.data.object = (XJsonObject*)object;
    doc->root.type = XJsonValue_Object;
    XString* str= XJsonDocument_toString(doc,format);
    //恢复防止释放 XJsonObject
    doc->root.data.object = NULL;
    doc->root.type = XJsonValue_Invalid;
    XClassDelete(doc);
    return str;
}
XByteArray* XJsonObject_toJson(const XJsonObject* object, XJsonDocumentFormat format)
{
    XJsonDocument* doc = XJsonDocument_create();
	if (!doc)
		return NULL;
    //引用XJsonObject 
    doc->root.data.object = (XJsonObject*)object;
    doc->root.type = XJsonValue_Object;
    XByteArray* json = XJsonDocument_toJson(doc, format);
    //恢复防止释放 XJsonObject
    doc->root.data.object = NULL;
    doc->root.type = XJsonValue_Invalid;
    XClassDelete(doc);
    return json;
}
XVariantMap* XJsonObject_toVariantMap(const XJsonObject* object)
{
    if (object == NULL)
        return NULL;
    XVariantMap* map = XMap_create_XVariantMap();
    XPair* pair=NULL;
    XVariant* var = NULL;
    for_each_iterator(object, XMap, it)
    {
        pair = XMap_iterator_data(&it);
        var = XJsonValue_toVariant(XPair_second(pair));
        XMap_insert_valueMove_base(map,XPair_first(pair),var);
        XClassDelete(var);
    }
    return map;
}

XVariantHashMap* XJsonObject_toVariantHash(const XJsonObject* object)
{
    XVariantHashMap* hash;
    XVector* keys;
    size_t index;
    if (!object)
        return NULL;
    hash = XHashMap_create_XVariantHashMap();
    if (!hash)
        return NULL;
    keys = XMapBase_keys_base((const XMapBase*)object);
    if (!keys) {
        XClassDelete(hash);
        return NULL;
    }
    for (index = 0; index < XVector_size_base(keys); ++index) {
        XString* key = XVector_at_base(keys, (int64_t)index);
        XJsonValue* value = key ? XMapBase_value_base((XMapBase*)object, key) : NULL;
        XVariant* variant = XJsonValue_toVariant(value);
        if (!key || !variant || !XHashMap_insert_base(hash, key, variant)) {
            if (variant) XClassDelete(variant);
            XClassDelete(keys);
            XClassDelete(hash);
            return NULL;
        }
        XClassDelete(variant);
    }
    XClassDelete(keys);
    return hash;
}
XVariantMap* XJsonObject_toVariantMap_move(XJsonObject* object)
{
    if (object == NULL)
        return NULL;
    XVariantMap* map = XMap_create_XVariantMap();
    if (map == NULL)
        return NULL;
    XMap_detach((XMap*)object);
    if (!XMap_isDetached((const XMap*)object)) {
        XClassDelete(map);
        return NULL;
    }
    XPair* pair = NULL;
    XVariant* var = NULL;
    for_each_iterator(object, XMap, it)
    {
        pair = XMap_iterator_data(&it);
        var = XJsonValue_toVariant_move(XPair_second(pair));
        XMap_insert_valueMove_base(map, XPair_first(pair), var);
        XClassDelete(var);
    }
    /* 与 XBsonDocument_toVariantMap_move 一致：移动后源容器为空。 */
    XJsonObject_clear_base(object);
    return map;
}
XVariant* XJsonObject_toVariant(const XJsonObject* obj)
{
    if (obj == NULL)
        return NULL;
    XVariant* var = XVariant_create(NULL, sizeof(XJsonObject), XVariantType_JsonObject);
    XJsonObject_init(var->m_data);
    XClassCopy(var->m_data, obj);
    return var;
}
XVariant* XJsonObject_toVariant_move(XJsonObject* obj)
{
    if (obj == NULL)
        return NULL;
    XVariant* var = XVariant_create(NULL, sizeof(XJsonObject), XVariantType_JsonObject);
    XJsonObject_init(var->m_data);
    XClassMove(var->m_data, obj);
    return var;
}
XVariant* XJsonObject_toVariant_ref(XJsonObject* obj)
{
    if (obj == NULL)
        return NULL;
    XVariant* var = XVariant_create(NULL, 0, XVariantType_JsonObject);
    if (var == NULL)
        return NULL;
	XVariant_setDataRef(var, obj, sizeof(XJsonObject), XVariantType_JsonObject);
    return var;
}

XJsonObject* XJsonObject_fromVariant(const XVariant* variant)
{
    XJsonObject* source = (XJsonObject*)XVariant_toRef(variant, XVariantType_JsonObject);
    return source ? XJsonObject_create_copy(source) : NULL;
}

XJsonObject* XJsonObject_fromVariant_ref(const XVariant* variant)
{
    return (XJsonObject*)XVariant_toRef(variant, XVariantType_JsonObject);
}

static bool XJsonObject_prepareVariant(XVariant* variant)
{
    if (!variant)
        return false;
    if (variant->m_type != XVariantType_JsonObject ||
        !variant->m_data || variant->m_dataSize != sizeof(XJsonObject)) {
        if (variant->m_data)
            XClassDeinit(variant);
        variant->m_data = XMalloc_System(sizeof(XJsonObject));
        if (!variant->m_data)
            return false;
        variant->m_dataSize = sizeof(XJsonObject);
        XJsonObject_init((XJsonObject*)variant->m_data);
        variant->m_type = XVariantType_JsonObject;
    }
    return true;
}

void XJsonObject_setVariant(XVariant* variant, const XJsonObject* object)
{
    if (object && XJsonObject_prepareVariant(variant))
        XClassCopy((XJsonObject*)variant->m_data, object);
}

void XJsonObject_setVariant_move(XVariant* variant, XJsonObject* object)
{
    if (object && XJsonObject_prepareVariant(variant))
        XClassMove((XJsonObject*)variant->m_data, object);
}

void XJsonObject_setVariant_ref(XVariant* variant, XJsonObject* object)
{
	if (!variant || !object)
		return;
	XVariant_setDataRef(variant, object, sizeof(XJsonObject), XVariantType_JsonObject);
}
//XVariantMap* XJsonObject_toVariantMap(const XJsonObject* object) {
//    if (!object) return NULL;
//
//    XVariantMap* map = XVariantMap_create();
//    if (!map) return NULL;
//
//    XMapIterator it = XMap_begin(object->members);
//    while (!XMapIterator_isEnd(&it)) {
//        XString* key = *(XString**)XMapIterator_key(&it);
//        XJsonValue* jsonVal = *(XJsonValue**)XMapIterator_value(&it);
//
//        XVariant* var = XJsonValue_toVariant(jsonVal);
//        if (var) {
//            XVariantMap_insert(map, key, var);
//        }
//
//        XMapIterator_next(&it);
//    }
//
//    return map;
//}
//
//XJsonObject* XJsonObject_fromVariantMap(const XVariantMap* map) {
//    if (!map) return NULL;
//
//    XJsonObject* object = XJsonObject_create();
//    if (!object) return NULL;
//
//    XMapIterator it = XMap_begin((XMap*)map);
//    while (!XMapIterator_isEnd(&it)) {
//        XString* key = *(XString**)XMapIterator_key(&it);
//        XVariant* var = *(XVariant**)XMapIterator_value(&it);
//
//        XJsonValue* jsonVal = XJsonValue_fromVariant(var);
//        if (jsonVal) {
//            XJsonObject_insert(object, key, jsonVal);
//        }
//
//        XMapIterator_next(&it);
//    }
//
//    return object;
//}
