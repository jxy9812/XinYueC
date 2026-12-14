/**
 * @file       XComboBoxAlignTest.c
 * @brief      XComboBox × Qt 6.8 QComboBox 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qcombobox.h
 *               （count/maxCount/maxVisibleItems/duplicatesEnabled/frame/
 *               insertPolicy/sizeAdjustPolicy/minimumContentsLength/iconSize/
 *               placeholderText/editable/lineEdit/validator/completer/
 *               itemDelegate/model/view/modelColumn/rootModelIndex/
 *               currentIndex/currentText/currentData/itemText/itemIcon/
 *               itemData/addItem(s)/insertItem(s)/insertSeparator/removeItem/
 *               setItemText/setItemIcon/setItemData/clear/clearEditText/
 *               setEditText/setCurrentIndex/setCurrentText/showPopup/hidePopup
 *               + 七个信号）；
 *             - Qt 6.8.3 源码 qcombobox.cpp：
 *               showPopup 无条目直接返回（:2621-2625）、
 *               setModel 只删「parent 为本控件」的旧模型（:2038-2062）、
 *               setLineEdit 先以 currentText 回填再挂信号（:1836）、
 *               insertItems 起点 qBound(0,index,count) 且保序（:2357-2370）、
 *               insertItem 越界钳位 + maxCount 尾部裁剪（:2313-2350）、
 *               setFrame 同值早退 + update（setFrame 定义处）；
 *             - 本机 Qt 6.8.0 + offscreen 探针实测：
 *               `addItems({"b","c"})` 后 currentIndex=0 且
 *               currentIndexChanged/currentTextChanged 各发 1 次；
 *               `insertItems(-1,{"x","y"})` 得顺序 x,y,b,c 且当前项由 0
 *               静默平移为 2（发信号数不变）；
 *               可编辑态 `setCurrentText("无此项")` 不改 currentIndex、
 *               只把编辑框文本改成该串；
 *               `setLineEdit(new QLineEdit)` 后编辑框文本 == currentText；
 *               `setModel(外部模型)` 后 count/currentText **取自模型**（模型
 *               行 2 ⇒ count 2、cur 0、text "x"），给模型加行 ⇒ count 跟随；
 *               删除外部模型后 count=0、currentIndex=-1；
 *               `insertSeparator(1)` 插入**空文本行**且
 *               `itemData(1, Qt::AccessibleDescriptionRole)=="separator"`、
 *               该行 flags 去掉 ItemIsEnabled/ItemIsSelectable；
 *               findText 的 MatchExactly 恒大小写敏感、
 *               Contains/StartsWith/EndsWith 缺省不敏感；
 *               MatchRegularExpression 按 QAbstractItemModel::match 原文
 *               做未锚定子串搜索、MatchWildcard 按 NonPath 转换整串匹配
 *               （qabstractitemmodel.cpp:2545-2576）；
 *               addItem(icon,text,userData) 的 userData 落 Qt::UserRole；
 *               inputMethodQuery 可编辑态三项取自内嵌行编辑框、只读态
 *               ImSurroundingText 为无效变体。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON

#include "XComboBox.h"
#include "XAbstractItemModel.h"
#include "XAbstractItemView.h"
#include "XListView.h"
#include "XLineEdit.h"
#include "XCompleter.h"    /* P0-54：completer 转发行编辑的联动接线。 */
#include "XItemDelegate.h" /* P3-57：委托转发视图（真委托对象）。 */
#include "XIcon.h"         /* P3-56：图标可解码性探针。 */
#include "XImage.h"        /* P3-56：装饰图像尺寸断言 + 造 PNG 夹具。 */
#include "XStyle.h"        /* B10 combof：捕获样式截获 CC_ComboBox 的 m_spinFrame。 */
#include "XStyleOption.h"  /* B10 combof：XStyleOption.m_spinFrame / XStyleCC_ComboBox。 */
#include "XCommonStyle.h"  /* B11：editable×frame 四组合像素矩阵（真样式渲染）。 */
#include "XPalette.h"      /* B11：像素矩阵调色板（Dark/Light/Button 角色）。 */
#include "XColor.h"        /* B11：XColor_create_rgb。 */
#include "XPixmapCache.h"  /* P3-56：解码落全局像素图缓存，收尾清理（防泄漏门误报）。 */
#include "XPainter.h"      /* P0-89：'x' 基线宽复算（XPainter_textWidth）。 */
#include "XFont.h"
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h" /* XObject_event_base（事件注入路径）。 */
#include "XVarList.h"
#include "XVariant.h"
#include "XInputMethod.h" /* XInputMethodQuery_*（inputMethodQuery 双参口径）。 */
#include "XString.h"
#include "XChar.h"          /* XChar_CaseSensitivity（matchFlags 口径）。 */
#include "XClass.h"
#include "XMemory.h"
#include "XCoreApplication.h"
#include "XEvent.h" /* XEVENT_TYPE_DEFERRED_DELETE（deleteLater 拍）。 */

#include <stdio.h>  /* remove（P3-56 图标夹具清理）。 */

/* ==================== 信号探针 ==================== */

static int cb_indexChanged = 0;   /**< currentIndexChanged 次数。 */
static int cb_textChanged = 0;    /**< currentTextChanged 次数。 */
static int cb_editTextChanged = 0;/**< editTextChanged 次数。 */
static int cb_lastIndex = -2;     /**< 最近一次 currentIndexChanged 载荷。 */

static void cb_indexChangedSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    XVarList_args_1(args, int, index);
    cb_lastIndex = index;
    ++cb_indexChanged;
}

static void cb_textChangedSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++cb_textChanged;
}

static void cb_editTextSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++cb_editTextChanged;
}

/** @brief 复位全部信号探针。 */
static void cb_resetProbes(void)
{
    cb_indexChanged = 0;
    cb_textChanged = 0;
    cb_editTextChanged = 0;
    cb_lastIndex = -2;
}

/** @brief 把三类信号探针挂到指定组合框。
 * @note  信号槽随接收者（组合框）析构自动断开，但连接本身属于
 *        「本用例的组合框实例」——每个用例新建的 combo 必须各自挂接，
 *        否则计数器恒为初值（此前 ② 只复位不挂接 ⇒ editTextChanged
 *        恒 0 的假失败）。 */
static void cb_attachProbes(XComboBox* cb)
{
    if (!cb) return;
    XObject_connect_2((XObject*)cb,
                      (size_t)XComboBox_currentIndexChanged_signal(cb, 0),
                      cb_indexChangedSlot);
    XObject_connect_2((XObject*)cb,
                      (size_t)XComboBox_currentTextChanged_signal(cb, NULL),
                      cb_textChangedSlot);
    XObject_connect_2((XObject*)cb,
                      (size_t)XComboBox_editTextChanged_signal(cb, NULL),
                      cb_editTextSlot);
}

/* ==================== ① 缺省值 + 条目增删（含当前索引平移） ======== */

XQ_TEST(XComboBox, defaultsAndItemInsertRemove)
{
    XComboBox* cb = XComboBox_create(NULL, 0);

    XQ_REQUIRE(cb != NULL);

    /* 缺省值（qcombobox.h 属性缺省：maxVisibleItems=10、
     * maxCount=INT_MAX、duplicates=false、frame=true、
     * insertPolicy=InsertAtBottom、sizeAdjustPolicy=AdjustToContentsOnFirstShow
     * ——qcombobox_p.h:396 `sizeAdjustPolicy = QComboBox::
     * AdjustToContentsOnFirstShow`；P0-04 前本库误取 AdjustToContents）。 */
    XQ_EQ_I64(XComboBox_count(cb), 0);
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    XQ_EQ_I64(XComboBox_maxVisibleItems(cb), 10);
    XQ_EQ_I64(XComboBox_maxCount(cb), 2147483647);
    XQ_CHECK(!XComboBox_duplicatesEnabled(cb));
    XQ_CHECK(XComboBox_hasFrame(cb));
    XQ_EQ_I64(XComboBox_insertPolicy(cb),
              XComboBoxInsertPolicy_InsertAtBottom);
    XQ_EQ_I64(XComboBox_sizeAdjustPolicy(cb),
              XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow);
    XQ_EQ_I64(XComboBox_minimumContentsLength(cb), 0);
    XQ_CHECK(!XComboBox_isEditable(cb));
    XQ_CHECK(XComboBox_lineEdit(cb) == NULL);
    XQ_EQ_STR(XComboBox_placeholderText_2(cb), "");
    XQ_EQ_I64(XComboBox_iconSize(cb), 16);
    XQ_EQ_STR(XComboBox_currentText_2(cb), "");

    cb_resetProbes();
    cb_attachProbes(cb);

    /* 空组合框首批插入：首项自动成为当前项（rowsInserted 语义），
     * 本机 Qt 实测 index/text 信号各 1 次。 */
    XComboBox_addItems_2(cb, (const char* const[]){ "A", "B", "C", NULL });
    XQ_EQ_I64(XComboBox_count(cb), 3);
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);
    XQ_EQ_STR(XComboBox_currentText_2(cb), "A");
    XQ_EQ_I64(cb_indexChanged, 1);
    XQ_EQ_I64(cb_textChanged, 1);

    /* 在当前项之后插入：当前项不动、不发信号。 */
    cb_resetProbes();
    XComboBox_insertItem_2(cb, 1, "B2");
    XQ_EQ_I64(XComboBox_count(cb), 4);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "B2");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);
    XQ_EQ_I64(cb_indexChanged, 0);

    /* 在当前项之前插入：当前索引静默右移（Qt persistent index 平移，
     * 不发 currentIndexChanged）。 */
    XComboBox_insertItem_2(cb, 0, "A0");
    XQ_EQ_I64(XComboBox_count(cb), 5);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "A0");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 1);
    XQ_EQ_I64(cb_indexChanged, 0);

    /* 越界索引两侧钳位（qBound(0,index,count)）。 */
    XComboBox_insertItem_2(cb, -7, "head");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "head");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 2);
    XComboBox_insertItem_2(cb, 999, "tail");
    XQ_EQ_STR(XComboBox_itemText_2(cb, XComboBox_count(cb) - 1), "tail");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 2);

    /* 移除当前项之前的页：当前索引左移（rowsRemoved 语义）。 */
    cb_resetProbes();
    XComboBox_removeItem(cb, 0);
    XQ_EQ_I64(XComboBox_count(cb), 6);
    XQ_EQ_I64(XComboBox_currentIndex(cb), 1);

    /* setCurrentIndex 越界 ⇒ -1（Qt 不钳到末项）；-1 与同值不重复发信号。 */
    cb_resetProbes();
    XComboBox_setCurrentIndex(cb, 999);
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    XQ_EQ_I64(cb_lastIndex, -1);
    XQ_EQ_I64(cb_indexChanged, 1);
    XQ_EQ_I64(cb_textChanged, 1);
    cb_resetProbes();
    XComboBox_setCurrentIndex(cb, -1);
    XComboBox_setCurrentIndex(cb, 0);
    XComboBox_setCurrentIndex(cb, 0);
    XQ_EQ_I64(cb_indexChanged, 1);
    XQ_EQ_STR(XComboBox_currentText_2(cb), "A0");

    /* setMaxCount 尾部裁剪（Qt `model->removeRows(max, rowCount-max)`）。 */
    XComboBox_setCurrentIndex(cb, 5);
    XComboBox_setMaxCount(cb, 2);
    XQ_EQ_I64(XComboBox_count(cb), 2);
    XQ_EQ_I64(XComboBox_currentIndex(cb), 1);

    /* frame 同值早退 + 往返；maxVisibleItems：Qt **0 合法**、仅负值拒绝
     * （qcombobox.cpp:1478-1487；本机 Qt 6.8.3 探针 set(5)→set(0) 读回 0）。 */
    XComboBox_setFrame(cb, false);
    XQ_CHECK(!XComboBox_hasFrame(cb));
    XComboBox_setFrame(cb, false);
    XQ_CHECK(!XComboBox_hasFrame(cb));
    XComboBox_setMaxVisibleItems(cb, 4);
    XQ_EQ_I64(XComboBox_maxVisibleItems(cb), 4);
    XComboBox_setMaxVisibleItems(cb, 0);
    XQ_EQ_I64(XComboBox_maxVisibleItems(cb), 0);
    XComboBox_setMaxVisibleItems(cb, -2);
    XQ_EQ_I64(XComboBox_maxVisibleItems(cb), 0); /* 负值忽略、保留 0 */
    XComboBox_setDuplicatesEnabled(cb, true);
    XQ_CHECK(XComboBox_duplicatesEnabled(cb));

    XClassDelete((XClass*)cb);
}

/* ==================== ② 批量插入保序 + 可编辑/编辑框回填 ============ */

XQ_TEST(XComboBox, insertItemsOrderAndEditableLineEdit)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XLineEdit* edit;

    XQ_REQUIRE(cb != NULL);
    cb_attachProbes(cb);
    XComboBox_addItems_2(cb, (const char* const[]){ "b", "c", NULL });
    XQ_EQ_I64(XComboBox_count(cb), 2);
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);

    /* 负起点批量插入：钳到 0 且**保序**（本机 Qt 实测 x,y,b,c）。 */
    XComboBox_insertItems_2(cb, -1,
                            (const char* const[]){ "x", "y", NULL });
    XQ_EQ_I64(XComboBox_count(cb), 4);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "x");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "y");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 2), "b");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 3), "c");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 2); /* 静默平移 2（Qt 实测同）。 */

    /* 正起点批量插入同样保序。 */
    cb_resetProbes();
    XComboBox_insertItems_2(cb, 1, (const char* const[]){ "p", "q", NULL });
    XQ_EQ_I64(XComboBox_count(cb), 6);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "p");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 2), "q");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 4);

    /* findText 大小写敏感（Qt 缺省 MatchExactly|MatchCaseSensitive）。 */
    XQ_EQ_I64(XComboBox_findText_2(cb, "b"), 4);
    XQ_EQ_I64(XComboBox_findText_2(cb, "B"), -1);

    /* 可编辑：Qt setEditable(true) 经 setLineEdit 以 currentText 回填。 */
    cb_resetProbes();
    XComboBox_setEditable(cb, true);
    XQ_CHECK(XComboBox_isEditable(cb));
    edit = XComboBox_lineEdit(cb);
    XQ_CHECK_PTR(edit);
    XQ_EQ_STR(XLineEdit_text(edit), XComboBox_currentText_2(cb));
    XQ_EQ_STR(XLineEdit_text(edit), "b");
    XQ_EQ_I64(cb_editTextChanged, 0); /* 回填在挂信号前，不产生编辑信号。 */

    /* 编辑文本变化 ⇒ editTextChanged + currentText 取编辑框值（分叉态）。 */
    XComboBox_setEditText_2(cb, "loose");
    XQ_EQ_I64(cb_editTextChanged, 1);
    XQ_EQ_STR(XComboBox_currentText_2(cb), "loose");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 4); /* 分叉态不改当前索引。 */

    /* Qt 6.8 qcombobox.cpp:2157-2166：可编辑态 setCurrentText 无条件只
       setEditText——即使文本命中条目也**不改 currentIndex**（旧实现
       「命中即 setCurrentIndex」是错的，本机 Qt 探针同）。 */
    XComboBox_setCurrentText_2(cb, "c");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 4); /* 分叉态索引保持不动。 */
    XQ_EQ_STR(XLineEdit_text(XComboBox_lineEdit(cb)), "c");

    /* 可编辑态未命中同样只改编辑框文本。 */
    XComboBox_setCurrentText_2(cb, "nope");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 4);
    XQ_EQ_STR(XComboBox_currentText_2(cb), "nope");

    /* setLineEdit 安装外部编辑框：Qt 先回填 currentText 再挂信号。 */
    edit = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(edit != NULL);
    XComboBox_setLineEdit(cb, edit);
    XQ_CHECK(XComboBox_lineEdit(cb) == edit);
    XQ_EQ_STR(XLineEdit_text(edit), "nope");
    XQ_CHECK(XComboBox_isEditable(cb));

    /* 旧编辑框走 deleteLater：先兑现延迟删除，再析构组合框（避免与
     * 父链级联重复回收）。 */
    XComboBox_setEditable(cb, false);
    XQ_CHECK(XComboBox_lineEdit(cb) == NULL);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);

    /* insertSeparator：Qt 口径为**空文本 + 不可选分隔条**（本机 Qt 探针
     * itemText==""、AccessibleDescriptionRole=="separator"、flags 去掉
     * ItemIsEnabled/ItemIsSelectable）。 */
    XComboBox_insertSeparator(cb, 0);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "");
    XQ_CHECK(XComboBox_isItemSeparator(cb, 0));
    XQ_CHECK(!XComboBox_isItemSeparator(cb, 1));

    XClassDelete((XClass*)cb);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑤ 分隔条 / 匹配标志 / 重载 / IM / 弹层宽 ====== */

