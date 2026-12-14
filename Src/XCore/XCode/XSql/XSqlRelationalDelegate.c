/**
 * @file       XSqlRelationalDelegate.c
 * @brief      SQL 关系模型委托的无界面核心实现。
 */
#if XSQL_ON

#include "XSqlRelationalDelegate.h"
#include "XMemory.h"

#include <string.h>

XVtable* XSqlRelationalDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XSqlRelationalDelegate)
    XVTABLE_INHERIT_XCLASS(XObject);
    return XVTABLE_DEFAULT;
}

void XSqlRelationalDelegate_init(XSqlRelationalDelegate* delegate)
{
    if (!delegate) return;
    XMemset(delegate, 0, sizeof(*delegate));
    XObject_init(&delegate->m_class);
    XClassSetVtable(delegate, XSqlRelationalDelegate);
}

XSqlRelationalDelegate* XSqlRelationalDelegate_create_ex(XMemoryType memory)
{
    XSqlRelationalDelegate* delegate = (XSqlRelationalDelegate*)XMemory_malloc(sizeof(XSqlRelationalDelegate), memory);
    if (!delegate) return NULL;
    XSqlRelationalDelegate_init(delegate);
    Set_Class_Memory(delegate, memory); Set_Class_IsHeap(delegate, true);
    return delegate;
}

int XSqlRelationalDelegate_fieldIndex(const XSqlTableModel* model, const XSqlDriver* driver, const XString* fieldName) { if (!model || !fieldName) return -1; XString* stripped = XSqlDriver_isIdentifierEscaped_base(driver, fieldName, XSqlIdentifierType_FieldName) ? XSqlDriver_stripDelimiters_base(driver, fieldName, XSqlIdentifierType_FieldName) : XString_create_copy(fieldName); int result = stripped ? XSqlTableModel_fieldIndex(model, stripped) : -1; if (stripped) XClassDelete(stripped); return result; }
XVariant* XSqlRelationalDelegate_displayValue(const XSqlRelationalTableModel* model, int row, int column) { return XSqlRelationalTableModel_data(model, row, column, XSqlItemDataRole_Display); }
XVariant* XSqlRelationalDelegate_editValue(const XSqlRelationalTableModel* model, int row, int column) { return XSqlRelationalTableModel_data(model, row, column, XSqlItemDataRole_Edit); }
bool XSqlRelationalDelegate_setModelData(XSqlRelationalTableModel* model, int row, int column, const XVariant* displayValue, const XVariant* editValue)
{
    const XVariant* value = editValue ? editValue : displayValue;
    return value && XSqlRelationalTableModel_setData(model, row, column, value,
                                                      XSqlItemDataRole_Edit);
}
XSqlTableModel* XSqlRelationalDelegate_createEditorModel(const XSqlRelationalTableModel* model, int column) { return XSqlRelationalTableModel_relationModel_base(model, column); }

#endif /* XSQL_ON */