XQ_TEST(XComboBox, separatorsMatchFlagsOverloadsImAndPopupWidth)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XVariant* var;
    XString* str;
    int sepIndex;

    XQ_REQUIRE(cb != NULL);

    /* ---- insertSeparator 索引钳制 + 标记平移（Qt 6.8 探针：-1 插最前、
     * 99 追加，与 insertItem 同口径）。 ---- */
    XComboBox_addItems_2(cb, (const char* const[]){ "Apple", "apple pie",
                                                    "Banana", "pineapple",
                                                    NULL });
    XQ_EQ_I64(XComboBox_count(cb), 4);
    XComboBox_insertSeparator(cb, 2);
    XQ_EQ_I64(XComboBox_count(cb), 5);
    XQ_CHECK(XComboBox_isItemSeparator(cb, 2));
    XQ_EQ_STR(XComboBox_itemText_2(cb, 2), "");
    XQ_CHECK(!XComboBox_isItemSeparator(cb, 1));
    XQ_CHECK(!XComboBox_isItemSeparator(cb, 3));
    XComboBox_removeItem(cb, 0); /* 分隔标记随条目左移 */
    XQ_CHECK(XComboBox_isItemSeparator(cb, 1));
    XQ_CHECK(!XComboBox_isItemSeparator(cb, 0));
    sepIndex = XComboBox_findText_2(cb, "Banana");
    XQ_EQ_I64(sepIndex, 2);
    XComboBox_clear(cb);
    XQ_EQ_I64(XComboBox_count(cb), 0);
    XComboBox_addItems_2(cb, (const char* const[]){ "Apple", "apple pie",
                                                    "Banana", "pineapple",
                                                    NULL });
    XComboBox_insertSeparator(cb, -1);
    XQ_CHECK(XComboBox_isItemSeparator(cb, 0)); /* 负数插最前 */
    XComboBox_insertSeparator(cb, 99);
    XQ_CHECK(XComboBox_isItemSeparator(cb, XComboBox_count(cb) - 1));
    XComboBox_clear(cb);

    /* ---- findText_3 / findData_3 的 Qt::MatchFlags 口径（本机 Qt 探针）。 ---- */
    XComboBox_addItems_2(cb, (const char* const[]){ "Apple", "apple pie",
                                                    "Banana", "pineapple",
                                                    NULL });
    /* MatchExactly 恒大小写敏感（QVariant 相等比较）：无 "apple" 精确项。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "apple",
                                   (unsigned)(XComboBoxMatchExactly |
                                              XComboBoxMatchCaseSensitive)), -1);
    XQ_EQ_I64(XComboBox_findText_3(cb, "Apple", XComboBoxMatchExactly), 0);
    /* Contains 缺省不敏感 ⇒ "Apple"(0)；带 CaseSensitive ⇒ "apple pie"(1)。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "apple", XComboBoxMatchContains), 0);
    XQ_EQ_I64(XComboBox_findText_3(cb, "apple",
                                   (unsigned)(XComboBoxMatchContains |
                                              XComboBoxMatchCaseSensitive)), 1);
    /* StartsWith 缺省不敏感 ⇒ "Apple"(0)；敏感 ⇒ "apple pie"(1)。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "apple", XComboBoxMatchStartsWith), 0);
    XQ_EQ_I64(XComboBox_findText_3(cb, "apple",
                                   (unsigned)(XComboBoxMatchStartsWith |
                                              XComboBoxMatchCaseSensitive)), 1);
    /* EndsWith 缺省不敏感 ⇒ "Apple"(0)；敏感 ⇒ "pineapple"(3)。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "apple", XComboBoxMatchEndsWith), 0);
    XQ_EQ_I64(XComboBox_findText_3(cb, "apple",
                                   (unsigned)(XComboBoxMatchEndsWith |
                                              XComboBoxMatchCaseSensitive)), 3);
    /* 正则（qabstractitemmodel.cpp:2545-2553/2571-2576）：模式不自动
     * 锚定、按 contains 语义子串搜索；缺省不敏感、带 CaseSensitive 敏感。
     * 条目：0 "Apple", 1 "apple pie", 2 "Banana", 3 "pineapple"。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "^app.*e$",
                                   XComboBoxMatchRegularExpression), 0);
    /* 敏感时 "Apple" 不命中（大写 A），但 "apple pie" 以小写 app 开头且
     * 以 e 结尾 ⇒ 命中索引 1（不是 -1：0 项是 "Apple"）。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "^app.*e$",
                                   (unsigned)(XComboBoxMatchRegularExpression |
                                              XComboBoxMatchCaseSensitive)), 1);
    XQ_EQ_I64(XComboBox_findText_3(cb, "pie$",
                                   XComboBoxMatchRegularExpression), 1);
    /* 无效正则 fail-closed：编译失败 ⇒ 不命中、不崩。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "(",
                                   XComboBoxMatchRegularExpression), -1);
    /* 通配（qabstractitemmodel.cpp:2555-2561）：NonPath 转换自带首尾
     * 锚点 ⇒ 整串匹配；缺省不敏感、带 CaseSensitive 敏感。 */
    XQ_EQ_I64(XComboBox_findText_3(cb, "app*", XComboBoxMatchWildcard), 0);
    XQ_EQ_I64(XComboBox_findText_3(cb, "app*",
                                   (unsigned)(XComboBoxMatchWildcard |
                                              XComboBoxMatchCaseSensitive)), 1);
    XQ_EQ_I64(XComboBox_findText_3(cb, "?anana", XComboBoxMatchWildcard), 2);
    XQ_EQ_I64(XComboBox_findText_3(cb, "*apple",
                                   (unsigned)(XComboBoxMatchWildcard |
                                              XComboBoxMatchCaseSensitive)), 3);
    /* 缺省 findText 等价 MatchExactly|MatchCaseSensitive。 */
    XQ_EQ_I64(XComboBox_findText_2(cb, "Apple"), 0);
    XQ_EQ_I64(XComboBox_findText_2(cb, "apple"), -1);

    /* ---- addItem/insertItem(icon,text,userData) 与 (text,userData) 重载 ---- */
    XComboBox_addItem_3(cb, "icon.png", "withIcon", "ud1");
    XQ_EQ_I64(XComboBox_count(cb), 5);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 4), "withIcon");
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 4), "icon.png");
    XQ_EQ_STR(XComboBox_itemData_2(cb, 4), "ud1");
    XComboBox_insertItem_3(cb, 0, NULL, "first", "ud0");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "first");
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), "");   /* NULL 图标 = 空 */
    XQ_EQ_STR(XComboBox_itemData_2(cb, 0), "ud0");
    XComboBox_addItem_4(cb, "plain", "pd");
    XQ_EQ_STR(XComboBox_itemText_2(cb, XComboBox_count(cb) - 1), "plain");
    XQ_EQ_STR(XComboBox_itemData_2(cb, XComboBox_count(cb) - 1), "pd");
    XComboBox_insertItem_4(cb, 1, "middle", "md");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "middle");
    XQ_EQ_STR(XComboBox_itemData_2(cb, 1), "md");
    /* findData 标志版本：Contains 命中子串。 */
    XQ_EQ_I64(XComboBox_findData_3(cb, "d", XComboBoxMatchContains), 0);
    XQ_EQ_I64(XComboBox_findData_3(cb, "ud0",
                                   (unsigned)(XComboBoxMatchExactly |
                                              XComboBoxMatchCaseSensitive)), 0);
    XQ_EQ_I64(XComboBox_findData_3(cb, "UD0", XComboBoxMatchExactly), -1);
    /* findData 与 findText 共用同一匹配上下文：正则/通配同样生效。 */
    XQ_EQ_I64(XComboBox_findData_3(cb, "^ud[0-9]$",
                                   XComboBoxMatchRegularExpression), 0);
    XQ_EQ_I64(XComboBox_findData_3(cb, "U*",
                                   (unsigned)(XComboBoxMatchWildcard |
                                              XComboBoxMatchCaseSensitive)), -1);
    XQ_EQ_I64(XComboBox_findData_3(cb, "U*", XComboBoxMatchWildcard), 0);
    /* findData_4 的 role 维度（Qt 6.8 qcombobox.cpp:1569-1577 的
       `model->match(start, role, data, 1, flags)`）：旧入口恒 UserRole，
       新入口按指定角色逐项 itemData_3；角色不匹配的串不得误命中。 */
    XQ_EQ_I64(XComboBox_findData_4(cb, "icon.png",
                                   (int)XItemDataRole_DecorationRole,
                                   (unsigned)(XComboBoxMatchExactly |
                                              XComboBoxMatchCaseSensitive)), 6);
    XQ_EQ_I64(XComboBox_findData_4(cb, "icon.png",
                                   (int)XItemDataRole_UserRole,
                                   (unsigned)(XComboBoxMatchExactly |
                                              XComboBoxMatchCaseSensitive)), -1);
    XQ_EQ_I64(XComboBox_findData_4(cb, "ud0", (int)XItemDataRole_UserRole,
                                   (unsigned)(XComboBoxMatchExactly |
                                              XComboBoxMatchCaseSensitive)), 0);
    /* 旧入口锁 UserRole：装饰角色文本不会被它误报命中。 */
    XQ_EQ_I64(XComboBox_findData_3(cb, "icon.png",
                                   (unsigned)(XComboBoxMatchExactly |
                                              XComboBoxMatchCaseSensitive)), -1);

    /* ---- inputMethodQuery 双参重载（qcombobox.h:161；Qt 探针口径） ---- */
    {
        /* 只读：ImSurroundingText 无效（NULL），ImCursorRectangle 有值。 */
        var = XComboBox_inputMethodQuery_2(cb, XInputMethodQuery_ImSurroundingText,
                                           NULL);
        XQ_CHECK(var == NULL);
        if (var) XClassDelete((XClass*)var);
        var = XComboBox_inputMethodQuery_2(cb, XInputMethodQuery_ImCursorRectangle,
                                           NULL);
        XQ_CHECK_PTR(var);
        if (var) XQ_EQ_I64(XVariant_type(var), XVariantType_User);
        if (var) XClassDelete((XClass*)var);
    }
    XComboBox_setEditable(cb, true);
    XComboBox_setEditText_2(cb, "HelloWorld");
    XLineEdit_setCursorPosition(XComboBox_lineEdit(cb), 5);
    var = XComboBox_inputMethodQuery_2(cb, XInputMethodQuery_ImSurroundingText,
                                       NULL);
    XQ_CHECK_PTR(var);
    if (var) {
        str = XString_fromVariant(var);
        XQ_CHECK_PTR(str);
        if (str) XQ_EQ_STR(XString_toUtf8(str), "HelloWorld");
        if (str) XClassDelete((XClass*)str);
        XClassDelete((XClass*)var);
    }
    var = XComboBox_inputMethodQuery_2(cb, XInputMethodQuery_ImCursorPosition,
                                       NULL);
    XQ_CHECK_PTR(var);
    if (var) XQ_EQ_I64(XVariant_toInt32(var), 5);
    if (var) XClassDelete((XClass*)var);
    /* ImCursorRectangle 可编辑态取行编辑光标矩形（非 NULL，User 承载）。 */
    var = XComboBox_inputMethodQuery_2(cb, XInputMethodQuery_ImCursorRectangle,
                                       NULL);
    XQ_CHECK_PTR(var);
    if (var) XQ_EQ_I64(XVariant_type(var), XVariantType_User);
    if (var) XClassDelete((XClass*)var);
    XComboBox_setEditable(cb, false);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);

    /* ---- 弹层宽度虚槽：基类=控件宽（Qt 探针：普通组合框弹层==控件宽）；
     *      分派入口与 XClass_Parent 基类缺省口径双查 ---- */
    XWidget_setGeometry((XWidget*)cb, 0, 0, 137, 24);
    XQ_EQ_I64(XComboBox_popupWidth_base(cb), 137);
    XQ_EQ_I64(XClass_Parent(XComboBox, EXComboBox_PopupWidth,
                            int (*)(const XComboBox*))(cb),
              137);

    XClassDelete((XClass*)cb);
}

/* ==================== ③ model 是唯一数据源（Qt 6.8 口径） ========== */

XQ_TEST(XComboBox, externalModelIsSingleSource)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XAbstractItemModel* ext;
    XListView* view;

    XQ_REQUIRE(cb != NULL);
    XComboBox_addItems_2(cb, (const char* const[]){ "a", "b", NULL });

    ext = XAbstractItemModel_create();
    XQ_REQUIRE(ext != NULL);
    XAbstractItemModel_setDimension(ext, 2, 1);
    XAbstractItemModel_setData_2(ext, 0, 0, "m1");
    XAbstractItemModel_setData_2(ext, 1, 0, "m2");

    /* setModel 为借用（Qt：组合框不取得所有权），且模型即唯一数据源：
     * count/itemText/currentText 全部跟随模型（Qt 探针：模型 2 行 ⇒
     * count 2、cur 0、text "x"）。 */
    XComboBox_setModel(cb, ext);
    XQ_CHECK(XComboBox_model(cb) == ext);
    XQ_EQ_I64(XComboBox_count(cb), 2);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "m1");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "m2");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);
    XQ_EQ_STR(XComboBox_currentText_2(cb), "m1");

    /* view() 懒创建弹层视图并把外部模型交给它，且不覆盖模型内容。 */
    view = XComboBox_view(cb);
    XQ_CHECK_PTR(view);
    XQ_CHECK(XAbstractItemView_model((XAbstractItemView*)view) == ext);
    XQ_EQ_I64(XAbstractItemModel_rowCount(ext), 2);
    XQ_EQ_STR(XAbstractItemModel_data_2(ext, 0, 0), "m1");

    /* 模型结构/数据变化 ⇒ 组合框跟随（rowsInserted/dataChanged）。 */
    XQ_CHECK(XAbstractItemModel_insertRow(ext, 2));
    XAbstractItemModel_setData_2(ext, 2, 0, "m3");
    XQ_EQ_I64(XComboBox_count(cb), 3);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 2), "m3");
    XAbstractItemModel_setData_2(ext, 0, 0, "m1x");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "m1x");

    /* 条目写入回写模型（Qt：QComboBox::insertItem 就是往 d->model 插行）。 */
    XComboBox_addItem_2(cb, "added");
    XQ_EQ_I64(XAbstractItemModel_rowCount(ext), 4);
    XQ_EQ_STR(XAbstractItemModel_data_2(ext, 3, 0), "added");
    XQ_EQ_I64(XComboBox_count(cb), 4);
    XComboBox_removeItem(cb, 1);
    XQ_EQ_I64(XAbstractItemModel_rowCount(ext), 3);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "m3");
    XComboBox_setItemText_2(cb, 0, "renamed");
    XQ_EQ_STR(XAbstractItemModel_data_2(ext, 0, 0), "renamed");

    /* setModel(NULL) 为空操作（Qt 对 0 模型告警返回）。 */
    XComboBox_setModel(cb, NULL);
    XQ_CHECK(XComboBox_model(cb) == ext);

    /* 自建模型（未 setModel 时懒创建）由组合框拥有，析构时释放。 */
    {
        XComboBox* own = XComboBox_create(NULL, 0);
        XAbstractItemModel* inner;
        XQ_REQUIRE(own != NULL);
        XComboBox_addItem_2(own, "solo");
        inner = XComboBox_model(own);
        XQ_CHECK_PTR(inner);
        XQ_EQ_I64(XAbstractItemModel_rowCount(inner), 1);
        XQ_EQ_STR(XAbstractItemModel_data_2(inner, 0, 0), "solo");
        XClassDelete((XClass*)own); /* 内部模型随组合框释放，泄漏门校验。 */
    }

    /* 外部模型销毁 ⇒ 组合框失联清空（Qt 探针：count 0、cur -1），
     * 且组合框不释放借用模型（此处由用例释放）。 */
    XClassDelete((XClass*)ext);
    XQ_EQ_I64(XComboBox_count(cb), 0);
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    /* Qt 的 model() 恒有模型（外部模型被删后组合框回到缺省空模型口径）。 */
    XQ_CHECK(XComboBox_model(cb) != NULL);
    XQ_CHECK(XComboBox_itemText_2(cb, 0) != NULL);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "");

    XClassDelete((XClass*)cb);
}

/* ==================== ③b 根模型索引：转发视图 + 按根重镜像 ========== */
/* Qt 6.8 依据（qcombobox.cpp）：
 *  - setRootModelIndex：同值早退 → `d->root = QPersistentModelIndex(index)`
 *    → `view()->setRootIndex(index)` → update()（:2125-2133）；
 *  - rootModelIndex() 回读存储根（:2114-2119）；
 *  - QComboBox 的 count/itemText 即 `rowCount(root)` /
 *    `index(i, modelColumn, root).data()`（:2114 与 currentIndex 路径）；
 *  - setItemText / 编辑提交同一条 `model->setData(
 *    model->index(index, modelColumn, d->root), value)`（:2459-2467）。
 * X 侧 (0,0) 是「全量根」哨兵（既有 API 口径）；非零根必须是 §B2 树
 * 节点，镜像取该节点的子行，写回也落在同一子索引。 */
XQ_TEST(XComboBox, rootModelIndexForwardedAndMirrorsFromRoot)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XAbstractItemModel* m;
    XListView* view;
    XModelIndex rootIdx;
    XModelIndex c0Idx;
    XModelIndex c1Idx;
    int rr = -9;
    int rc = -9;
    int vr = -9;
    int vc = -9;
    int idRoot;
    int idC0;

    XQ_REQUIRE(cb != NULL);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    /* 两列（第 0 列是文本列，第 1 列建维时就存在、内容恒空）：
     * 后面「设根后 setItemText 只落在根的子行、不盲写顶层 (i, modelColumn)」
     * 的判别要靠「第 1 列存在但子节点没有第 1 列」——**不要**用
     * insertColumns 事后加列：平面模型的插列会按新行距重排 m_cells 一维
     * 向量（XAbstractItemModel.c 的 VXAbstractItemModel_insertColumns），
     * 事后加列会把各行文本搬位（实测 m_cells(1,1) 变成 "r2"、
     * m_cells(3,0) 变空），那是模型层自身口径，与本用例要锁的组合框写回
     * 坐标无关。 */
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemModel_setData_2(m, 2, 0, "r2");
    XAbstractItemModel_setData_2(m, 3, 0, "r3");
    XComboBox_setModel(cb, m);

    /* 缺省全量根 (0,0)：顶层 4 行全部可见。 */
    XComboBox_rootModelIndex(cb, &rr, &rc);
    XQ_CHECK(rr == 0 && rc == 0);
    XQ_EQ_I64(XComboBox_count(cb), 4);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 3), "r3");

    /* 平铺模型的非零根 = 叶子索引：setter 转发视图、镜像 0 行
     * （Qt `rowCount(leaf)==0` 同口径）。 */
    XComboBox_setRootModelIndex(cb, 1, 0);
    XComboBox_rootModelIndex(cb, &rr, &rc);
    XQ_CHECK(rr == 1 && rc == 0);
    view = XComboBox_view(cb);
    XQ_CHECK_PTR(view);
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)view, &vr, &vc));
    XQ_CHECK(vr == 1 && vc == 0);
    XQ_EQ_I64(XComboBox_count(cb), 0);

    /* 越界根 ⇒ Qt 的 QModelIndex 无效 ⇒ rootModelIndex 存无效根，
     * 可见行数回到顶层（与缺省全量根同口径）。 */
    XComboBox_setRootModelIndex(cb, 9, 0);
    XComboBox_rootModelIndex(cb, &rr, &rc);
    XQ_CHECK(rr == 9 && rc == 0);
    XQ_EQ_I64(XComboBox_count(cb), 4);
    /* 〔SP-03 复核修〕combo 侧越界坐标 = 无效根 = 全量根 ⇒ 转发给视图
       必须翻译成无效根 (-1,-1)，不能把 (9,0) 留给视图拒收后保留旧叶根。 */
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)view, &vr, &vc));
    XQ_CHECK(vr == -1 && vc == -1);
    XQ_EQ_I64(XAbstractItemView_rootRowCount((XAbstractItemView*)view), 4);

    /* 构造一棵 §B2 子树：根节点 (2,0) 下挂子行 (5,0)、(6,0)。
       〔SP-03〕子行号**刻意不落 0..n-1**（与顶层行号错开）：数据必须按
       节点 internalId 读；把父内行号当平面行号会去读顶层第 5/6 行
       （模型只有 4 行 ⇒ 空），而不是子节点数据。子节点数据经
       setDataRoleIndex 写节点角色表（不再借道平面 m_cells）。 */
    idRoot = XAbstractItemModel_appendTreeNode(m, NULL, 2, 0);
    XQ_REQUIRE(idRoot >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 2, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    idC0 = XAbstractItemModel_appendTreeNode(m, &rootIdx, 5, 0);
    XQ_REQUIRE(idC0 >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 6, 0) >= 0);
    c0Idx = XAbstractItemModel_indexTree(m, 5, 0, &rootIdx);
    c1Idx = XAbstractItemModel_indexTree(m, 6, 0, &rootIdx);
    XQ_REQUIRE(XModelIndex_isValid(&c0Idx) && XModelIndex_isValid(&c1Idx));
    {
        XString* s0 = XString_create_utf8("c0");
        XString* s1 = XString_create_utf8("c1");
        XQ_REQUIRE(s0 != NULL && s1 != NULL);
        XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
            m, &c0Idx, XItemDataRole_DisplayRole, s0));
        XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
            m, &c1Idx, XItemDataRole_DisplayRole, s1));
        XClassDelete((XClass*)s0);
        XClassDelete((XClass*)s1);
    }

    /* 非零树根：实体镜像按根节点的子行重建（2 项，文本取子索引；
       子行号从 5 起 ⇒ 可见行 0/1 必须按父内位置映射到子节点）。 */
    XComboBox_setRootModelIndex(cb, 2, 0);
    XComboBox_rootModelIndex(cb, &rr, &rc);
    XQ_CHECK(rr == 2 && rc == 0);
    XQ_EQ_I64(XComboBox_count(cb), 2);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "c0");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "c1");
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)view, &vr, &vc));
    XQ_CHECK(vr == 2 && vc == 0);

    /* ---- setItemText 的写回索引 = 镜像读的索引（[2026-11-26 根口径]） ----
       Qt：`QComboBox::setItemText` 取
       `d->model->index(index, d->modelColumn, d->root)`，无效则不写
       （qcombobox.cpp:2434-2441）；编辑提交走同一条 setItemText。
       设根后写第 i 项 ⇒ 落在根的**第 i 个子节点**（按 internalId 写节点
       角色表），顶层同号行不动。 */
    XComboBox_setItemText_2(cb, 1, "c1x");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "c1x");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 1, XItemDataRole_DisplayRole), "c1x");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c1Idx, XItemDataRole_DisplayRole)), "c1x");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "r1"); /* 顶层同号行不动。 */
    /* XString 主版本同一条通道。 */
    {
        XString* s = XString_create_utf8("c0z");
        XQ_REQUIRE(s != NULL);
        XComboBox_setItemText(cb, 0, s);
        XClassDelete((XClass*)s);
    }
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "c0z");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c0Idx, XItemDataRole_DisplayRole)), "c0z");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "r0"); /* 顶层行 0 不动。 */

    /* ---- 编辑提交（真信号路径）的写回索引 = 同一条根口径 ----
       Qt：可编辑组合框的 Enter 结算 `QComboBoxPrivate::returnPressed`
       （qcombobox.cpp:1325-1391）；InsertAtCurrent 分支（:1364-1365）就是
       `q->setItemText(q->currentIndex(), text)` ⇒ 同一条
       `model->index(i, modelColumn, root)` + setData（:2434-2441）。
       旧实现按平铺行号落点：设根后提交会把文本写进顶层第 i 行；这里要求
       落在根的第 i 子节点，且条目文本/角色读回一致。 */
    XComboBox_setCurrentIndex(cb, 1);
    XComboBox_setInsertPolicy(cb, XComboBoxInsertPolicy_InsertAtCurrent);
    XComboBox_setEditable(cb, true);
    XQ_REQUIRE(XComboBox_lineEdit(cb) != NULL);
    XComboBox_setEditText_2(cb, "c1y");
    {
        XLineEdit* ed = XComboBox_lineEdit(cb);
        XVarList* args = XVarList_create(0);
        XQ_REQUIRE(args != NULL);
        XObject_emitSignal((XObject*)ed,
                           (size_t)XLineEdit_returnPressed_signal(ed),
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    XQ_EQ_I64(XComboBox_count(cb), 2); /* InsertAtCurrent 不插行。 */
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "c1y");
    XQ_EQ_STR(XComboBox_currentText_2(cb), "c1y");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 1, XItemDataRole_EditRole), "c1y");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c1Idx, XItemDataRole_EditRole)), "c1y");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "r1"); /* 顶层同号行不动。 */
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 3, 0), "r3"); /* 根外顶层行不动。 */
    /* 角色与文本同节点：写 UserRole 后经条目/模型两条读径一致。 */
    XComboBox_setItemData_4(cb, 1, XItemDataRole_UserRole, "u1");
    XQ_EQ_STR(XComboBox_itemData_2(cb, 1), "u1");
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRoleIndex(
                  m, &c1Idx, XItemDataRole_UserRole)), "u1");
    /* 顶层的同号格没有被角色写污染（旧实现读/写平面 (1,0) 时会有的值）。 */
    XQ_CHECK(XAbstractItemModel_dataRole(
                 m, 1, 0, XItemDataRole_UserRole) == NULL);

    /* 判别「真按根解析」而不是盲写顶层第 i 行：子节点只有第 0 列
       （columnCountAt(root)==1），把 modelColumn 设成 1 后
       `index(i, 1, root)` 无效 ⇒ Qt 的 setData 不落盘；而顶层 (1,1) 这一
       格**是存在的**（模型建维即 4×2、内容为空）——旧实现盲写
       setData(m, 1, 1, "bad") 会把它写脏，断言即红。 */
    XComboBox_setModelColumn(cb, 1);
    XQ_EQ_I64(XComboBox_count(cb), 2); /* rowCount(root) 与 modelColumn 无关。 */
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "");
    XComboBox_setItemText_2(cb, 1, "bad");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "");
    XComboBox_setModelColumn(cb, 0);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "c1y"); /* 回到第 0 列仍是提交值。 */

    /* 编辑提交版本的同一条判别（旧实现盲写顶层）：modelColumn=1 时根下
       子行没有该列 ⇒ `index(i, 1, root)` 无效 ⇒ fail-closed 不写；顶层
       (1,1) 这一格存在（4×2 建维、内容为空），被写脏即红。 */
    XComboBox_setModelColumn(cb, 1);
    XComboBox_setEditText_2(cb, "badE");
    {
        XLineEdit* ed = XComboBox_lineEdit(cb);
        XVarList* args = XVarList_create(0);
        XQ_REQUIRE(args != NULL);
        XObject_emitSignal((XObject*)ed,
                           (size_t)XLineEdit_returnPressed_signal(ed),
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "");
    XComboBox_setModelColumn(cb, 0);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "c1y");

    /* 复位全量根：镜像回到顶层 4 行。**不再有坐标巧合**——子节点数据
       挂在 internalId 节点上，顶层行 0 仍是 "r0"（不是子节点的 "c0z"）。 */
    XComboBox_setRootModelIndex(cb, 0, 0);
    XQ_EQ_I64(XComboBox_count(cb), 4);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "r0");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 3), "r3");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c0Idx, XItemDataRole_DisplayRole)), "c0z");

    /* 全量根（缺省）下同一条通道不退化为「不写」：编辑提交仍落顶层第 i
       行（roleCellAt 的全量根分支 = (index, modelColumn)）。 */
    XComboBox_setCurrentIndex(cb, 0);
    XComboBox_setEditText_2(cb, "c0w");
    {
        XLineEdit* ed = XComboBox_lineEdit(cb);
        XVarList* args = XVarList_create(0);
        XQ_REQUIRE(args != NULL);
        XObject_emitSignal((XObject*)ed,
                           (size_t)XLineEdit_returnPressed_signal(ed),
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "c0w");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c0w");

    /* 外部模型为借用：先删组合框（含其弹层视图/默认委托），再删模型。 */
    XClassDelete((XClass*)cb);
    XClassDelete((XClass*)m);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ③c itemData/setItemData 的 role 维度（Qt 6.8） ==== */
/* Qt 6.8 依据：
 *  - qcombobox.h:130 `QVariant itemData(int index, int role = Qt::UserRole) const`
 *    与 `void setItemData(int index, const QVariant &value, int role = Qt::UserRole)`；
 *  - qcombobox.cpp:2273-2280 itemData ⇒ `model->data(model->index(index,
 *    modelColumn, d->root), role)`；:2459-2467 setItemData ⇒ 同一索引上的
 *    `model->setData(..., role)`；
 *  - qcombobox.cpp:1435-1437 itemText ⇒ 取 itemRole()（可编辑 EditRole、
 *    否则 DisplayRole）⇒ `itemData(i, DisplayRole) == itemText(i)`；
 *  - dataChanged 的 roles 只含非文本角色时不得重发 currentTextChanged
 *    （qcombobox.cpp:1088-1115 的 roles 分支）。
 * X 侧分层（见 XComboBox.h 的 setItemData_3/itemData_3 注记）：UserRole
 * 仍走组合框平行数组（单参入口/currentData/findData 口径不变），
 * Display/Edit 走条目文本，其余角色走 XAbstractItemModel 的逐角色表
 * （m_roleCells，GAP-05）。 */

XQ_TEST(XComboBox, itemDataRoleDimension)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XQ_REQUIRE(cb != NULL);
    XComboBox_addItems_2(cb, (const char* const[]){ "Alpha", "Beta", NULL });
    cb_resetProbes();
    cb_attachProbes(cb);

    /* ---- ① UserRole（缺省 role）与自定义 role 互不串 ---- */
    XComboBox_setItemData_4(cb, 0, XItemDataRole_UserRole, "u0");
    XComboBox_setItemData_4(cb, 0, XItemDataRole_ToolTipRole, "tip0");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_UserRole), "u0");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_ToolTipRole), "tip0");
    /* 单参入口（既有口径）与 role=UserRole 同源；另有 role 数据不串到它。 */
    XQ_EQ_STR(XComboBox_itemData_2(cb, 0), "u0");
    XQ_EQ_STR(XString_toUtf8(XComboBox_currentData(cb)), "u0");
    XQ_EQ_I64(XComboBox_findData_3(cb, "u0",
                                   XComboBoxMatchExactly |
                                       XComboBoxMatchCaseSensitive), 0);
    /* 未写的 role/条目返回 NULL（等价 Qt 无效 QVariant）。 */
    XQ_CHECK(XComboBox_itemData_3(cb, 1, XItemDataRole_UserRole) == NULL);
    XQ_CHECK(XComboBox_itemData_3(cb, 1, XItemDataRole_ToolTipRole) == NULL);
    /* 逐条目独立。 */
    XComboBox_setItemData_4(cb, 1, XItemDataRole_ToolTipRole, "tip1");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 1, XItemDataRole_ToolTipRole), "tip1");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_ToolTipRole), "tip0");
    /* 写 UserRole/自定义 role 不发文本信号（此段为内部模型，文本信号
       本来就没有；外部模型的 roles 掩码门在 ④ 段锁）。 */
    XQ_EQ_I64(cb_textChanged, 0);

    /* ---- ② Display/Edit 角色 == 条目文本（Qt itemRole() 口径） ---- */
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DisplayRole),
              "Alpha");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 1, XItemDataRole_EditRole), "Beta");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DisplayRole),
              XComboBox_itemText_2(cb, 0));
    /* 写 Display 角色 ⇒ 改条目文本（Qt setItemData 即 setData）；当前项
       文本变化走既有 currentTextChanged 通道。 */
    XComboBox_setItemData_4(cb, 0, XItemDataRole_DisplayRole, "Alpha2");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "Alpha2");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DisplayRole),
              "Alpha2");
    XQ_EQ_I64(cb_textChanged, 1);
    /* 文本角色与 UserRole 互不串。 */
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_UserRole), "u0");

    /* ---- ③ 内部（懒建）模型：角色值随条目删除/插入平移、清空不残留 ---- */
    {
        XComboBox* own = XComboBox_create(NULL, 0);
        XQ_REQUIRE(own != NULL);
        XComboBox_addItems_2(own,
                             (const char* const[]){ "r0", "r1", "r2", NULL });
        XComboBox_setItemData_4(own, 0, XItemDataRole_ToolTipRole, "t0");
        XComboBox_setItemData_4(own, 1, XItemDataRole_ToolTipRole, "t1");
        XComboBox_setItemData_4(own, 2, XItemDataRole_ToolTipRole, "t2");
        XQ_EQ_STR(XComboBox_itemData_4(own, 1, XItemDataRole_ToolTipRole),
                  "t1");
        /* 删首行 ⇒ r1/r2 左移，角色值必须跟着条目走（模型行同步删除，
           角色表随行平移——否则 t0 会挂到 r1 上）。 */
        XComboBox_removeItem(own, 0);
        XQ_EQ_STR(XComboBox_itemText_2(own, 0), "r1");
        XQ_EQ_STR(XComboBox_itemData_4(own, 0, XItemDataRole_ToolTipRole),
                  "t1");
        XQ_EQ_STR(XComboBox_itemData_4(own, 1, XItemDataRole_ToolTipRole),
                  "t2");
        /* 插入首行 ⇒ 角色值右移，新行无角色数据。 */
        XComboBox_insertItem_2(own, 0, "r0b");
        XQ_EQ_STR(XComboBox_itemText_2(own, 1), "r1");
        XQ_EQ_STR(XComboBox_itemData_4(own, 1, XItemDataRole_ToolTipRole),
                  "t1");
        XQ_CHECK(XComboBox_itemData_3(own, 0,
                                      XItemDataRole_ToolTipRole) == NULL);
        /* 清空后重填：旧行的角色值不得残留到新条目上。 */
        XComboBox_clear(own);
        XComboBox_addItem_2(own, "fresh");
        XQ_CHECK(XComboBox_itemData_3(own, 0,
                                      XItemDataRole_ToolTipRole) == NULL);
        XQ_EQ_STR(XComboBox_itemText_2(own, 0), "fresh");
        XClassDelete((XClass*)own);
    }

    /* ---- ④ 外部模型：role 读写直通模型的逐角色表（Qt model->data） ---- */
    {
        XAbstractItemModel* m = XAbstractItemModel_create();
        XQ_REQUIRE(m != NULL);
        XAbstractItemModel_setDimension(m, 2, 1);
        XAbstractItemModel_setData_2(m, 0, 0, "m0");
        XAbstractItemModel_setData_2(m, 1, 0, "m1");
        XComboBox_setModel(cb, m);
        XQ_REQUIRE(XComboBox_count(cb) == 2);
        XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "m0");
        cb_resetProbes();

        /* 经组合框写自定义 role ⇒ 落模型（role 与 UserRole 两条通道互不串）。 */
        XComboBox_setItemData_4(cb, 0, XItemDataRole_ToolTipRole, "mtip");
        XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                      m, 0, 0, XItemDataRole_ToolTipRole)), "mtip");
        XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_ToolTipRole),
                  "mtip");
        XQ_EQ_STR(XComboBox_itemData_2(cb, 0), "");
        /* 非文本角色写入不得伪装成文本变化（Qt dataChanged roles 门）。 */
        XQ_EQ_I64(cb_textChanged, 0);
        XQ_EQ_I64(cb_indexChanged, 0);

        /* 绕过组合框直写模型 role ⇒ 组合框按同一通道读得到（外部模型取数）。 */
        {
            XMap* roles = XMap_create(sizeof(int), sizeof(const XString*),
                                      (XCompare)Xint_compare);
            XString* val = XString_create_utf8("s1");
            int role = (int)XItemDataRole_StatusTipRole;
            if (roles && val) {
                const XString* borrow = val;
                XMap_insert_base((XMapBase*)roles, &role, &borrow);
                XQ_CHECK(XAbstractItemModel_setItemData(m, 1, 0, roles));
            } else {
                xq_fail_at(__FILE__, __LINE__, "role 夹具分配失败");
            }
            if (roles) XClassDelete((XClass*)roles);
            if (val) XClassDelete((XClass*)val);
        }
        XQ_EQ_STR(XComboBox_itemData_4(cb, 1, XItemDataRole_StatusTipRole),
                  "s1");

        /* Display/Edit 读写仍落在条目文本（外部模型回写 m_cells）。 */
        XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DisplayRole),
                  "m0");
        XComboBox_setItemData_4(cb, 0, XItemDataRole_EditRole, "m0x");
        XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "m0x");
        XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "m0x");
        XQ_EQ_I64(cb_textChanged, 1); /* 行 0 是当前项 ⇒ 文本变化发一次。 */

        /* 真实树根：role 坐标取 index(i, modelColumn, root)（根下子索引）。
           〔SP-03〕子节点数据走 internalId 节点通道：镜像文本/角色都按
           节点读，平面 (0,0) 不再被借道（旧实现因坐标巧合全绿）。 */
        {
            XModelIndex rootIdx;
            XModelIndex childIdx;
            XString* s;
            XQ_CHECK(XAbstractItemModel_appendTreeNode(m, NULL, 1, 0) >= 0);
            rootIdx = XAbstractItemModel_indexTree(m, 1, 0, NULL);
            XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
            XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 0, 0) >=
                       0);
            childIdx = XAbstractItemModel_indexTree(m, 0, 0, &rootIdx);
            XQ_REQUIRE(XModelIndex_isValid(&childIdx));
            s = XString_create_utf8("m0x");
            XQ_REQUIRE(s != NULL);
            XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
                m, &childIdx, XItemDataRole_DisplayRole, s));
            XClassDelete((XClass*)s);
            XComboBox_setRootModelIndex(cb, 1, 0);
            XQ_EQ_I64(XComboBox_count(cb), 1);
            XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "m0x");
            XComboBox_setItemData_4(cb, 0, XItemDataRole_WhatsThisRole,
                                    "rootRole");
            /* 子索引 = 根下子节点 (0,0) ⇒ 角色落在**节点角色表**（按
               internalId），平面 (0,0) 的同名角色必须仍为空。 */
            XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRoleIndex(
                          m, &childIdx, XItemDataRole_WhatsThisRole)),
                      "rootRole");
            XQ_CHECK(XAbstractItemModel_dataRole(
                         m, 0, 0, XItemDataRole_WhatsThisRole) == NULL);
            XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_WhatsThisRole),
                      "rootRole");
            XComboBox_setRootModelIndex(cb, 0, 0);
            XQ_EQ_I64(XComboBox_count(cb), 2);
        }

        /* ---- ⑤ 非法 role / 越界索引：fail-closed（不崩、读 NULL、不落盘） ---- */
        XComboBox_setItemData_4(cb, 0, -3, "bad");
        XQ_CHECK(XComboBox_itemData_3(cb, 0, -3) == NULL);
        XComboBox_setItemData_4(cb, 0, 70000, "bad"); /* >= 2^16 打包边界。 */
        XQ_CHECK(XComboBox_itemData_3(cb, 0, 70000) == NULL);
        XQ_CHECK(XComboBox_itemData_3(cb, 9, XItemDataRole_ToolTipRole) ==
                 NULL);
        XComboBox_setItemData_4(cb, 9, XItemDataRole_ToolTipRole, "x");
        XQ_CHECK(XComboBox_itemData_3(cb, -1, XItemDataRole_ToolTipRole) ==
                 NULL);

        /* 外部模型为借用：先删组合框（含其弹层视图），再删模型。 */
        XClassDelete((XClass*)cb);
        XClassDelete((XClass*)m);
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    }
}

/* ==================== ④ 弹出状态机（showPopup/hidePopup） ========== */

XQ_TEST(XComboBox, showPopupEmptyNoop)
{
    XComboBox* cb = XComboBox_create(NULL, 0);

    XQ_REQUIRE(cb != NULL);
    XQ_CHECK(!XComboBox_popupVisible(cb));

    /* 空组合框不建弹层（Qt qcombobox.cpp:2621 `if (count() <= 0) return;`）。 */
    XComboBox_showPopup(cb);
    XQ_CHECK(!XComboBox_popupVisible(cb));

    /* 未弹出时 hidePopup 为空操作（幂等）。 */
    XComboBox_hidePopup(cb);
    XQ_CHECK(!XComboBox_popupVisible(cb));

    /* 有条目时仍应能创建弹层视图对象（不显示窗口，仅对象契约）。 */
    XComboBox_addItem_2(cb, "only");
    XQ_CHECK_PTR(XComboBox_view(cb));
    XComboBox_hidePopup(cb);
    XQ_CHECK(!XComboBox_popupVisible(cb));

    XClassDelete((XClass*)cb);
}

/* ==================== ⑥ sizeAdjustPolicy 缓存/首显冻结（P0-04） ====== */
/* Qt 6.8 依据：
 *  - 缺省档 AdjustToContentsOnFirstShow（qcombobox_p.h:396）；
 *  - sizeHint 缓存（qcombobox.cpp:2508-2521 `recomputeSizeHint(sh)` 的
 *    `if (!sh.isValid())`）；
 *  - 首显失效一次并置 shownOnce（qcombobox.cpp:3090-3099）；
 *  - 内容变化只在 AdjustToContents 档失效（rowsInserted :1110-1125、
 *    rowsRemoved :1150-1161、dataChanged :1084-1098、modelChanged
 *    :3447-3455）；
 *  - setSizeAdjustPolicy 切换即失效重算（:1617-1625）、
 *    setMinimumContentsLength 只在前两档失效（:1650-1661）、
 *    setIconSize 无条件失效（:1685-1691）。 */
XQ_TEST(XComboBox, sizeAdjustPolicyCacheAndFirstShow)
{
    XComboBox* frozen = XComboBox_create(NULL, 0);
    XComboBox* driven = XComboBox_create(NULL, 0);
    XSize h1;
    XSize hShown;
    XSize hFrozen;
    XSize hGrown;

    XQ_REQUIRE(frozen != NULL);
    XQ_REQUIRE(driven != NULL);

    /* ---- 缺省档（P0-04）：AdjustToContentsOnFirstShow ---- */
    XQ_EQ_I64(XComboBox_sizeAdjustPolicy(frozen),
              XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow);
    /* 非法档忽略（Qt 无该档；越界值不落位）。 */
    XComboBox_setSizeAdjustPolicy(frozen, 3);
    XQ_EQ_I64(XComboBox_sizeAdjustPolicy(frozen),
              XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow);

    /* ---- 首显后冻结：内容变化不再变宽（缺省档） ---- */
    XComboBox_addItem_2(frozen, "AA");
    h1 = XWidget_sizeHint_base((XWidget*)frozen);
    XQ_CHECK(h1.width > 0);
    /* 首次显示：showEvent 失效一次并重算，随后 shownOnce 置位。 */
    XWidget_show((XWidget*)frozen);
    hShown = XWidget_sizeHint_base((XWidget*)frozen);
    XQ_EQ_I64(hShown.width, h1.width);
    /* 首显后追加超长项：缺省档不再失效 ⇒ 首选宽冻结（Qt 同）。 */
    XComboBox_addItem_2(frozen,
                        "AVeryLongItemTextThatWouldGrowTheComboWidthIf"
                        "ThePolicyWereContentDriven0123456789");
    hFrozen = XWidget_sizeHint_base((XWidget*)frozen);
    XQ_EQ_I64(hFrozen.width, hShown.width);

    /* ---- 切到 AdjustToContents：立即失效重算并随内容变宽 ---- */
    XComboBox_setSizeAdjustPolicy(frozen,
                                  XComboBoxSizeAdjustPolicy_AdjustToContents);
    XQ_EQ_I64(XComboBox_sizeAdjustPolicy(frozen),
              XComboBoxSizeAdjustPolicy_AdjustToContents);
    /* 切换即重算（qcombobox.cpp:1617-1625）⇒ 长项已计入。 */
    hGrown = XWidget_sizeHint_base((XWidget*)frozen);
    XQ_CHECK(hGrown.width > hFrozen.width);
    /* 内容驱动档：再追加更长项继续变宽。 */
    XComboBox_addItem_2(frozen,
                        "EvenLongerItemTextForContentDrivenPolicyCheck"
                        "0123456789012345678901234567890123456789");
    {
        XSize hMore = XWidget_sizeHint_base((XWidget*)frozen);
        XQ_CHECK(hMore.width > hGrown.width);
    }

    /* ---- 内容驱动档同样由 removeItem/clear 失效 ---- */
    {
        int before = XWidget_sizeHint_base((XWidget*)frozen).width;
        XComboBox_clear(frozen);
        XComboBox_addItem_2(frozen, "z");
        XQ_CHECK(XWidget_sizeHint_base((XWidget*)frozen).width < before);
    }

    /* ---- 内容驱动档对照（driven）：未显示也随内容变宽 ---- */
    XComboBox_setSizeAdjustPolicy(driven,
                                  XComboBoxSizeAdjustPolicy_AdjustToContents);
    XComboBox_addItem_2(driven, "w");
    {
        XSize w1 = XWidget_sizeHint_base((XWidget*)driven);
        XComboBox_addItem_2(driven,
                            "AReallyLongItemNameToForceWidthGrowth0123456789");
        XQ_CHECK(XWidget_sizeHint_base((XWidget*)driven).width > w1.width);
    }
    /* 显示一次不改变内容驱动档的后续行为（冻结只属首显档）。 */
    XWidget_show((XWidget*)driven);
    {
        int wShown = XWidget_sizeHint_base((XWidget*)driven).width;
        XComboBox_addItem_2(driven,
                            "YetAnotherLongItemNameForPostShowGrowth"
                            "012345678901234567890123456789");
        XQ_CHECK(XWidget_sizeHint_base((XWidget*)driven).width > wShown);
    }

    XClassDelete((XClass*)frozen);
    XClassDelete((XClass*)driven);
}

/* ==================== ⑥b sizeAdjustPolicy 场景的重复轮次堆账目 ======== */
/**
 * @brief 框架分配器在用字节（系统堆 + 多级池 + 可变池，同 xq_align_run.c 的
 *        xq_mem_now 口径）。
 */
static size_t xcb_memNow(void)
{
    XMemoryStatistics sys = XMemory_statistics_2(XMEMORY_TYPE_SYSTEM);
    XMemoryStatistics mp = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
    XMemoryStatistics vp = XMemory_statistics_2(XMEMORY_TYPE_VARIABLEPOOL);
    return sys.systemBytes + mp.poolUsedBytes + vp.poolUsedBytes;
}

/**
 * @brief 跑一遍「sizeAdjustPolicy 缓存/首显冻结」场景（与上面
 *        `sizeAdjustPolicyCacheAndFirstShow` 用例同步骤、同对象生命周期）。
 * @details 抽成独立函数是为了让「重复 20 轮」的堆账目用例与行为用例跑的是
 *          **同一段代码路径**——行为用例锁语义，本用例锁账目。
 */
static void xcb_runSizeAdjustScenario(void)
{
    XComboBox* frozen = XComboBox_create(NULL, 0);
    XComboBox* driven = XComboBox_create(NULL, 0);
    if (!frozen || !driven)
    {
        if (frozen) XClassDelete((XClass*)frozen);
        if (driven) XClassDelete((XClass*)driven);
        return;
    }
    /* 缺省档 + 非法档忽略 */
    XComboBox_setSizeAdjustPolicy(frozen, 3);
    /* 内容 → 首显冻结 */
    XComboBox_addItem_2(frozen, "AA");
    (void)XWidget_sizeHint_base((XWidget*)frozen);
    XWidget_show((XWidget*)frozen);
    (void)XWidget_sizeHint_base((XWidget*)frozen);
    XComboBox_addItem_2(frozen,
                        "AVeryLongItemTextThatWouldGrowTheComboWidthIf"
                        "ThePolicyWereContentDriven0123456789");
    (void)XWidget_sizeHint_base((XWidget*)frozen);
    /* 切到内容驱动档：立即失效重算并随内容变宽 */
    XComboBox_setSizeAdjustPolicy(frozen,
                                  XComboBoxSizeAdjustPolicy_AdjustToContents);
    (void)XWidget_sizeHint_base((XWidget*)frozen);
    XComboBox_addItem_2(frozen,
                        "EvenLongerItemTextForContentDrivenPolicyCheck"
                        "0123456789012345678901234567890123456789");
    (void)XWidget_sizeHint_base((XWidget*)frozen);
    /* clear/重加同样触发失效 */
    XComboBox_clear(frozen);
    XComboBox_addItem_2(frozen, "z");
    (void)XWidget_sizeHint_base((XWidget*)frozen);
    /* 内容驱动档对照组：未显示也随内容变宽 + 首显后仍变宽 */
    XComboBox_setSizeAdjustPolicy(driven,
                                  XComboBoxSizeAdjustPolicy_AdjustToContents);
    XComboBox_addItem_2(driven, "w");
    (void)XWidget_sizeHint_base((XWidget*)driven);
    XComboBox_addItem_2(driven,
                        "AReallyLongItemNameToForceWidthGrowth0123456789");
    (void)XWidget_sizeHint_base((XWidget*)driven);
    XWidget_show((XWidget*)driven);
    (void)XWidget_sizeHint_base((XWidget*)driven);
    XComboBox_addItem_2(driven,
                        "YetAnotherLongItemNameForPostShowGrowth"
                        "012345678901234567890123456789");
    (void)XWidget_sizeHint_base((XWidget*)driven);

    XClassDelete((XClass*)frozen);
    XClassDelete((XClass*)driven);
}

/**
 * @brief 「sizeAdjustPolicy 缓存/首显冻结」场景连跑 20 轮：逐轮堆计数净增
 *        有界（±16 记账振荡带），20 轮累计净增亦在带内。
 * @details 背景（B3 批复核员记录的「偶发 +144 字节」，2026-11-18 B4 批
 *          定位取证）：
 *          - 该用例的堆增长**不是每轮泄漏**，而是**进程级一次性懒初始化**：
 *            首遍把 FreeType 字体族 `XFontOutlineCommon` 一次性载入
 *            （XFontFt_ensureFamily → XFont_readFileBytes → 3,511,584 字节，
 *            gdb 取证栈：XPainter_textWidth → painterBitmapFont → XFont_face
 *            → XFontFt_fileInfo → XFontFt_ensureFamily → XFont_readFileBytes），
 *            复核遍不再增长（实测复核遍 +0，6/6 次）。
 *          - 「+144」是**归属漂移**：这笔一次性初始化由「第一个测文本的用例」
 *            买单，取决于同进程里用例的排序/筛选。实测同一用例在不同筛选下
 *            的首遍增量：单独跑 +3,849,680；`--filter=XComboBox.s` +2,896；
 *            `--filter=XComboBox`（19 个用例）时前面的用例已买单，本用例只剩
 *            **+144** 的残量；换个筛选顺序残量又会变成别的值（+424/+888）。
 *          - 因此本用例的判据是「**预热一轮之后，20 轮累计净增有界（±16
 *            记账振荡带）**」：预热轮把进程级一次性懒初始化付掉，随后 20
 *            轮的**累计**净增必须落在 ±16 的振荡带内——这既锁住「场景本身
 *            无每轮泄漏」（真泄漏每轮 L 字节 ⇒ 累计 20L ≥ 160 必越界），
 *            又不会把一次性初始化误判成泄漏；**不是**写成「累计恒等于 0」
 *            （二值振荡在 20 轮边界可能留 ±16 残量，写 0 只会造假红）。
 *          - **逐轮 ±16 字节的记账抖动（已定位，非泄漏）**：逐轮测得
 *            Δ ∈ {−16, 0, +16}（实测 10 次 × 20 轮 = 200 轮，无第四种取值）。
 *            gdb 逐事件取证
 *            （断点 xmemory_stat_alloc / xmemory_stat_release）显示差异来自
 *            「XWindow 图标副本」与「XString UTF-8 缓存」两块**成对**的
 *            分配/释放：某轮多建一个 XIcon（XIcon_create_ex → XWindow_
 *            copyIcon，40B）少释放一个 XString 缓存（XString_deinitCache，
 *            88B），另一轮相反 ⇒ 净额 ±16 而非单调增长。系统堆按
 *            malloc_usable_size 记账 ⇒ 粒度 16 字节（可用字节 ≡ 8 (mod 16)，
 *            差值必为 16 的倍数）。
 *          - 抖动是**有界二值振荡**（堆计数在相邻两个记账档之间来回），
 *            不是单调漂移：故 20 轮终点相对起点最多偏 ±16（实测：20 轮累计
 *            ∈ {0, −16, +16}），逐轮 Δ ∈ {−16, 0, +16}（实测 200/200 轮
 *            无第四种取值）。**判据据此写成「有界」而不是「恒等于 0」**：
 *            每轮真泄漏 L 字节 ⇒ 20 轮累计 20L ≥ 160 ≫ 16 ⇒ 仍必被抓住；
 *            而把二值振荡的边界残量写成 0 只会制造假红（实测 3 次全量跑
 *            中有 1 次因累计 −16 报红）。
 * @note 堆计数口径同 xq_align_run.c 的 xq_mem_now（系统堆 + 多级池 +
 *       可变池）；系统堆按 malloc_usable_size 记账 ⇒ 差值粒度为 16 字节，
 *       断言判「逐轮 |Δ| ≤ 16、20 轮累计 |Σ| ≤ 16、档位带宽 ≤ 16」。
 */
XQ_TEST(XComboBox, sizeAdjustPolicyRepeatedRoundsNoLeak)
{
    int round;
    size_t before;
    size_t after;
    long long delta;
    long long cumulative = 0;
    long long worst = 0;
    size_t levelMin;
    size_t levelMax;

    /* 预热轮：付掉进程级一次性懒初始化（字体族加载等）。 */
    xcb_runSizeAdjustScenario();

    before = xcb_memNow();
    levelMin = before;
    levelMax = before;
    for (round = 1; round <= 20; ++round)
    {
        xcb_runSizeAdjustScenario();
        after = xcb_memNow();
        delta = (long long)after - (long long)before;
        before = after;
        cumulative += delta;
        if (delta > worst) worst = delta;
        if (delta < -worst) worst = -delta;
        if (after < levelMin) levelMin = after;
        if (after > levelMax) levelMax = after;
        /* 逐轮抖动上限：实测振幅恒为 ±16（成对配平的记账步长，见头注）。 */
        XQ_CHECK_MSG(delta >= -16 && delta <= 16,
                     "第 %d/20 轮场景堆计数变动 %+lld 字节，超出 ±16 的记账"
                     "抖动带（真泄漏会远超该量级，且累计判据也会红）",
                     round, delta);
    }
    /* 主判据：20 轮累计净增有界（=「重复跑 20 轮堆计数不增长」）。真泄漏
       每轮 L 字节 ⇒ 累计 20L ≥ 160，必被这条抓住。 */
    XQ_CHECK_MSG(cumulative >= -16 && cumulative <= 16,
                 "20 轮累计堆增长 %+lld 字节，超出 ±16 的二值振荡带"
                 "（每轮真泄漏 L 字节会累计 20L ≥ 160 ⇒ 必越界）", cumulative);
    XQ_CHECK_MSG(worst <= 16, "20 轮中最差一轮堆计数变动 %+lld 字节", worst);
    /* 计数档位带：20 轮内堆计数只在相邻两个记账档之间振荡（带宽 16），
       不发生单调漂移（真泄漏 ⇒ 带宽随轮数线性张开）。 */
    XQ_CHECK_MSG((long long)levelMax - (long long)levelMin <= 16,
                 "20 轮内堆计数档位带宽 %+lld 字节（应 ≤ 16：抖动是有界振荡，"
                 "真泄漏会让带宽随轮数线性张开）",
                 (long long)levelMax - (long long)levelMin);
}

/* ==================== ⑦ sizeHint 空列表基线/占位/图标/frame（P0-89） == */
/* Qt 6.8 依据（recomputeSizeHint，qcombobox.cpp:347-390）：
 *  - 空列表宽 = 7×fm.horizontalAdvance('x')（:361-364）；
 *  - 带图标项宽 += iconSize.width()+4，最小高 iconSize.height()+2
 *    （:357-364 / :387-390）；
 *  - placeholder 计入首选宽（:380-382）；
 *  - frame 参与 CT_ComboBox 内容尺寸（initStyleOption `option->frame =
 *    d->frame`，:1240；本库 XCommonStyle 的 XStyleCT_ComboBox 分支读
 *    m_spinFrame 定 frameWidth）。 */
XQ_TEST(XComboBox, sizeHintEmptyBaselinePlaceholderAndFrame)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XFont font;
    int xw;
    XSize hEmpty;
    XSize hPlaceholder;
    XSize hFrameOn;
    XSize hFrameOff;

    XQ_REQUIRE(cb != NULL);
    font = XWidget_font((const XWidget*)cb);
    xw = XPainter_textWidth(&font, "x");
    XClassDeinit((XClass*)&font);
    XQ_CHECK(xw > 0);

    /* ---- 空列表基线宽 > 7×'x'（P0-89①；改前 maxW=0 ⇒ 只剩按钮/边距） ---- */
    hEmpty = XWidget_sizeHint_base((XWidget*)cb);
    XQ_CHECK(hEmpty.width > 7 * xw);
    XQ_CHECK(hEmpty.height > 0);

    /* ---- placeholder 计入首选宽（P0-89②）----
       Qt 6.8 qcombobox.cpp:1710-1725：currentIndex()==-1 时非空占位只
       update()（**不重算 sizeHint**），清空占位才 setCurrentIndex(0)。
       先给一个当前项（currentIndex!=-1 ⇒ updateGeometry 分支）再验证
       占位撑宽；旧实现无条件重算，下面两条新断言会被它做假绿。 */
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    /* 〔2026-12-11 第五波复核修复订正〕Qt rowsInserted 的空表自动选首项
     * 带 `placeholderText.isEmpty()` 门（qcombobox.cpp:1128-1130）⇒
     * 先设非空占位再 addItem 时 currentIndex 保持 -1，setPlaceholderText
     * 走「只 update 不重算」分支（:1710-1725），尺寸提示不会因占位变宽。
     * 旧用例假设 addItem 必选首项，锁的是非 Qt 前提。要与 Qt 对齐地验证
     * 「当前项存在时占位撑宽」，必须**先 addItem（无占位 ⇒ 自动选 0）**，
     * 再设占位（currentIndex!=-1 ⇒ updateGeometry 分支）。 */
    XComboBox_addItem_2(cb, "A");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);
    XComboBox_setPlaceholderText_2(
        cb, "A rather long placeholder text to dominate the width 0123456789");
    hPlaceholder = XWidget_sizeHint_base((XWidget*)cb);
    XQ_CHECK(hPlaceholder.width > hEmpty.width); /* 当前项态重算并计入占位。 */
    XComboBox_setPlaceholderText_2(cb, "an even longer placeholder 0123456789");
    hPlaceholder = XWidget_sizeHint_base((XWidget*)cb);
    XQ_CHECK(hPlaceholder.width > hEmpty.width);
    XComboBox_clear(cb); /* 回 -1，验证清空占位落地首项。 */
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    XComboBox_addItem_2(cb, "A");
    XComboBox_addItem_2(cb, "B");
    XComboBox_setCurrentIndex(cb, -1);
    XComboBox_setPlaceholderText_2(cb, "hint");
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    XComboBox_setPlaceholderText_2(cb, "");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0); /* 清空 => setCurrentIndex(0)。 */

    /* ---- frame 参与尺寸（P3-55 承载：m_frame → opt.m_spinFrame） ----
     * 置 AdjustToContents 使内容变化触发重算（setFrame 本身只 update，
     * Qt 同：qcombobox.cpp setFrame 只 update）。 */
    XComboBox_setSizeAdjustPolicy(cb,
                                  XComboBoxSizeAdjustPolicy_AdjustToContents);
    XComboBox_addItem_2(cb, "FFFFFF");
    hFrameOn = XWidget_sizeHint_base((XWidget*)cb);
    XComboBox_setFrame(cb, false);
    XQ_CHECK(!XComboBox_hasFrame(cb));
    XComboBox_addItem_2(cb, ""); /* 空项不改宽，只触发重算 */
    hFrameOff = XWidget_sizeHint_base((XWidget*)cb);
    XQ_CHECK(hFrameOff.width < hFrameOn.width);
    XQ_CHECK(hFrameOff.height < hFrameOn.height);
    XComboBox_setFrame(cb, true);

    XClassDelete((XClass*)cb);
}

/* ==================== ⑧ 项图标：尺寸计入 + 弹层装饰（P3-56） ========= */
/* Qt 6.8 依据：CE_ComboBoxLabel 图标占 iconSize.width()+4、文本右移
 * （qcommonstyle.cpp:2227-2245）；recomputeSizeHint 带图标项 +iconSize+4
 * 与最小高 iconSize+2（qcombobox.cpp:357-364/387-390）；弹层走
 * DecorationRole（setItemIcon → model->setData(item, icon,
 * Qt::DecorationRole)，qcombobox.cpp:2446-2453），本库以弹层视图
 * DecorationRole 装饰承载（XListView.c:163-180 绘制）。
 * 环境口径：图标文件解码依赖图像插件；本用例先探针解码，可解码才断言
 * 装饰非空（同 XFontComboBoxAlignTest 的环境无关断言先例），尺寸计入
 * 只依赖路径非空、恒断言。 */
XQ_TEST(XComboBox, itemIconSizeAndDecoration)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XImage image;
    XIcon probe;
    XListView* view;
    int wNoIcon;
    int wWithIcon;
    bool decodable = false;
    const char* iconPath = "/tmp/xcombo_align_icon.png";

    XQ_REQUIRE(cb != NULL);
    XComboBox_setSizeAdjustPolicy(cb,
                                  XComboBoxSizeAdjustPolicy_AdjustToContents);
    XComboBox_addItem_2(cb, "Q");
    wNoIcon = XWidget_sizeHint_base((XWidget*)cb).width;

    /* 造一个可解码的 PNG 图标（8×8 纯色）。 */
    XImage_init_ex(&image, 8, 8, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFF3366CCu);
    XImage_save_2(&image, iconPath, "png", 100);
    XClassDeinit((XClass*)&image);
    XIcon_init_file_2(&probe, iconPath);
    decodable = !XIcon_isNull(&probe);
    XClassDeinit((XClass*)&probe);

    /* ---- 尺寸计入：带图标项宽 += iconSize+4（缺省 16 ⇒ +20） ---- */
    XComboBox_setIconSize(cb, 16);
    XQ_EQ_I64(XComboBox_iconSize(cb), 16);
    XComboBox_setItemIcon_2(cb, 0, iconPath);
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), iconPath);
    wWithIcon = XWidget_sizeHint_base((XWidget*)cb).width;
    XQ_EQ_I64(wWithIcon, wNoIcon + XComboBox_iconSize(cb) + 4);

    /* 图标尺寸变化 ⇒ sizeHint 无条件失效重算（qcombobox.cpp:1685-1691）。 */
    XComboBox_setIconSize(cb, 24);
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)cb).width,
              wNoIcon + 24 + 4);
    XComboBox_setIconSize(cb, 16);
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)cb).width, wWithIcon);

    /* ---- 弹层装饰：DecorationRole 逐行重放（解码成功时非空） ---- */
    view = XComboBox_view(cb);
    XQ_CHECK_PTR(view);
    if (decodable) {
        const void* deco = XAbstractItemView_itemDecoration(
            (XAbstractItemView*)view, 0, 0);
        XQ_CHECK_PTR(deco);
        /* 解码图按 iconSize 缩放（不放大过源图：源 8×8、请求 16×16 时
         * 实现可保持源尺寸），只断言非空且不超过 iconSize。 */
        if (deco) {
            XQ_CHECK(XImage_width((const XImage*)deco) > 0);
            XQ_CHECK(XImage_width((const XImage*)deco)
                     <= XComboBox_iconSize(cb));
        }
    }

    /* 清图标 ⇒ 尺寸回落且装饰清除（装饰表不得留旧借用指针）。 */
    XComboBox_setItemIcon_2(cb, 0, NULL);
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), "");
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)cb).width, wNoIcon);
    XQ_CHECK(XAbstractItemView_itemDecoration(
                 (XAbstractItemView*)view, 0, 0) == NULL);

    /* 图标随条目插入/移除平移（平行数组同步搬运）。 */
    XComboBox_addItem_2(cb, "R");
    XComboBox_setItemIcon_2(cb, 0, iconPath);
    XComboBox_insertItem_2(cb, 0, "S");
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), "");
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 1), iconPath);
    XComboBox_removeItem(cb, 0);
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), iconPath);

    XClassDelete((XClass*)cb);
    remove(iconPath);
#if XPIXMAPCACHE_ON
    /* 全局像素图缓存收尾清理：XIcon_pixmap 的缩放结果落进程级
     * XPixmapCache（qt_icon_scale/ 前缀）。[已根修 2026-11-16] sourceKey
     * 已由「文件名 hash + 源像素内容指纹」派生（XIcon.c
     * XIconPrivate_makeSourceKey / XPixmap_contentFingerprint），不再是
     * per-instance serial，同资源跨实例命中、不再每帧插新条目；但本用例
     * 触发的图标解码仍会为每个资源插入 1 条缓存条目，收尾清缓存把条目
     * 还给基线仍是必要的（Qt QPixmapCache 同款纯性能缓存语义，不是所有权
     * 泄漏），断言口径不变。 */
    XPixmapCache_clear();
#endif
}

/* ==================== ⑧b DecorationRole 即条目图标（2026-11-26） ====== */
/* Qt 6.8 依据：
 *  - qcombobox.h:130 `QVariant itemData(int index, int role = Qt::UserRole)
 *    const` / `void setItemData(int index, const QVariant&, int role =
 *    Qt::UserRole)`；
 *  - qcombobox.cpp:2273-2280 itemData ⇒ `model->data(model->index(index,
 *    modelColumn, d->root), role)`；:2459-2467 setItemData ⇒ 同一索引
 *    `model->setData(..., role)`；
 *  - qcombobox.cpp:2446-2453 setItemIcon ⇒ 同一格写 **DecorationRole**
 *    （`model->setData(item, icon, Qt::DecorationRole)`，:2451）；
 *    qcombobox.cpp:1772-1780 QComboBoxPrivate::itemIcon 又正是
 *    `model->data(index, Qt::DecorationRole)` ——Qt 侧 setItemIcon /
 *    itemIcon / setItemData(DecorationRole) 是**同一条通道**；
 *  - 绘制消费：闭态 CE_ComboBoxLabel 的 `!cb->currentIcon.isNull()` 分支
 *    （qcommonstyle.cpp:2232-2249：图标占 iconSize.width()+4、文本右移）、
 *    弹层项按装饰画图标（本库 XListView.c:1489 xlv_drawDecoration）。
 * 本库形状差异（对齐矩阵 §2 第 7 类「QIcon→图标路径」）：DecorationRole
 * 的值承载为**图标路径字符串**，事实源与 setItemIcon/itemIcon 同一平行
 * 数组 m_itemIcons。本用例锁：
 *  ① 写读往返（UTF-8 / XString 两个重载）+ 与 setItemIcon 双向互通；
 *  ② **不被当文本进布局宽度**：条目文本保持原样、sizeHint 只加
 *     iconSize+4（用例里的路径串 40+ 字符，一旦误路由到 Display/Edit
 *     通道，文本断言与宽度断言立刻红）；
 *  ③ 绘制真消费：可解码环境下弹层装饰非空、闭态 grab 的图标带里出现
 *     与无图标帧的差异像素且带外零差异（旧实现「只存不画」必红）；
 *  ④ 清 NULL 全链回落（读 NULL / itemIcon 空 / 装饰清除 / 宽度回落）+
 *     模型角色表同步（[2026-11-26 角色单源] DecorationRole 的事实源就是
 *     模型格，见下方 ⑧c 用例；本节锁「本地图标缓存与模型同一值」）。
 * 环境口径同 ⑧：图标解码依赖图像插件，先探针解码，可解码才断言装饰/
 * 像素（环境无关的写读/宽度断言照常）。 */

/** @brief 两帧等尺寸抓图在 [x0,x1)×[y0,y1) 的差异像素数（越界裁剪）。 */
static int xcdr_regionDiff(const XImage* a, const XImage* b, int x0, int y0,
                           int x1, int y1)
{
    int x;
    int y;
    int n = 0;
    if (!a || !b) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(a)) x1 = XImage_width(a);
    if (y1 > XImage_height(a)) y1 = XImage_height(a);
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
    return n;
}

XQ_TEST(XComboBox, itemDataDecorationRoleIsItemIcon)
{
    XComboBox* cb;
    XComboBox* px;
    XListView* view;
    XImage image;
    XIcon probe;
    XImage* noIconShot = NULL;
    XImage* iconShot = NULL;
    int wNoIcon;
    bool decodable = false;
    const char* iconPath = "/tmp/xcombo_align_decoration_role_icon.png";

    cb = XComboBox_create(NULL, 0);
    px = XComboBox_create(NULL, 0);
    XQ_REQUIRE(cb != NULL);
    XQ_REQUIRE(px != NULL);

    /* 造一个可解码的纯色 PNG（8×8，色值与本文件其它像素断言的调色板不撞）。 */
    XImage_init_ex(&image, 8, 8, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFF3366CCu);
    XImage_save_2(&image, iconPath, "png", 100);
    XClassDeinit((XClass*)&image);
    XIcon_init_file_2(&probe, iconPath);
    decodable = !XIcon_isNull(&probe);
    XClassDeinit((XClass*)&probe);

    /* ============ 数据面（文本 "Q"/"R"）：写读往返 + 宽度口径 ========== */
    XComboBox_setSizeAdjustPolicy(cb,
        XComboBoxSizeAdjustPolicy_AdjustToContents);
    XComboBox_addItem_2(cb, "Q");
    XComboBox_addItem_2(cb, "R");
    XComboBox_setIconSize(cb, 16);
    wNoIcon = XWidget_sizeHint_base((XWidget*)cb).width;

    /* ① 写（UTF-8 重载）⇒ 读回同一路径；itemIcon 同源。 */
    XComboBox_setItemData_4(cb, 0, XItemDataRole_DecorationRole, iconPath);
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DecorationRole),
              iconPath);
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), iconPath);
    /* ② 反向互通：setItemIcon 写进来 ⇒ itemData(DecorationRole) 读得到；
       NULL 抹掉两处同时回落（Qt 侧本就是同一个模型格/角色）。 */
    XComboBox_setItemIcon_2(cb, 0, NULL);
    XQ_CHECK(XComboBox_itemData_3(cb, 0,
                                  XItemDataRole_DecorationRole) == NULL);
    XComboBox_setItemIcon_2(cb, 0, iconPath);
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DecorationRole),
              iconPath);
    /* ③ XString 主版本重载同一条通道（入参借用，内部深拷贝）。 */
    {
        XString* s = XString_create_utf8(iconPath);
        XQ_REQUIRE(s != NULL);
        XComboBox_setItemData_3(cb, 0, XItemDataRole_DecorationRole, s);
        XClassDelete((XClass*)s);
    }
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DecorationRole),
              iconPath);

    /* ④ 不被当文本进布局宽度：条目文本原样、宽度只加 iconSize+4。
       路径串 40+ 字符远宽于单字形 —— 误路由到 Display/Edit 通道时，
       文本断言与宽度断言都会红。 */
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "Q");
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)cb).width,
              wNoIcon + XComboBox_iconSize(cb) + 4);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "Q");

    /* ⑤ 不串别的 role：UserRole 独立；DecorationRole 的模型格与本地图标
       缓存同值（[2026-11-26 角色单源] Qt 的 setItemIcon 就是写
       `model->data(mi, DecorationRole)`（qcombobox.cpp:2446-2453），
       两条入口同一格——旧实现「只把路径留在本地数组、模型恒空」会红）。 */
    XComboBox_setItemData_4(cb, 0, XItemDataRole_UserRole, "u0");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_UserRole), "u0");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DecorationRole),
              iconPath);
    {
        XAbstractItemModel* m = XComboBox_model(cb);
        XQ_CHECK_PTR(m);
        if (m) {
            /* setItemData(DecorationRole) ⇒ model()->data(DecorationRole)
               非 NULL 且同值（模型是角色值的唯一事实源）。 */
            XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                          m, 0, 0, XItemDataRole_DecorationRole)), iconPath);
            /* UserRole 同理（单参 setItemData 的缺省 role 写模型）。 */
            XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                          m, 0, 0, XItemDataRole_UserRole)), "u0");
        }
    }

    /* ⑥ 弹层装饰承载：可解码时逐行非空（XListView 按装饰画图标）。 */
    view = XComboBox_view(cb);
    XQ_CHECK_PTR(view);
    if (decodable && view) {
        const void* deco = XAbstractItemView_itemDecoration(
            (XAbstractItemView*)view, 0, 0);
        XQ_CHECK_PTR(deco);
        if (deco) {
            XQ_CHECK(XImage_width((const XImage*)deco) > 0);
            XQ_CHECK(XImage_width((const XImage*)deco)
                     <= XComboBox_iconSize(cb));
        }
    }

    /* ⑦ 清 NULL ⇒ 读 NULL、itemIcon 空、装饰清除、宽度回落、文本不变。 */
    XComboBox_setItemData_4(cb, 0, XItemDataRole_DecorationRole, NULL);
    XQ_CHECK(XComboBox_itemData_3(cb, 0,
                                  XItemDataRole_DecorationRole) == NULL);
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), "");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "Q");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_UserRole), "u0");
    if (view)
        XQ_CHECK(XAbstractItemView_itemDecoration(
                     (XAbstractItemView*)view, 0, 0) == NULL);
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)cb).width, wNoIcon);

    /* ⑧ 越界索引 fail-closed（不崩、不落盘）。 */
    XComboBox_setItemData_4(cb, 9, XItemDataRole_DecorationRole, iconPath);
    XQ_CHECK(XComboBox_itemData_3(cb, 9,
                                  XItemDataRole_DecorationRole) == NULL);

    /* ⑨ 插入形参的图标同一条通道（Qt addItem(icon,text,userData)）。 */
    XComboBox_addItem_3(cb, iconPath, "S", "sdata");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 2, XItemDataRole_DecorationRole),
              iconPath);
    XQ_EQ_STR(XComboBox_itemData_4(cb, 2, XItemDataRole_UserRole), "sdata");

    /* ============ 像素面（空文本项）：图标真进绘制链 ==================== */
    /* 空文本 ⇒ 图标带里没有字形可冒充「图标画了」；两帧（无图标/有图标）
     * 只允许在图标带 [2, 2+iconSize+4) 内出现差异 —— 同时锁「图标留在
     * 自己的带里、不压按钮区/边框」。 */
    XComboBox_addItem_2(px, "");
    XComboBox_setIconSize(px, 16);
    XWidget_setGeometry((XWidget*)px, 0, 0, 120, 26);
    noIconShot = XWidget_grab((XWidget*)px);
    XComboBox_setItemData_4(px, 0, XItemDataRole_DecorationRole, iconPath);
    XQ_EQ_STR(XComboBox_itemData_4(px, 0, XItemDataRole_DecorationRole),
              iconPath);
    iconShot = XWidget_grab((XWidget*)px);
    if (noIconShot && iconShot) {
        /* 抓图可能是 dpr 放大的物理像素（XWidget_grab 挂 dpr 标签、逻辑
         * 尺寸=像素/dpr）：按图像自带的 dpr 把逻辑图标带
         * [2, 2+iconSize+4) 换到图像坐标，避免 dpr≠1 时把图标右半边
         * 误判成「带外差异」。 */
        int band = XComboBox_iconSize(px) + 4;
        float dpr = (float)XImage_devicePixelRatio(iconShot);
        int bandX0;
        int bandX1;
        int bandDiff;
        int outside;
        if (!(dpr > 0.0f)) dpr = 1.0f;
        bandX0 = (int)(2.0f * dpr + 0.5f);
        bandX1 = (int)((2.0f + (float)band) * dpr + 0.5f);
        bandDiff = xcdr_regionDiff(noIconShot, iconShot, bandX0, 0, bandX1,
                                   XImage_height(iconShot));
        outside = xcdr_regionDiff(noIconShot, iconShot, bandX1, 0,
                                  XImage_width(iconShot),
                                  XImage_height(iconShot));
        if (decodable)
            XQ_CHECK_MSG(bandDiff > 0,
                         "DecorationRole 路径应真画出图标（图标带差异 %d）",
                         bandDiff);
        else
            XQ_CHECK_MSG(bandDiff == 0,
                         "不可解码路径不应产生图标带差异（%d）", bandDiff);
        XQ_EQ_I64(outside, 0);
    } else {
        xq_fail_at(__FILE__, __LINE__, "空文本项 grab 未产出图像");
    }
    if (noIconShot) XClassDelete((XClass*)noIconShot);
    if (iconShot) XClassDelete((XClass*)iconShot);

    XClassDelete((XClass*)cb);
    XClassDelete((XClass*)px);
    remove(iconPath);
#if XPIXMAPCACHE_ON
    /* 同 ⑧：图标解码为每个资源向全局像素图缓存插 1 条（纯性能缓存，
     * 非所有权泄漏），收尾清缓存把条目还给基线。 */
    XPixmapCache_clear();
#endif
}

/* ==================== ⑧c 角色单源：模型角色表（2026-11-26 收口） ====== */
/* Qt 6.8 依据：
 *  - itemData ⇒ `model->data(model->index(index, modelColumn, d->root),
 *    role)`（qcombobox.cpp:2273-2280）；setItemData ⇒ 同一索引上的
 *    `model->setData(..., role)`（qcombobox.cpp:2459-2467）——Qt 里条目
 *    角色值只有模型一份事实源；
 *  - setItemIcon 写的也正是**同一个** DecorationRole 格
 *    （`model->setData(item, icon, Qt::DecorationRole)`，:2446-2453），
 *    而 itemIcon 就是 `model->data(mi, DecorationRole)`（:1772-1780）；
 *  - currentTextChanged 由文本是否真变决定（updateCurrentText 等值早退，
 *    qcombobox.cpp:2920-2927），写角色不得伪装成文本变化。
 * 本用例锁「组合框的平行数组不是第二事实源」（旧实现 UserRole 只落
 * m_itemData、DecorationRole 只落 m_itemIcons，模型角色表恒空 ⇒ 红）：
 *  ① 内部模型：setItemData(UserRole/DecorationRole) 同时写模型角色表，
 *     且读侧**模型优先**（绕过组合框直改模型角色 ⇒ itemData 立刻回新值）；
 *  ② 外部模型直接供 DecorationRole ⇒ itemData 回该值、itemIcon 同步、
 *     弹层装饰非空（真进绘制链）、不串条目文本；
 *  ③ 外部模型直接供 UserRole ⇒ 单参 itemData/currentData/findData 读得到；
 *  ④ 经组合框写外部模型 ⇒ 落在模型那一格；清 NULL ⇒ 模型角色条目擦除；
 *  ⑤ 写 UserRole（模型侧以「未指明角色」掩码 0 广播）不伪装成文本变化。 */

/** @brief 直接给模型某格写一个角色值（模拟「外部模型供数据」，不经组合框）。 */
static bool xcdr_setModelRole(XAbstractItemModel* m, int row, int col,
                              int role, const char* utf8)
{
    XMap* map;
    XString* val;
    const XString* borrow;
    bool ok;
    if (!m) return false;
    map = XMap_create(sizeof(int), sizeof(const XString*),
                      (XCompare)Xint_compare);
    val = utf8 ? XString_create_utf8(utf8) : NULL;
    if (!map || (utf8 && !val)) {
        if (map) XClassDelete((XClass*)map);
        if (val) XClassDelete((XClass*)val);
        return false;
    }
    borrow = val;
    ok = XMap_insert_base((XMapBase*)map, &role, &borrow) &&
         XAbstractItemModel_setItemData(m, row, col, map);
    XClassDelete((XClass*)map);
    if (val) XClassDelete((XClass*)val);
    return ok;
}

XQ_TEST(XComboBox, itemDataRoleSingleSourceWithModel)
{
    XComboBox* cb;
    XComboBox* ext;
    XAbstractItemModel* m;
    XAbstractItemModel* own = NULL;
    XImage image;
    XIcon probe;
    bool decodable = false;
    const char* iconPath = "/tmp/xcombo_align_role_single_source.png";

    cb = XComboBox_create(NULL, 0);
    ext = XComboBox_create(NULL, 0);
    XQ_REQUIRE(cb != NULL);
    XQ_REQUIRE(ext != NULL);

    /* 造一个可解码的纯色 PNG（色值与本文件其它像素夹具不撞）。 */
    XImage_init_ex(&image, 8, 8, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFF1199AAu);
    XImage_save_2(&image, iconPath, "png", 100);
    XClassDeinit((XClass*)&image);
    XIcon_init_file_2(&probe, iconPath);
    decodable = !XIcon_isNull(&probe);
    XClassDeinit((XClass*)&probe);

    /* ---- ① 内部模型：两条写入口都落模型角色表；读侧模型优先 ---- */
    XComboBox_addItems_2(cb, (const char* const[]){ "A", "B", NULL });
    XComboBox_setItemData_4(cb, 0, XItemDataRole_UserRole, "u0");
    XComboBox_setItemData_4(cb, 0, XItemDataRole_DecorationRole, iconPath);
    own = XComboBox_model(cb); /* 内部懒建模型（写角色即建）。 */
    XQ_CHECK_PTR(own);
    if (own) {
        XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                      own, 0, 0, XItemDataRole_UserRole)), "u0");
        XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                      own, 0, 0, XItemDataRole_DecorationRole)), iconPath);
        /* 读侧模型优先：绕过组合框直改模型角色（本地副本仍是 "u0"）
           ⇒ itemData 立刻回模型的新值（Qt 里本来就只有这一份）。 */
        XQ_CHECK(xcdr_setModelRole(own, 0, 0, XItemDataRole_UserRole, "mu0"));
        XQ_EQ_STR(XComboBox_itemData_2(cb, 0), "mu0");
        XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_UserRole), "mu0");
    }
    /* 本地图标缓存与模型同值（同一格，不是两副面孔）。 */
    XQ_EQ_STR(XComboBox_itemIcon_2(cb, 0), iconPath);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "A");

    /* ---- ② 外部模型直接供 DecorationRole：读回 + 图标缓存 + 装饰 ---- */
    m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "mA");
    XAbstractItemModel_setData_2(m, 1, 0, "mB");
    XQ_CHECK(xcdr_setModelRole(m, 1, 0, XItemDataRole_DecorationRole,
                               iconPath));
    XQ_CHECK(xcdr_setModelRole(m, 0, 0, XItemDataRole_UserRole, "mu"));
    XComboBox_setModel(ext, m);
    XQ_REQUIRE(XComboBox_count(ext) == 2);
    cb_resetProbes();
    cb_attachProbes(ext); /* setModel 的当前项变化已发完，此后计数从 0 起。 */

    XQ_EQ_STR(XComboBox_itemData_4(ext, 1, XItemDataRole_DecorationRole),
              iconPath);
    XQ_EQ_STR(XComboBox_itemIcon_2(ext, 1), iconPath);
    /* 装饰不当文本：条目文本仍是模型的 DisplayRole。 */
    XQ_EQ_STR(XComboBox_itemText_2(ext, 1), "mB");
    XQ_EQ_STR(XComboBox_itemIcon_2(ext, 0), ""); /* 无装饰的角色行无图标。 */

    /* ---- ③ 外部模型直接供 UserRole：全部单参读入口同源 ---- */
    XQ_EQ_STR(XComboBox_itemData_2(ext, 0), "mu");
    XQ_EQ_STR(XString_toUtf8(XComboBox_currentData(ext)), "mu");
    XQ_EQ_I64(XComboBox_findData_3(ext, "mu", XComboBoxMatchExactly |
                                               XComboBoxMatchCaseSensitive),
              0);

    /* ---- ④ 经组合框写外部模型 ⇒ 落模型那格；NULL 擦除 ---- */
    XComboBox_setItemData_4(ext, 1, XItemDataRole_UserRole, "u1");
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                  m, 1, 0, XItemDataRole_UserRole)), "u1");
    XQ_EQ_STR(XComboBox_itemData_2(ext, 1), "u1");
    XComboBox_setItemData_4(ext, 0, XItemDataRole_DecorationRole, iconPath);
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                  m, 0, 0, XItemDataRole_DecorationRole)), iconPath);
    XQ_EQ_STR(XComboBox_itemIcon_2(ext, 0), iconPath);
    XComboBox_setItemData_4(ext, 0, XItemDataRole_DecorationRole, NULL);
    XQ_CHECK(XAbstractItemModel_dataRole(m, 0, 0,
                                         XItemDataRole_DecorationRole) == NULL);
    XQ_CHECK(XComboBox_itemData_3(ext, 0,
                                  XItemDataRole_DecorationRole) == NULL);
    XQ_EQ_STR(XComboBox_itemIcon_2(ext, 0), "");

    /* ---- ⑤ 写角色不伪装成文本变化（掩码 0 广播按文本真变判定） ----
       写**当前行**（行 0）的 UserRole：模型侧掩码 0，若按文本角色处理就会
       蹦一条内容没变的 currentTextChanged（Qt 只在文本真变时才发）。 */
    XQ_EQ_I64(cb_textChanged, 0);
    XComboBox_setItemData_4(ext, 0, XItemDataRole_UserRole, "u2");
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(
                  m, 0, 0, XItemDataRole_UserRole)), "u2");
    XQ_EQ_STR(XComboBox_itemData_2(ext, 0), "u2");
    XQ_EQ_I64(cb_textChanged, 0);
    XQ_EQ_I64(cb_indexChanged, 0);

    /* ---- ④b Display/Edit 传 NULL ⇒ 擦除该角色（条目文本变空） ----
       Qt：setItemData 直通 model->setData；QStandardItemModel 对无效
       QVariant 走 QStandardItem::setData 的 values.erase(it)，随后
       data() 无效 ⇒ itemText 为空串（qstandarditemmodel.cpp:889-912/
       3024-3033）。旧实现 NULL 直接 return（no-op），与 Qt 相反。 */
    XComboBox_setItemData_4(ext, 1, XItemDataRole_DisplayRole, NULL);
    XQ_EQ_STR(XComboBox_itemText_2(ext, 1), "");

    /* ---- ② 的绘制链：镜像来的图标真进弹层装饰（可解码环境） ---- */
    if (decodable) {
        XListView* view = XComboBox_view(ext);
        XQ_CHECK_PTR(view);
        if (view)
            XQ_CHECK_PTR(XAbstractItemView_itemDecoration(
                (XAbstractItemView*)view, 1, 0));
    }

    XClassDelete((XClass*)cb);
    XClassDelete((XClass*)ext); /* 借用模型：先删组合框（含弹层视图） */
    XClassDelete((XClass*)m);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    remove(iconPath);
#if XPIXMAPCACHE_ON
    XPixmapCache_clear(); /* 图标解码的纯性能缓存条目，收尾还基线。 */
#endif
}

/* ==================== ⑨ completer 转发行编辑（P0-54） ================ */
/* Qt 6.8 依据：setCompleter 转发 d->lineEdit->setCompleter(c)、非可编辑
 * 直接忽略、连接 completerActivated、末尾 c->setWidget(this)
 * （qcombobox.cpp:1950-1963）；completer() 读 d->lineEdit->completer()
 * （:1973-1977）；completerActivated 置当前项并发 activated（:1246-1273）。
 * 补全器经 XObject_emitSignal 驱动 activated 信号，验证联动接线（与
 * QCompleter 弹层点击路径同一信号源）。 */
XQ_TEST(XComboBox, completerForwardedToLineEdit)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XCompleter* comp;
    XCompleter* comp2;
    XLineEdit* edit;
    XString* payload;
    XVarList* args;

    XQ_REQUIRE(cb != NULL);
    /* 本用例的 combo 必须各自挂接探针（连接表挂在**发送者**一侧，② 的
     * combo 析构后旧连接即消亡；只 reset 不挂接 ⇒ cb_lastIndex 恒为
     * 哨兵 -2 的假失败——与 cb_attachProbes 头注释点名的 ② 同款坑）。 */
    cb_attachProbes(cb);
    XComboBox_addItems_2(cb, (const char* const[]){ "alpha", "beta",
                                                    "gamma", NULL });
#if XTABLEWIDGET_ON
    /* 非可编辑：Qt 直接忽略（lineEdit 缺席），不建行编辑、不存指针。 */
    comp = XCompleter_create(NULL);
    XQ_REQUIRE(comp != NULL);
    XComboBox_setCompleter(cb, comp);
    XQ_CHECK(XComboBox_completer(cb) == NULL);
    XQ_CHECK(XComboBox_lineEdit(cb) == NULL);

    /* 转可编辑后再装：转发到内嵌行编辑（单一事实源）。 */
    XComboBox_setEditable(cb, true);
    edit = XComboBox_lineEdit(cb);
    XQ_CHECK_PTR(edit);
    XComboBox_setCompleter(cb, comp);
    XQ_CHECK(XComboBox_completer(cb) == comp);
    XQ_CHECK(XLineEdit_completer(edit) == comp);
    /* Qt 末尾 c->setWidget(this)：补全器锚到组合框。 */
    XQ_CHECK(XCompleter_widget(comp) == (XWidget*)cb);
    /* Qt 6.8 setCompleter 不给外部补全器装模型（qcombobox.cpp:1950-1963）
       ——只有 setEditable 创建的默认补全器才以 d->model 构造（:1867）。
       旧实现无条件 setModel 会把用户自备的词条模型悄悄换掉。 */
    XQ_CHECK(XCompleter_model(comp) == NULL);

    /* ---- activated 联动：置当前项 + 发射 activated 对 ---- */
    cb_resetProbes();
    payload = XString_create_utf8("gamma");
    XQ_REQUIRE(payload != NULL);
    args = XVarList_Create(XVar(XString*, payload));
    if (args) {
        XObject_emitSignal((XObject*)comp,
                           (size_t)XCompleter_activated_signal(comp, NULL),
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    XQ_EQ_I64(XComboBox_currentIndex(cb), 2);
    XQ_EQ_I64(cb_lastIndex, 2);
    /* XLineEdit 回填（Qt completerActivated 的 setCurrentIndex 同路径）。 */
    XQ_EQ_STR(XLineEdit_text(edit), "gamma");
    XClassDelete((XClass*)payload);

    /* ---- 换装补全器：旧联动断开（不叠加），新补全器接管 ---- */
    comp2 = XCompleter_create(NULL);
    XQ_REQUIRE(comp2 != NULL);
    XQ_CHECK(XCompleter_widget(comp) == (XWidget*)cb);
    XComboBox_setCompleter(cb, comp2);
    XQ_CHECK(XComboBox_completer(cb) == comp2);
    XQ_CHECK(XLineEdit_completer(edit) == comp2);
    /* 旧补全器已清关联位（借用卫生），其 activated 不再影响组合框。 */
    XQ_CHECK(XCompleter_widget(comp) == NULL);
    cb_resetProbes();
    payload = XString_create_utf8("alpha");
    if (payload) {
        args = XVarList_Create(XVar(XString*, payload));
        if (args) {
            XObject_emitSignal(
                (XObject*)comp,
                (size_t)XCompleter_activated_signal(comp, NULL),
                args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
        XClassDelete((XClass*)payload);
    }
    XQ_EQ_I64(XComboBox_currentIndex(cb), 2); /* 仍为 gamma，未被旧补全器改。 */

    /* 新补全器生效一次（恰一次：接线不重复叠加）。 */
    payload = XString_create_utf8("beta");
    if (payload) {
        args = XVarList_Create(XVar(XString*, payload));
        if (args) {
            XObject_emitSignal(
                (XObject*)comp2,
                (size_t)XCompleter_activated_signal(comp2, NULL),
                args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
        XClassDelete((XClass*)payload);
    }
    XQ_EQ_I64(XComboBox_currentIndex(cb), 1);

    /* ---- 解除：completer()/行编辑双空；completerMode 开关保留 ---- */
    XComboBox_setCompleter(cb, NULL);
    XQ_CHECK(XComboBox_completer(cb) == NULL);
    XQ_CHECK(XLineEdit_completer(edit) == NULL);
    XQ_CHECK(XCompleter_widget(comp2) == NULL);

    XClassDelete((XClass*)comp);
    XClassDelete((XClass*)comp2);
#endif /* XTABLEWIDGET_ON */
    XClassDelete((XClass*)cb);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑨a currentTextChanged 去重 + 编辑态转发 ========= */
/* Qt 6.8 qcombobox.cpp:1850-1851 把 lineEdit.textChanged 接到
 * currentTextChanged；:1421-1428 / :2920-2927 的 updateCurrentText 在文本
 * 未真变时早退。旧 X 实现编辑态零发、只读态切同文本项也发。 */
XQ_TEST(XComboBox, currentTextChangedForwardingAndDedup)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XLineEdit* edit;
    XQ_REQUIRE(cb != NULL);
    XComboBox_setDuplicatesEnabled(cb, true);
    XComboBox_addItems_2(cb, (const char* const[]){ "same", "same",
                                                    "other", NULL });
    cb_attachProbes(cb);
    XQ_EQ_I64(cb_textChanged, 1); /* 首项落地。 */

    /* 同文本两项互切：currentIndexChanged 发、currentTextChanged 不发。 */
    cb_resetProbes();
    XComboBox_setCurrentIndex(cb, 1);
    XQ_EQ_I64(cb_indexChanged, 1);
    XQ_EQ_I64(cb_textChanged, 0);
    /* 文本真变才发。 */
    XComboBox_setCurrentIndex(cb, 2);
    XQ_EQ_I64(cb_textChanged, 1);

    /* 可编辑态：行编辑文本变化直连 currentTextChanged。 */
    XComboBox_setEditable(cb, true);
    edit = XComboBox_lineEdit(cb);
    XQ_REQUIRE(edit != NULL);
    cb_resetProbes();
    XLineEdit_setText(edit, "typed");
    XQ_EQ_I64(cb_editTextChanged, 1);
    XQ_EQ_I64(cb_textChanged, 1);
    /* 同值再置：行编辑无 textChanged -> 两路都零发。 */
    cb_resetProbes();
    XLineEdit_setText(edit, "typed");
    XQ_EQ_I64(cb_textChanged, 0);

    XClassDelete((XClass*)cb);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑨b 补全器采纳：索引映射 + caseSensitivity ======== */
/* Qt 6.8 qcombobox.cpp:207-229 completerActivated：补全器源模型就是组合框
 * 模型时按 proxy->mapToSource 取源行，否则 findText(match, matchFlags())；
 * matchFlags() 随补全器 caseSensitivity（可编辑默认 CaseInsensitive）。
 * 旧 X 实现只按文本且恒不敏感，既不认完成列表行，也会把大小写不同的串
 * 错认成命中。 */
XQ_TEST(XComboBox, completerIndexMappingAndCaseSensitivity)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XCompleter* comp;
    XVarList* args;
    XString* payload;
    int completionRow = 0; /* XVar 取地址，须为左值而非字面量 0。 */

    XQ_REQUIRE(cb != NULL);
    XComboBox_addItems_2(cb, (const char* const[]){ "alpha", "beta",
                                                    "gamma", NULL });
    XComboBox_setEditable(cb, true);
    comp = XCompleter_create(NULL);
    XQ_REQUIRE(comp != NULL);
    /* 显式挂同一模型：完成列表行 0 (=源行 2 "gamma") 与组合框行不同。 */
    XCompleter_setModel(comp, XComboBox_model(cb));
    XComboBox_setCompleter(cb, comp);
    XCompleter_setCaseSensitivity(comp, XChar_CaseSensitive);
    XCompleter_setCompletionPrefix_2(comp, "g");
    XQ_EQ_I64(XCompleter_completionCount(comp), 1);
    XQ_EQ_I64(XCompleter_currentIndex(comp), 2);

    /* activatedIndex(完成列表行 0) + activated("gamma") ⇒ 源行 2。 */
    args = XVarList_Create(XVar(int, completionRow));
    if (args) {
        XObject_emitSignal((XObject*)comp,
                           (size_t)XCompleter_activatedIndex_signal(comp, 0, 0),
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    payload = XString_create_utf8("gamma");
    if (payload) {
        args = XVarList_Create(XVar(XString*, payload));
        if (args) {
            XObject_emitSignal((XObject*)comp,
                               (size_t)XCompleter_activated_signal(comp, NULL),
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
        XClassDelete((XClass*)payload);
    }
    XQ_EQ_I64(XComboBox_currentIndex(cb), 2);

    /* 仅有文本载荷、大小写不匹配敏感补全器 ⇒ 不得命中（旧恒不敏感
       会把 "GAMMA" 错配到 "gamma"）。 */
    XComboBox_setCurrentIndex(cb, 0);
    payload = XString_create_utf8("GAMMA");
    if (payload) {
        args = XVarList_Create(XVar(XString*, payload));
        if (args) {
            XObject_emitSignal((XObject*)comp,
                               (size_t)XCompleter_activated_signal(comp, NULL),
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
        XClassDelete((XClass*)payload);
    }
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);

    XClassDelete((XClass*)comp);
    XClassDelete((XClass*)cb);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑩ 条目委托：默认委托 + 转发弹层视图（P3-57） ==== */
/* Qt 6.8 依据：
 *  - QComboBox 构造期由 QComboBoxPrivateContainer/updateDelegate 装默认
 *    QComboBoxDelegate（qcombobox.cpp:1764-1768），故 itemDelegate() 经
 *    `view()->itemDelegate()`（:1986-1990）**恒非 NULL**；
 *  - setItemDelegate 转发 view()->setItemDelegate(delegate)（:2000-2019），
 *    且 **0 委托被拒**：qcombobox.cpp:2006-2013
 *    `if (Q_UNLIKELY(!delegate)) { qWarning("QComboBox::setItemDelegate:
 *    cannot set a 0 delegate"); return; }` —— 保留原委托，不是「卸回
 *    默认」；
 *  - 本库视图的默认委托由 XAbstractItemView_resolveDelegate 懒创建并归
 *    视图所有（m_defaultDelegate，VXAbstractItemView_deinit 释放）；弹层
 *    视图归组合框所有 ⇒ 默认委托随组合框析构释放。 */
XQ_TEST(XComboBox, itemDelegateDefaultAndForwardedToView)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XItemDelegate* delegate;
    XItemDelegate* defaultDelegate;
    XListView* view;
    void* firstRead;

    XQ_REQUIRE(cb != NULL);

    /* 首次读取（视图尚未创建）⇒ 懒建视图 + 默认委托并返回，
     * 且多次读取稳定同一对象。 */
    firstRead = XComboBox_itemDelegate(cb);
    XQ_CHECK_PTR(firstRead);
    XQ_CHECK(XComboBox_itemDelegate(cb) == firstRead);
    defaultDelegate = (XItemDelegate*)firstRead;
    view = XComboBox_view(cb);
    XQ_CHECK_PTR(view);

    /* 未装自定义委托时 NULL 被拒 ⇒ 可观察结果仍是默认委托
     * （与 Qt 的 qWarning + return 同结果；本库以 XPrintf 留痕）。 */
    XComboBox_setItemDelegate(cb, NULL);
    XQ_CHECK(XComboBox_itemDelegate(cb) == (void*)defaultDelegate);
    /* 视图级**显式**委托指针仍空（itemDelegate() 读到的是回落出来的
     * 默认委托，不是被 NULL 清过又回填的值）。 */
    XQ_CHECK(XAbstractItemView_itemDelegate((XAbstractItemView*)view) == NULL);

    /* 换装自定义委托：组合框与视图读同一指针（转发，非本地存储）。 */
    delegate = XItemDelegate_create();
    XQ_REQUIRE(delegate != NULL);
    XComboBox_setItemDelegate(cb, delegate);
    XQ_CHECK(XComboBox_itemDelegate(cb) == (void*)delegate);
    XQ_CHECK(XAbstractItemView_itemDelegate((XAbstractItemView*)view)
             == (void*)delegate);

    /* [2026-11-26 收口] NULL **拒绝**：装过自定义委托后再传 NULL 必须
     * 保留该委托（Qt qcombobox.cpp:2006-2013 只告警返回）——旧实现
     * 「卸下显式委托、回落默认委托」会红。 */
    XComboBox_setItemDelegate(cb, NULL);
    XQ_CHECK(XComboBox_itemDelegate(cb) == (void*)delegate);
    XQ_CHECK(XComboBox_itemDelegate(cb) != (void*)defaultDelegate);
    XQ_CHECK(XAbstractItemView_itemDelegate((XAbstractItemView*)view)
             == (void*)delegate);

    /* 两级语义**不同**（Qt）：视图级 setItemDelegate(NULL) 是「接受并回落
     * 默认」——qabstractitemview.cpp:856-874 无 NULL 早退
     * （`d->itemDelegate = delegate;` 可为 NULL），getter 再回落默认委托。
     * 与上面组合框级的「拒绝」互不冲突（各锁各的层级）。 */
    XAbstractItemView_setItemDelegate((XAbstractItemView*)view, NULL);
    XQ_CHECK(XComboBox_itemDelegate(cb) == (void*)defaultDelegate);
    XQ_CHECK(XComboBox_itemDelegate(cb) != (void*)delegate);

    XClassDelete((XClass*)delegate);
    XClassDelete((XClass*)cb);
}

/* ==================== ⑪ setFrame 绘制消费（B10 combof） ==================== */
/* Qt 6.8 依据（本机 Qt-src/6.8.3 原文 + 本机 Qt 6.8.0 offscreen 探针）：
 *  - qcombobox.cpp:1240 `option->frame = d->frame`：
 *    QComboBox::initStyleOption 把 frame 位下发样式选项；
 *  - qcombobox.cpp:3522-3540 setFrame 只 `update()+updateGeometry()`，
 *    **不清 sizeHint 缓存**——探针 probe3「同一 combo setFrame(false) 前后
 *    sizeHint 恒 72x26」证实，故 X 侧 setFrame 只 update 亦属对齐；
 *  - qfusionstyle.cpp:2572 缓存键含 `-frameless`、:2597 `if (comboBox->frame)`
 *    只在 **editable** 分支画 PE_FrameLineEdit；探针 probe4：非可编辑两态
 *    外框像素完全相同（frame 不改变无编辑框组合框的边框），可编辑两态
 *    上/下/左/右 4 边像素不同（frame=true 有 1px 边框，false 无）。
 *
 * 本用例在 X 侧断言**消费链**（owned XComboBox.c，矩阵 :5993 描述滞后）：
 *  ① VXComboBox_paintEvent 走 XStyle_drawComplexControl_base 时下发的
 *     XStyleOption.m_spinFrame 必须随 setFrame 两态翻转（:568 拉取证据）；
 *  ② 无样式回退路径的 frame 分支（:595）真影响最终像素（frame=false
 *     不画四边边框、下拉钮保留）——由 m_spinFrame 选项断言间接锁住同一
 *     数据源，像素终态由非 owned 的 XCommonStyle 承担（见 openNotes）；
 *  ③ frame 参与 CT_ComboBox 尺寸（:1676/:1735-1736）：同样内容、同样
 *     策略下 frame=false 的 sizeHint 严格小于 frame=true。 */
#if XSTYLE_ON
XCLASS_DEFINE_BEGING(XComboFrameCaptureStyle)
XCLASS_DEFINE_EXTEND_END(XComboFrameCaptureStyle, XStyle)

typedef struct XComboFrameCaptureStyle
{
    XStyle m_base;              /**< 基类；必须第一个。 */
    int m_callCount;            /**< CC_ComboBox 分派次数。 */
    int m_spinFrame;            /**< 截获的 m_spinFrame（0/1）。 */
    int m_editable;             /**< 截获的 m_comboEditable（0/1；B11）。 */
    int m_type;                 /**< 截获的 m_type（XStyleCC_ComboBox）。 */
    const XWidget* m_widget;    /**< 分派携带的控件指针。 */
} XComboFrameCaptureStyle;

static void xcf_captureDrawComplex(XStyle* self, int cc,
                                   const XStyleOption* option,
                                   XPainter* painter, const XWidget* widget)
{
    XComboFrameCaptureStyle* capture = (XComboFrameCaptureStyle*)self;
    (void)painter;
    if (!capture || !option || cc != XStyleCC_ComboBox) return;
    ++capture->m_callCount;
    capture->m_spinFrame = option->m_spinFrame ? 1 : 0;
    capture->m_editable = option->m_comboEditable ? 1 : 0;
    capture->m_type = option->m_type;
    capture->m_widget = widget;
}

static XVtable* XComboFrameCaptureStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XComboFrameCaptureStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawComplexControl,
                             xcf_captureDrawComplex);
    return XVTABLE_DEFAULT;
}

static XComboFrameCaptureStyle* xcf_createCaptureStyle(void)
{
    XComboFrameCaptureStyle* style = (XComboFrameCaptureStyle*)
        XMemory_malloc(sizeof(XComboFrameCaptureStyle),
                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XMemset(style, 0, sizeof(*style));
    XStyle_init(&style->m_base);
    XClassSetVtable(style, XComboFrameCaptureStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}

/** @brief grab 触发一次真实 paintEvent 子树派发（捕获样式取绘制选项）。 */
static XImage* xcf_grabCombo(XComboBox* cb)
{
    XWidget_setGeometry((XWidget*)cb, 0, 0, 120, 26);
    return XWidget_grab((XWidget*)cb);
}

XQ_TEST(XComboBox, frameConsumedByPaintAndSize)
{
    XWidget* host = XWidget_create(NULL, 0);
    XComboBox* cb;
    XComboFrameCaptureStyle* style;
    XImage* shot;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 320, 160);
    cb = XComboBox_create(host, 0);
    if (!cb) {
        xq_fail_at(__FILE__, __LINE__, "XComboBox_create 返回 NULL");
        XClassDelete((XClass*)host);
        return;
    }
    XComboBox_addItem_2(cb, "Alpha");
    XComboBox_addItem_2(cb, "Beta");

    style = xcf_createCaptureStyle();
    if (!style) {
        xq_fail_at(__FILE__, __LINE__, "探针样式分配失败");
        XClassDelete((XClass*)host);
        return;
    }
    XWidget_setStyle((XWidget*)cb, (XStyle*)style);

    /* ---- ① frame=true 两态往返 + 绘制选项 m_spinFrame 真被填充 ---- */
    XQ_CHECK(XComboBox_hasFrame(cb));
    style->m_callCount = 0;
    shot = xcf_grabCombo(cb);
    if (shot) {
        XQ_CHECK(style->m_callCount > 0);
        XQ_CHECK(style->m_widget == (const XWidget*)cb);
        XQ_EQ_I64(style->m_type, XStyleCC_ComboBox);
        XQ_EQ_I64(style->m_spinFrame, 1);
        XClassDelete((XClass*)shot);
    } else {
        xq_fail_at(__FILE__, __LINE__, "frame=true grab 未产出图像");
    }

    /* ---- ② setFrame(false)：状态翻转 + 绘制选项 m_spinFrame=0 ---- */
    XComboBox_setFrame(cb, false);
    XQ_CHECK(!XComboBox_hasFrame(cb));
    XComboBox_setFrame(cb, false);  /* 同值早退不重复。 */
    XQ_CHECK(!XComboBox_hasFrame(cb));
    style->m_callCount = 0;
    shot = xcf_grabCombo(cb);
    if (shot) {
        XQ_CHECK(style->m_callCount > 0);
        XQ_EQ_I64(style->m_spinFrame, 0);
        XClassDelete((XClass*)shot);
    } else {
        xq_fail_at(__FILE__, __LINE__, "frame=false grab 未产出图像");
    }

    /* ---- ③ 回到 true：选项重新读到 1（往返不回归） ---- */
    XComboBox_setFrame(cb, true);
    XQ_CHECK(XComboBox_hasFrame(cb));
    style->m_callCount = 0;
    shot = xcf_grabCombo(cb);
    if (shot) {
        XQ_CHECK(style->m_callCount > 0);
        XQ_EQ_I64(style->m_spinFrame, 1);
        XClassDelete((XClass*)shot);
    } else {
        xq_fail_at(__FILE__, __LINE__, "frame=true(往返) grab 未产出图像");
    }

    XWidget_setStyle((XWidget*)cb, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)host);
}
#endif /* XSTYLE_ON */

/* ---- ③ frame 参与 CT_ComboBox 尺寸（两枚全新控件对比，绕开 setFrame
 *      不清 sizeHint 缓存的 Qt 语义；qcombobox.cpp:347-390 / :1240） ---- */
XQ_TEST(XComboBox, frameAffectsSizeFromContents)
{
    XComboBox* on;
    XComboBox* off;
    XSize hOn;
    XSize hOff;

    on = XComboBox_create(NULL, 0);
    off = XComboBox_create(NULL, 0);
    XQ_REQUIRE(on != NULL);
    XQ_REQUIRE(off != NULL);
    XComboBox_setSizeAdjustPolicy(on,
        XComboBoxSizeAdjustPolicy_AdjustToContents);
    XComboBox_setSizeAdjustPolicy(off,
        XComboBoxSizeAdjustPolicy_AdjustToContents);
    /* setFrame 与 Qt 一致**不清 sizeHint 缓存**（probe3），故必须在
     * 触发重算的 addItem 之前置好 frame 位；否则缓存的仍是 true 值。 */
    XQ_CHECK(XComboBox_hasFrame(on));
    XComboBox_setFrame(off, false);
    XQ_CHECK(!XComboBox_hasFrame(off));
    XComboBox_addItem_2(on, "FFFFFF");
    XComboBox_addItem_2(off, "FFFFFF");

    hOn = XWidget_sizeHint_base((XWidget*)on);
    hOff = XWidget_sizeHint_base((XWidget*)off);
    XQ_CHECK(hOff.width < hOn.width);
    XQ_CHECK(hOff.height < hOn.height);

    XClassDelete((XClass*)on);
    XClassDelete((XClass*)off);
}

/* ==================== ⑫ editable×frame 四组合绘制矩阵（B11 styleedit） ========
 * Qt 6.8 依据（本机 /home/xinyue/Qt-src/6.8.3 原文 + Qt 6.8.0 offscreen 探针）：
 *  - QComboBox::initStyleOption：`option->editable = isEditable()`
 *    （qcombobox.cpp:1239）、`option->frame = d->frame`（:1240）；
 *    paintEvent 只发 drawComplexControl(CC_ComboBox) + drawControl
 *    (CE_ComboBoxLabel)（:3068-3081）。
 *  - **QCommonStyle::drawComplexControl 没有 CC_ComboBox case**
 *    （qcommonstyle.cpp:3269-3940 的 case 全表：Slider/ScrollBar/SpinBox/
 *    ToolButton/TitleBar/Dial/GroupBox/MdiControls → default 仅 qCWarning
 *    :3930-3933）：普通样式连面板/箭头都不画。本机 Qt 6.8.0 offscreen 探针
 *    （g++ + pkg-config Qt6Widgets 6.8.0，QCommonStyle 直接实例）：
 *    `QCommonStyle::drawComplexControl: Control 1 not handled` 警告 ×4，
 *    四组合中三组合边缘差为 0、ed=0 frame=0 左缘有 5 像素差
 *    （CE_ComboBoxLabel 文本残迹，非 CC_ComboBox 绘制）。⇒ Qt 唯一真实的
 *    CC_ComboBox 绘制分支在 Fusion，X 按其
 *    分支矩阵落闸（任务书预设「QCommonStyle 有 frame/editable 分支」
 *    被 Qt 原文驳回，不冒充一致——本文件注释即取证）。
 *  - Fusion 分支矩阵（qfusionstyle.cpp:2560-2647）：非可编辑分支整块
 *    PE_PanelButtonCommand **无条件**绘制（:2645）——探针：非可编辑 frame
 *    两态四边逐值相同（edges 140/140/28/27）；可编辑分支仅
 *    `if (comboBox->frame)`（:2597）画 PE_FrameLineEdit——探针：frame=1
 *    全边框（140/139/28/27）、frame=0 仅剩箭头块残差（18/18/0/27）。
 *
 * X 侧矩阵（xcs_drawComboBox 的 editable 感知闸，XCommonStyle.c）：
 *   ed=0 fr=1 → 有框；ed=0 fr=0 → 有框（恒画，对齐 :2645）；
 *   ed=1 fr=1 → 有框（闸放行）；ed=1 fr=0 → 无框（闸收），箭头块面板照画。
 *   editable 经扁平位域 m_comboEditable 下发（VXComboBox_paintEvent，
 *   与 m_spinFrame 并排；qcombobox.cpp:1239 口径）。 */
#if XSTYLE_ON && XPALETTE_ON

/** @brief 像素矩阵调色板（Active 组；Current 归一化到 Active）。
 *  Dark/Light 给极端值：框色 0xFF808080 / 0xFFFFFFFF 与黑底、Button 面
 *  （#336699）互相可判差。 */
static XPalette xcbf_matrixPalette(void)
{
    XPalette p = XPalette_create();
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Button,
                      XColor_create_rgb(0x33, 0x66, 0x99, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Dark,
                      XColor_create_rgb(0x80, 0x80, 0x80, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Light,
                      XColor_create_rgb(0xFF, 0xFF, 0xFF, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window,
                      XColor_create_rgb(0xEF, 0xEF, 0xEF, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Base,
                      XColor_create_rgb(0xFF, 0xFF, 0xFF, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Text,
                      XColor_create_rgb(0x00, 0x00, 0x00, 0xFF));
    return p;
}

/** @brief 渲染一次 CC_ComboBox（editable×frame 参数化）到 100x30 黑底图。
 *  几何与 xcs_drawComboBox 同口径：箭头块 = 右端 16px 整列 (84,0,16,30)；
 *  下箭头三角（xcs_drawArrow cx=92/cy=15/hw=hh=5）占 (87..97,10..20)
 *  ⇒ 箭头面采样 (86,4)（块内、三角外）。 */
static void xcbf_renderCombo(XCommonStyle* style, XPalette palette,
                             int editable, int frame, XImage* img)
{
    XStyleOption opt;
    XPainter painter;
    XImage_init_ex(img, 100, 30, XImageFormat_ARGB32);
    XImage_fill(img, 0xFF000000u);
    XStyleOption_init(&opt, XStyleCC_ComboBox);
    opt.m_rect = (XRect){0, 0, 100, 30};
    opt.m_state = XStyleState_Enabled;
    opt.m_spinFrame = frame ? true : false;
    opt.m_comboEditable = (uint8_t)(editable ? 1u : 0u);
    opt.m_text = "";
    opt.m_palette = palette;
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, img)) {
        XStyle_drawComplexControl_base((XStyle*)style, XStyleCC_ComboBox,
                                       &opt, &painter, NULL);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
}

/** @brief 全图逐像素差异数（尺寸不一致返回 -1）。 */
static int xcbf_diffCount(const XImage* a, const XImage* b)
{
    int x;
    int y;
    int n = 0;
    if (!a || !b || XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    for (y = 0; y < XImage_height(a); ++y)
        for (x = 0; x < XImage_width(a); ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
    return n;
}

/** @brief 四组合样式级像素矩阵（xcs_drawComboBox 的 editable 感知闸）。 */
XQ_TEST(XComboBox, editableFrameMatrix)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = xcbf_matrixPalette();
    XImage ed0f1;
    XImage ed0f0;
    XImage ed1f1;
    XImage ed1f0;
    int diff;
    int offRing;
    int x;
    int y;

    XQ_REQUIRE(style != NULL);

    /* ---- ed=0 fr=1：有外框（顶/左 Dark、底 Light）+ 箭头面 Button 色 +
     *      编辑区不铺面（既有常态像素，闸重建不得改它） ---- */
    xcbf_renderCombo(style, palette, 0, 1, &ed0f1);
    XQ_EQ_I64(XImage_pixel(&ed0f1, 20, 0), 0xFF808080u);  /* 顶边 Dark */
    XQ_EQ_I64(XImage_pixel(&ed0f1, 0, 15), 0xFF808080u);  /* 左边 Dark */
    XQ_EQ_I64(XImage_pixel(&ed0f1, 20, 29), 0xFFFFFFFFu); /* 底边 Light */
    XQ_EQ_I64(XImage_pixel(&ed0f1, 86, 4), 0xFF336699u);  /* 箭头面 Button */
    XQ_EQ_I64(XImage_pixel(&ed0f1, 20, 15), 0xFF000000u); /* 编辑区黑底 */

    /* ---- ed=0 fr=0：与 fr=1 **逐像素相同**（Fusion 非可编辑分支
     *      无条件面板 qfusionstyle.cpp:2645；Qt 探针方向：非可编辑
     *      两态外框像素相同——naive 加闸在这里会画不出框=偏离 Qt） ---- */
    xcbf_renderCombo(style, palette, 0, 0, &ed0f0);
    XQ_EQ_I64(xcbf_diffCount(&ed0f1, &ed0f0), 0);

    /* ---- ed=1 fr=1：有外框（闸放行）；且与 ed=0 fr=1 逐像素相同
     *      （editable 只分派闸、不改变框的画法） ---- */
    xcbf_renderCombo(style, palette, 1, 1, &ed1f1);
    XQ_EQ_I64(XImage_pixel(&ed1f1, 20, 0), 0xFF808080u);
    XQ_EQ_I64(xcbf_diffCount(&ed0f1, &ed1f1), 0);

    /* ---- ed=1 fr=0：无外框（Fusion :2597 闸收——B10 残差修复点）+
     *      箭头块面板照画（:2608-2614）+ 与 fr=1 的差异全在最外 1px 圈 ---- */
    xcbf_renderCombo(style, palette, 1, 0, &ed1f0);
    XQ_EQ_I64(XImage_pixel(&ed1f0, 20, 0), 0xFF000000u);  /* 顶边=黑底 */
    XQ_EQ_I64(XImage_pixel(&ed1f0, 0, 15), 0xFF000000u);  /* 左边=黑底 */
    XQ_EQ_I64(XImage_pixel(&ed1f0, 20, 29), 0xFF000000u); /* 底边=黑底 */
    XQ_EQ_I64(XImage_pixel(&ed1f0, 86, 4), 0xFF336699u);  /* 箭头面照画 */
    diff = xcbf_diffCount(&ed1f1, &ed1f0);
    XQ_CHECK_MSG(diff > 0, "可编辑 frame 两态应有像素差异（差异 %d）", diff);
    offRing = 0;
    for (y = 0; y < 30; ++y)
        for (x = 0; x < 100; ++x)
            if (XImage_pixel(&ed1f1, x, y) != XImage_pixel(&ed1f0, x, y) &&
                x != 0 && x != 99 && y != 0 && y != 29)
                ++offRing;
    XQ_CHECK_MSG(offRing == 0,
                 "可编辑 frame 差异应全在最外 1px 圈（圈外差异 %d）", offRing);

    XClassDeinit(&ed0f1);
    XClassDeinit(&ed0f0);
    XClassDeinit(&ed1f1);
    XClassDeinit(&ed1f0);
    XClassDelete((XClass*)style);
}
#endif /* XSTYLE_ON && XPALETTE_ON */

#if XSTYLE_ON
/** @brief editable 位真实下发 capture（qcombobox.cpp:1239 `option->editable
 *  = isEditable()` 的 X 侧承载：m_comboEditable 与 m_spinFrame 并排）。
 *  四态截获：初值 / setEditable(true) / setFrame(false) / setEditable(false)。 */
XQ_TEST(XComboBox, editableConsumedByPaint)
{
    XWidget* host = XWidget_create(NULL, 0);
    XComboBox* cb;
    XComboFrameCaptureStyle* style;
    XImage* shot;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 320, 160);
    cb = XComboBox_create(host, 0);
    if (!cb) {
        xq_fail_at(__FILE__, __LINE__, "XComboBox_create 返回 NULL");
        XClassDelete((XClass*)host);
        return;
    }
    XComboBox_addItem_2(cb, "Alpha");
    XComboBox_addItem_2(cb, "Beta");

    style = xcf_createCaptureStyle();
    if (!style) {
        xq_fail_at(__FILE__, __LINE__, "探针样式分配失败");
        XClassDelete((XClass*)host);
        return;
    }
    XWidget_setStyle((XWidget*)cb, (XStyle*)style);

    /* ---- ① 初值：不可编辑 + 有框 ---- */
    XQ_CHECK(!XComboBox_isEditable(cb));
    XQ_CHECK(XComboBox_hasFrame(cb));
    style->m_callCount = 0;
    shot = xcf_grabCombo(cb);
    if (shot) {
        XQ_CHECK(style->m_callCount > 0);
        XQ_EQ_I64(style->m_editable, 0);
        XQ_EQ_I64(style->m_spinFrame, 1);
        XClassDelete((XClass*)shot);
    } else {
        xq_fail_at(__FILE__, __LINE__, "ed0fr1 grab 未产出图像");
    }

    /* ---- ② setEditable(true)：editable=1 下发 ---- */
    XComboBox_setEditable(cb, true);
    XQ_CHECK(XComboBox_isEditable(cb));
    style->m_callCount = 0;
    shot = xcf_grabCombo(cb);
    if (shot) {
        XQ_CHECK(style->m_callCount > 0);
        XQ_EQ_I64(style->m_editable, 1);
        XQ_EQ_I64(style->m_spinFrame, 1);
        XClassDelete((XClass*)shot);
    } else {
        xq_fail_at(__FILE__, __LINE__, "ed1fr1 grab 未产出图像");
    }

    /* ---- ③ setFrame(false)（保持可编辑）：两维独立下发 ---- */
    XComboBox_setFrame(cb, false);
    XQ_CHECK(!XComboBox_hasFrame(cb));
    style->m_callCount = 0;
    shot = xcf_grabCombo(cb);
    if (shot) {
        XQ_CHECK(style->m_callCount > 0);
        XQ_EQ_I64(style->m_editable, 1);
        XQ_EQ_I64(style->m_spinFrame, 0);
        XClassDelete((XClass*)shot);
    } else {
        xq_fail_at(__FILE__, __LINE__, "ed1fr0 grab 未产出图像");
    }

    /* ---- ④ setEditable(false)（frame 仍关）：editable 归零、frame 位保持 ---- */
    XComboBox_setEditable(cb, false);
    XQ_CHECK(!XComboBox_isEditable(cb));
    style->m_callCount = 0;
    shot = xcf_grabCombo(cb);
    if (shot) {
        XQ_CHECK(style->m_callCount > 0);
        XQ_EQ_I64(style->m_editable, 0);
        XQ_EQ_I64(style->m_spinFrame, 0);
        XClassDelete((XClass*)shot);
    } else {
        xq_fail_at(__FILE__, __LINE__, "ed0fr0 grab 未产出图像");
    }

    XWidget_setStyle((XWidget*)cb, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)host);
}

/** @brief 端到端方向对拍（真 XCommonStyle + 真 XComboBox grab）：
 *  - 非可编辑 frame 两态 grab **逐像素相同**（对齐 Fusion :2645 / 探针）；
 *  - 可编辑 frame 两态 grab **有差异**、左缘中点不同（框有无）、
 *    箭头面相同（面板照画，两态同值）。
 *  120x26：箭头块 (104..119,0..25)，下箭头三角 cx=112/cy=13 占
 *  (107..117,8..18) ⇒ 箭头面采样 (106,4)；左缘中点 (0,13)。 */
XQ_TEST(XComboBox, editableFrameEndToEnd)
{
    XCommonStyle* style = XCommonStyle_create();
    XComboBox* ed0;
    XComboBox* ed1;
    XImage* s0f1 = NULL;
    XImage* s0f0 = NULL;
    XImage* s1f1 = NULL;
    XImage* s1f0 = NULL;

    XQ_REQUIRE(style != NULL);
    XQ_REQUIRE((ed0 = XComboBox_create(NULL, 0)) != NULL);
    XQ_REQUIRE((ed1 = XComboBox_create(NULL, 0)) != NULL);
    XComboBox_addItem_2(ed0, "Alpha");
    XComboBox_addItem_2(ed1, "Alpha");
    XComboBox_addItem_2(ed1, "Beta");
    XWidget_setStyle((XWidget*)ed0, (XStyle*)style);
    XWidget_setStyle((XWidget*)ed1, (XStyle*)style);

    /* ---- 非可编辑：fr=1 grab、fr=0 grab，两态逐像素相同 ---- */
    XWidget_setGeometry((XWidget*)ed0, 0, 0, 120, 26);
    s0f1 = XWidget_grab((XWidget*)ed0);
    XComboBox_setFrame(ed0, false);
    XWidget_setGeometry((XWidget*)ed0, 0, 0, 120, 26);
    s0f0 = XWidget_grab((XWidget*)ed0);
    XQ_REQUIRE(s0f1 != NULL);
    XQ_REQUIRE(s0f0 != NULL);
    XQ_EQ_I64(xcbf_diffCount(s0f1, s0f0), 0);

    /* ---- 可编辑：fr=1 grab、fr=0 grab，有差异 + 左缘不同 + 箭头面相同 ---- */
    XComboBox_setEditable(ed1, true);
    XWidget_setGeometry((XWidget*)ed1, 0, 0, 120, 26);
    s1f1 = XWidget_grab((XWidget*)ed1);
    XComboBox_setFrame(ed1, false);
    XWidget_setGeometry((XWidget*)ed1, 0, 0, 120, 26);
    s1f0 = XWidget_grab((XWidget*)ed1);
    XQ_REQUIRE(s1f1 != NULL);
    XQ_REQUIRE(s1f0 != NULL);
    XQ_CHECK_MSG(xcbf_diffCount(s1f1, s1f0) > 0,
                 "可编辑 frame 两态端到端 grab 应有像素差异");
    XQ_CHECK_MSG(XImage_pixel(s1f1, 0, 13) != XImage_pixel(s1f0, 0, 13),
                 "可编辑 fr=1 左缘应有框色（与 fr=0 不同）");
    XQ_CHECK_MSG(XImage_pixel(s1f1, 106, 4) == XImage_pixel(s1f0, 106, 4),
                 "可编辑两态箭头面应相同（面板照画）");

    XClassDelete((XClass*)s0f1);
    XClassDelete((XClass*)s0f0);
    XClassDelete((XClass*)s1f1);
    XClassDelete((XClass*)s1f0);
    XWidget_setStyle((XWidget*)ed0, NULL);
    XWidget_setStyle((XWidget*)ed1, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)ed0);
    XClassDelete((XClass*)ed1);
}
#endif /* XSTYLE_ON */

/* ==================== 〔SP-03 2026-12-05〕根下子节点数据通道 ====================
 * Qt 依据：QComboBox 的 count/itemText/itemData 都以
 * `d->model->rowCount(d->root)` / `model->data(model->index(i,
 * modelColumn, d->root), role)` 取数（qcombobox.cpp:2114/2150/2273-2280）；
 * 子节点的 m_row 是**父内行号**，绝不能当顶层平面行号。本用例用
 * 「根下子行从 (5,0) 起」的子树（行号与顶层 0..3 不重合）锁数据跟随根：
 * 旧实现经 XModelIndex_data/ XAbstractItemModel_dataRole 读平面 (i,col)，
 * 会拿到顶层 "r0"/"r1"（或越界空），与本用例的 "c5"/"c6" 不符。
 */
XQ_TEST(XComboBox, rootModelIndexChildDataFollowsRoot)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XModelIndex rootIdx;
    XModelIndex c5;
    XModelIndex c6;
    XString* s;
    XQ_REQUIRE(cb != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemModel_setData_2(m, 2, 0, "r2");
    XAbstractItemModel_setData_2(m, 3, 0, "r3");
    XComboBox_setModel(cb, m);

    /* 根 (2,0) 下挂子行 (5,0)/(6,0)：可见行 0/1 必须按父内位置解析。 */
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 2, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 2, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 5, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 6, 0) >= 0);
    c5 = XAbstractItemModel_indexTree(m, 5, 0, &rootIdx);
    c6 = XAbstractItemModel_indexTree(m, 6, 0, &rootIdx);
    XQ_REQUIRE(XModelIndex_isValid(&c5) && XModelIndex_isValid(&c6));
    s = XString_create_utf8("c5");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c5, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);
    s = XString_create_utf8("c6");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c6, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);

    XComboBox_setRootModelIndex(cb, 2, 0);
    XQ_EQ_I64(XComboBox_count(cb), 2);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "c5");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "c6");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 0, XItemDataRole_DisplayRole), "c5");

    /* 〔SP-03 复核修·medium〕dataChanged 行域按**父内位置**发射（当前项 0
       的子节点 m_row=5）：若原样发 5，组合框按可见行比较会漏发
       currentTextChanged/不回填编辑器。 */
    cb_attachProbes(cb);
    cb_resetProbes();
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);
    XComboBox_setItemText_2(cb, 0, "c5x");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "c5x");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c5, XItemDataRole_DisplayRole)), "c5x");
    XQ_EQ_I64(cb_textChanged, 1); /* 当前行文本变化发一次。 */
    /* 写回按 internalId 落子节点；顶层同号行不动（旧实现写平面 (1,0)）。 */
    XComboBox_setItemText_2(cb, 1, "c6x");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "c6x");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c6, XItemDataRole_DisplayRole)), "c6x");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "r1");
    XQ_EQ_I64(cb_textChanged, 1); /* 非当前行不发 currentTextChanged。 */

    /* 角色通道同源：子节点角色表可读回，平面同号格不被污染。 */
    XComboBox_setItemData_4(cb, 0, XItemDataRole_UserRole, "u5");
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRoleIndex(
                  m, &c5, XItemDataRole_UserRole)), "u5");
    XQ_EQ_STR(XComboBox_itemData_2(cb, 0), "u5");
    XQ_CHECK(XAbstractItemModel_dataRole(
                 m, 5, 0, XItemDataRole_UserRole) == NULL);

    /* 〔SP-03 复核修·high〕根设置后**动态** appendTreeNode 只 push 节点、
       不发 rowsInserted ⇒ countInternal 必须按需重建镜像；itemText(8)
       不得越过 m_items 有效长度/容量。这里把子行从 2 个加到 9 个
       （9 > 初始容量 8，强制 reserveItems 扩容）。 */
    {
        static const char* const kNames[7] = {
            "c7", "c8", "c9", "c10", "c11", "c12", "c13" };
        int k;
        for (k = 0; k < 7; ++k) {
            XModelIndex ck;
            int row = 7 + k;
            XQ_REQUIRE(XAbstractItemModel_appendTreeNode(
                           m, &rootIdx, row, 0) >= 0);
            ck = XAbstractItemModel_indexTree(m, row, 0, &rootIdx);
            XQ_REQUIRE(XModelIndex_isValid(&ck));
            s = XString_create_utf8(kNames[k]);
            XQ_REQUIRE(s != NULL);
            XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
                m, &ck, XItemDataRole_DisplayRole, s));
            XClassDelete((XClass*)s);
        }
    }
    XQ_EQ_I64(XComboBox_count(cb), 9); /* 惰性重建后的镜像行数。 */
    XQ_EQ_STR(XComboBox_itemText_2(cb, 8), "c13");
    XQ_EQ_STR(XComboBox_itemData_4(cb, 8, XItemDataRole_DisplayRole),
              "c13");

    /* 复位全量根：回到顶层 4 行，子节点数据不冒充顶层。 */
    XComboBox_setRootModelIndex(cb, 0, 0);
    XQ_EQ_I64(XComboBox_count(cb), 4);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "r0");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 1), "r1");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c6, XItemDataRole_DisplayRole)), "c6x");

    XClassDelete((XClass*)cb);
    XClassDelete((XClass*)m);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* 〔SP-03〕本地条目模型（未装外部模型）的可见性消费端统一服从根：
 * 非全量根在「m_itemCount × 1」本地网格内是有效叶子 ⇒ count=0；
 * itemText/itemData/currentIndex/写入口都不可见；复位 (0,0) 哨兵后恢复。 */
XQ_TEST(XComboBox, localRootModelIndexRestrictsItemModel)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XListView* view;
    XQ_REQUIRE(cb != NULL);
    XComboBox_addItem_2(cb, "l0");
    XComboBox_addItem_2(cb, "l1");
    XComboBox_addItem_2(cb, "l2");
    view = XComboBox_view(cb);
    XQ_REQUIRE(view != NULL);
    XQ_EQ_I64(XComboBox_count(cb), 3);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "l0");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);
    /* 全量根哨兵转发给视图必须是无效根 (-1,-1)，视图才按顶层 3 行铺开。 */
    XQ_EQ_I64(XAbstractItemView_rootRowCount((XAbstractItemView*)view), 3);
    {
        int vr = -9;
        int vc = -9;
        XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)view,
                                             &vr, &vc));
        XQ_CHECK(vr == -1 && vc == -1);
    }

    /* 本地网格 (1,0) = 有效叶子根 ⇒ 0 行；旧实现 count 仍返回 m_itemCount。 */
    XComboBox_setRootModelIndex(cb, 1, 0);
    XQ_EQ_I64(XComboBox_count(cb), 0);
    XQ_EQ_I64(XAbstractItemView_rootRowCount((XAbstractItemView*)view), 0);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "");
    XQ_CHECK(XComboBox_itemData_3(cb, 0, XItemDataRole_UserRole) == NULL);
    XQ_CHECK(XComboBox_itemIcon(cb, 0) == NULL);
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    XComboBox_setCurrentIndex(cb, 0);
    XQ_EQ_I64(XComboBox_currentIndex(cb), -1);
    XComboBox_setItemText_2(cb, 0, "no");
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "");

    /* 复位全量根 (0,0) 哨兵 ⇒ 条目恢复可见且当前项收敛到 0；弹层视图的
       根必须回到无效 (-1,-1)（不是 (0,0) 叶根），下拉列表同步恢复。 */
    XComboBox_setRootModelIndex(cb, 0, 0);
    XQ_EQ_I64(XComboBox_count(cb), 3);
    XQ_EQ_STR(XComboBox_itemText_2(cb, 0), "l0");
    XQ_EQ_I64(XComboBox_currentIndex(cb), 0);
    XQ_EQ_I64(XAbstractItemView_rootRowCount((XAbstractItemView*)view), 3);
    {
        int vr = -9;
        int vc = -9;
        XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)view,
                                             &vr, &vc));
        XQ_CHECK(vr == -1 && vc == -1);
    }
    XQ_EQ_STR(XAbstractItemView_itemText(
                  (XAbstractItemView*)view, 0, 0,
                  XItemDataRole_DisplayRole), "l0");

    XClassDelete((XClass*)cb);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑪b 输入法查询虚槽（QComboBox::inputMethodQuery） == */
#if XINPUTMETHOD_ON
XQ_TEST(XComboBox, inputMethodQuerySlotForwardsToLineEdit)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XVariant* v;
    XQ_REQUIRE(cb != NULL);
    /* 只读态回落基类：ImSurroundingText 为无效变体（NULL）。 */
    XQ_CHECK(XWidget_inputMethodQuery_base(
                 (const XWidget*)cb, XInputMethodQuery_ImSurroundingText)
             == NULL);
    XComboBox_setEditable(cb, true);
    XComboBox_setEditText_2(cb, "HelloWorld");
    /* 可编辑态整类查询转发行编辑：此前 X 无虚槽，平台输入法路径取到
       的是基类 NULL（旧 _2 手工转发只覆盖三个查询且不在虚表）。 */
    v = XWidget_inputMethodQuery_base((const XWidget*)cb,
                                      XInputMethodQuery_ImSurroundingText);
    XQ_CHECK_PTR(v);
    if (v) {
        XString* s = XString_fromVariant(v);
        XQ_CHECK_PTR(s);
        if (s) XQ_EQ_STR(XString_toUtf8(s), "HelloWorld");
        if (s) XClassDelete((XClass*)s);
        XClassDelete((XClass*)v);
    }
    XClassDelete((XClass*)cb);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}
#endif /* XINPUTMETHOD_ON */

/* ==================== ⑫ 键盘 activated / setView / 事件分支 =========== */
static int s_kbdActCount = 0;
static int s_kbdActIndex = -2;
static int s_kbdTextActCount = 0;

static void xckb_actSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    if (args) XVarList_args_1(args, int, index);
    s_kbdActIndex = index;
    ++s_kbdActCount;
}

static void xckb_textActSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++s_kbdTextActCount;
}

XQ_TEST(XComboBox, keyboardActivatedSetViewAndChangeEvents)
{
    XComboBox* cb = XComboBox_create(NULL, 0);
    XListView* view;
    XKeyEvent* ke;
    XEvent* ev;
    XQ_REQUIRE(cb != NULL);

    XComboBox_addItems_2(cb, (const char* const[]){ "a", "b", "c", NULL });
    XObject_connect_2((XObject*)cb,
                      (size_t)XComboBox_activated_signal(cb, 0),
                      xckb_actSlot);
    XObject_connect_2((XObject*)cb,
                      (size_t)XComboBox_textActivated_signal(cb, NULL),
                      xckb_textActSlot);

    /* Qt 6.8 qcombobox.cpp:3357-3360：键盘导航改项 ⇒ activated 对。 */
    s_kbdActCount = 0;
    s_kbdTextActCount = 0;
    ke = XKeyEvent_create(XEVENT_TYPE_KEY_PRESS, (int)XKey_Down, 0);
    XQ_REQUIRE(ke != NULL);
    XObject_event_base((XObject*)cb, (XEvent*)ke);
    XClassDelete((XEvent*)ke);
    XQ_EQ_I64(XComboBox_currentIndex(cb), 1);
    XQ_EQ_I64(s_kbdActCount, 1);
    XQ_EQ_I64(s_kbdActIndex, 1);
    XQ_EQ_I64(s_kbdTextActCount, 1);
    /* 同项不变（Home 已在首项之外，这里用 Up 回 0）再走一次。 */
    ke = XKeyEvent_create(XEVENT_TYPE_KEY_PRESS, (int)XKey_Up, 0);
    if (ke) {
        XObject_event_base((XObject*)cb, (XEvent*)ke);
        XClassDelete((XEvent*)ke);
    }
    XQ_EQ_I64(s_kbdActCount, 2);
    XQ_EQ_I64(s_kbdActIndex, 0);

    /* Qt setView 无条件把模型挂给新视图（qcombobox.cpp:2494-2498），
       即使组合框模型是懒建的（旧 X 在 m_model==NULL 时跳过挂接）。 */
    view = XListView_create(NULL, 0);
    XQ_REQUIRE(view != NULL);
    XComboBox_setView(cb, view); /* 视图所有权归组合框，不重复释放。 */
    XQ_CHECK(XAbstractItemView_model((XAbstractItemView*)view) ==
             XComboBox_model(cb));

    /* changeEvent 的 EnabledChange 分支：禁用时收起弹层（旧 X 空实现）。 */
    XComboBox_showPopup(cb);
    XQ_CHECK(XComboBox_popupVisible(cb));
    XWidget_setEnabled((XWidget*)cb, false);
    ev = XEvent_create(XEVENT_TYPE_ENABLED_CHANGE);
    if (ev) {
        XCoreApplication_sendEvent((XObject*)cb, ev);
        XClassDelete((XClass*)ev);
    }
    XQ_CHECK(!XComboBox_popupVisible(cb));

    /* 0 视图被拒（qWarning 后返回），现有视图不被换掉。 */
    XComboBox_setView(cb, NULL);
    XQ_CHECK(XComboBox_view(cb) == view);

    XClassDelete((XClass*)cb);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

#endif /* XGUI_ON && XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON */
