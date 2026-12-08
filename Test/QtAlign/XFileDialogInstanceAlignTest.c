/**
 * @file       XFileDialogInstanceAlignTest.c
 * @brief      XFileDialog 实例控件树 × Qt 6.8 QFileDialog 对齐契约测试。
 * @details    对齐依据：Qt 6.8.3 源码 src/widgets/dialogs/qfiledialog.cpp
 *             （本机 /home/xinyue/Qt-src/6.8.3/Src/qtbase/src）：
 *             - 首次显示才 createWidgets（QFileDialogPrivate::setVisible，
 *               qfiledialog.cpp:858-881，createWidgets 调用点 :873）⇒ init
 *               后无树、show 后树建成；
 *             - 控件树复用（createWidgets 内 `if (qFileDialogUi) return;`，
 *               qfiledialog.cpp:2956-2959）⇒ 二次 show 指针相同；
 *             - selectedFiles 派生自 selectionModel/行编辑
 *               （userSelectedFiles qfiledialog.cpp:1222-1242；
 *               selectedFiles :1297-1313）⇒ 列表选中即更新；
 *             - selectFile 回填行编辑（:1094-1097）；
 *             - setNameFilters 重建 fileTypeCombo + useNameFilter(0)
 *               （:1415-1438）、selectNameFilter 切换 combo + 重滤
 *               （:1455-1475）⇒ 过滤器切换刷新列表；
 *             - saveState/restoreState 走实例控件树（:425-450 / :460-499：
 *               建树时存 splitter/sidebar/header 状态，恢复后
 *               d->restoreWidgetState）；
 *             - setFileMode 兑现选择模式与标签/按钮文案（:1686-1714，
 *               选择模式 :1696-1702、文案 :1711-1712）。
 *             本文件与 XFileDialogAlignTest.c 的既有 20 用例互补：那批锁
 *             属性/静态便捷/私有状态格式，本批锁「实例 + show」整条链路。
 * @note       仅在 XFILE_ON && XDIR_ON（真实目录枚举）构建下登记用例；
 *             裁剪构建本文件编译为空。
 * @note       静态便捷入口「取消保留 selectedFilterIndex」的 Qt 6.8
 *             出参契约（取消时调用方传入值原样保留，
 *             qfiledialog.cpp:2146-2148/:2258-2260/:2489-2491）需要
 *             XGuiApplication 的真实模态 exec；qt-align 无头宿主只建
 *             XCoreApplication ⇒ 本套件进不了 GUI 路径。该 GUI 交互断言
 *             登记在 GUI 宿主套件
 *             Test/XGuiDemo/xgui_demo_apitest_dialogs.c 的 5b 小节
 *             （30ms 定时器改选过滤器→点取消→出参=调用方哨兵）；无头侧
 *             桩约定锁在 XFileDialogAlignTest.c 的
 *             staticStubFilterIndexConvention（2026-11-29 file-dialog 波）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XDIALOG_ON

#include "XFileDialog.h"
#include "XDialog.h"
#include "XWidget.h"
#include "XObject.h"
#include "XString.h"
#include "XStringList.h"
#include "XByteArray.h"
#include "XClass.h"
#include "XSystem.h" /* [2026-12-02 测试隔离] XSystem_pid：每进程唯一 /tmp 夹具。 */
#include "XFileSystem_config.h"
#include "XTreeWidget.h"
#include "XListView.h"
#include "XAbstractItemView.h"
#include "XItemSelectionModel.h"
#include "XAbstractItemModel.h"
#include "XComboBox.h"
#include "XLabel.h"
#include "XAbstractButton.h"
#include "XLineEdit.h"
#include "XStackedWidget.h" /* [B3 filedlg] 双视图容器（qt_file_dialog_view_stack） */
#include "XThread.h"       /* XThread_msleep（激活去伪窗口跨用例等待） */
#include "XStringUtils.h" /* XSnprintf（格式化纪律：经 StringUtils） */
#include "XCoreApplication.h" /* XCoreApplication_sendEvent（B23 键端到端）。 */

/** @brief 每进程唯一 /tmp 夹具目录（并发测试进程互不干扰）。
 *  [2026-12-02] 原实现各用例写死 `/tmp/xfi_instance_*`：两个测试进程
 *  并行（ASan 全套 + 普通全套等）会互删/互改夹具 ⇒ 枚举与激活断言假红。 */
static const char* xfiTmpDir(const char* tag)
{
    static char bufs[4][256];
    static unsigned idx = 0;
    char* out = bufs[idx++ & 3u];
    snprintf(out, 256, "/tmp/%s_%lld", tag, (long long)XSystem_pid());
    return out;
}

#if XFILE_ON && XDIR_ON
#include "XDir.h"
#include "XEvent.h"
#include "XMemory.h"
#endif

#if XFILE_ON && XDIR_ON

/* ==================== 测试侧取控件/条目助手 ==================== */

/** @brief 按 objectName 查对话框子控件（等价 QObject::findChild）。
 *  @note [B3 filedlg] 递归语义：两件文件视图自本批起挂在双视图容器
 *  XStackedWidget 内（对标 Qt qFileDialogUi->stackedWidget 的 page/
 *  page_2，qfiledialog.ui:180-236），不再是对话框直接子控件；其余
 *  子控件仍为直接子控件且名字全局唯一，命中结果不变。 */
static XWidget* xfiChild(XFileDialog* dlg, const char* name)
{
    XString tmp;
    XWidget* w;
    if (!dlg) return NULL;
    XString_init(&tmp);
    XString_assign_utf8(&tmp, name);
    w = (XWidget*)XObject_findChild((XObject*)dlg, &tmp,
                                    XFindChildOption_ChildrenRecursively);
    XClassDeinit((XClass*)&tmp);
    return w;
}

/** @brief 直接子控件数（XObject_children 借用）。 */
static int64_t xfiChildCount(XFileDialog* dlg)
{
    const XVector* kids = dlg ? XObject_children((XObject*)dlg) : NULL;
    return kids ? (int64_t)XVector_size_base(kids) : 0;
}

/** @brief 空串安全转换：本库 XString_toUtf8 对空串返回 NULL。 */
static const char* xfiCStr(const char* s)
{
    return s ? s : "";
}

/** @brief 列表元素数（借用）。 */
static int64_t xfiListCount(const XStringList* list)
{
    return list ? XStringList_size_base((const XContainer*)list) : 0;
}

/** @brief 判断列表下标元素是否等于给定 UTF-8 文本。 */
static bool xfiListAtEq(const XStringList* list, int64_t index,
                        const char* utf8)
{
    const XString* item;
    if (!list || !utf8) return false;
    item = (const XString*)(const void*)XStringList_at_base(
        (const XVector*)list, index);
    if (!item) return false;
    return strcmp(xfiCStr(XString_toUtf8(item)), utf8) == 0;
}

/** @brief 消费一个堆上 XString 并判断其 UTF-8 内容（失败也释放）。 */
static bool xfiTakeEq(XString* text, const char* utf8)
{
    bool same;
    if (!text || !utf8) {
        if (text) XClassDelete((XClass*)text);
        return false;
    }
    same = strcmp(xfiCStr(XString_toUtf8(text)), utf8) == 0;
    XClassDelete((XClass*)text);
    return same;
}

/** @brief 文件列表树中存在文本为 name 的行时返回行号，否则 -1。 */
static int xfiTreeRowOf(const XTreeWidget* view, const char* name)
{
    int n = view ? XTreeWidget_topLevelItemCount(view) : 0;
    int i;
    for (i = 0; i < n; ++i) {
        XTreeWidgetItem* item = XTreeWidget_topLevelItem(view, i);
        const char* t = item ? XTreeWidgetItem_textAt_2(item, 0) : NULL;
        if (t && strcmp(t, name) == 0) return i;
    }
    return -1;
}

/** @brief 文件列表树是否存在指定文本行。 */
static bool xfiTreeHasRow(const XTreeWidget* view, const char* name)
{
    return xfiTreeRowOf(view, name) >= 0;
}

/* ==================== B3-filedlg 双视图助手 ==================== */

/** @brief 取双视图容器（objectName 取回；未装配 NULL）。 */
static XStackedWidget* xfiStackOf(XFileDialog* dlg)
{
    return (XStackedWidget*)xfiChild(dlg, "qt_file_dialog_view_stack");
}

/** @brief List 视图模型中文本为 name 的行号（无则 -1）。 */
static int xfiListRowOf(const XListView* view, const char* name)
{
    XAbstractItemModel* model;
    int n;
    int i;
    if (!view || !name) return -1;
    model = XAbstractItemView_model((const XAbstractItemView*)view);
    if (!model) return -1;
    n = XAbstractItemModel_rowCount(model);
    for (i = 0; i < n; ++i) {
        const char* t = XAbstractItemModel_data_2(model, i, 0);
        if (t && strcmp(t, name) == 0) return i;
    }
    return -1;
}

/** @brief List 视图模型行数。 */
static int xfiListRowCount(const XListView* view)
{
    XAbstractItemModel* model;
    if (!view) return 0;
    model = XAbstractItemView_model((const XAbstractItemView*)view);
    return model ? XAbstractItemModel_rowCount(model) : 0;
}

/** @brief 建临时目录 + a.txt/b.log/sub 三条目；失败返回 false。 */
static bool xfiMakeSample(const char* dir)
{
    char path[512];
    FILE* f;
    XDir d;
    XString* s = XString_create_utf8(dir);
    bool ok;
    if (!s) return false;
    XDir_init_2(&d, s);
    ok = XDir_mkpath(&d, s);
    XClassDeinit((XClass*)&d);
    XClassDelete((XClass*)s);
    if (!ok) return false;
    XSnprintf(path, sizeof(path), "%s/a.txt", dir);
    f = fopen(path, "wb");
    if (f) fclose(f);
    XSnprintf(path, sizeof(path), "%s/b.log", dir);
    f = fopen(path, "wb");
    if (f) fclose(f);
    XSnprintf(path, sizeof(path), "%s/sub", dir);
    s = XString_create_utf8(path);
    if (s) {
        XDir_init_2(&d, s);
        (void)XDir_mkpath(&d, s);
        XClassDeinit((XClass*)&d);
        XClassDelete((XClass*)s);
    }
    return true;
}

/** @brief 清临时目录（文件 + 子目录 + 目录本身；失败不报）。 */
static void xfiRemoveSample(const char* dir)
{
    char path[512];
    XSnprintf(path, sizeof(path), "%s/a.txt", dir);
    remove(path);
    XSnprintf(path, sizeof(path), "%s/b.log", dir);
    remove(path);
    XSnprintf(path, sizeof(path), "%s/sub", dir);
    remove(path);
    remove(dir);
}

/* ==================== ① 首显建树 + ② 二次 show 复用 ==================== */

XQ_TEST(XFileDialogInstance, firstShowBuildsTreeAndSecondReuses)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XWidget* view1;
    XWidget* edit1;
    XWidget* ok1;
    XWidget* cancel1;
    XWidget* nav1;
    XWidget* dirCombo1;
    int64_t count1;
    XQ_REQUIRE(dlg != NULL);

    /* ① init 只置状态：无控件树（Qt createWidgets 首显才跑，
     * qfiledialog.cpp:858-881，调用点 :873）。 */
    XQ_EQ_I64(xfiChildCount(dlg), 0);
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_view") == NULL);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));

    /* show 非阻塞：调用即返回、可见位已翻转、树在现场建成。 */
    XWidget_show((XWidget*)dlg);
    XQ_CHECK(XWidget_isVisible((XWidget*)dlg));
    XQ_CHECK(xfiChildCount(dlg) > 0);
    view1 = xfiChild(dlg, "qt_file_dialog_view");
    edit1 = xfiChild(dlg, "qt_file_dialog_name_edit");
    ok1 = xfiChild(dlg, "qt_file_dialog_ok");
    cancel1 = xfiChild(dlg, "qt_file_dialog_cancel");
    nav1 = xfiChild(dlg, "qt_file_dialog_sidebar");
    dirCombo1 = xfiChild(dlg, "qt_file_dialog_dir_combo");
    XQ_REQUIRE(view1 != NULL && edit1 != NULL && ok1 != NULL &&
               cancel1 != NULL && nav1 != NULL && dirCombo1 != NULL);
    count1 = xfiChildCount(dlg);

    /* ② 二次 show 复用同一棵树（Qt createWidgets 的幂等闸
     * `if (qFileDialogUi) return;`，qfiledialog.cpp:2956-2959）：全部
     * 关键子控件指针不变、子控件数不翻倍。 */
    XWidget_hide((XWidget*)dlg);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));
    XWidget_show((XWidget*)dlg);
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_view") == view1);
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_name_edit") == edit1);
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_ok") == ok1);
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_cancel") == cancel1);
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_sidebar") == nav1);
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_dir_combo") == dirCombo1);
    XQ_EQ_I64(xfiChildCount(dlg), count1);

    /* setVisible(true) 与 show 同路（Qt QFileDialog::setVisible 覆写，
     * qfiledialog.cpp:846-850 → QFileDialogPrivate::setVisible :858-881
     * 首次 createWidgets）：新建实例仅 setVisible 也
     * 建树、setVisible(false) 不拆树。 */
    {
        XFileDialog* dlg2 = XFileDialog_create(NULL, 0);
        XQ_REQUIRE(dlg2 != NULL);
        XQ_EQ_I64(xfiChildCount(dlg2), 0);
        XWidget_setVisible((XWidget*)dlg2, true);
        XQ_CHECK(xfiChild(dlg2, "qt_file_dialog_view") != NULL);
        XWidget_setVisible((XWidget*)dlg2, false);
        XQ_CHECK(xfiChild(dlg2, "qt_file_dialog_view") != NULL);
        XClassDelete(dlg2);
    }

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== ③ selectedFile 随选择更新 ==================== */

XQ_TEST(XFileDialogInstance, selectionUpdatesSelectedFile)
{
    const char* dirPath = xfiTmpDir("xfi_instance_sel");
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XTreeWidget* view;
    XWidget* edit;
    XString* dir;
    XString* p;
    int rowA;
    char want[512];
    XQ_REQUIRE(dlg != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfiChild(dlg, "qt_file_dialog_view");
    edit = xfiChild(dlg, "qt_file_dialog_name_edit");
    XQ_REQUIRE(view != NULL && edit != NULL);
    XQ_CHECK(xfiTreeHasRow(view, "a.txt"));

    /* 单击列表条目：Qt selectedFiles 派生自选择模型/行编辑
     * （qfiledialog.cpp:1222-1242），selectedFile() 立即跟随；
     * 文件名编辑同刻回填全路径（Qt 行编辑承载当前条目）。 */
    rowA = xfiTreeRowOf(view, "a.txt");
    XQ_REQUIRE(rowA > 0);
    XTreeWidget_itemClicked_signal(view, rowA);
    XSnprintf(want, sizeof(want), "%s/a.txt", dirPath);
    XQ_CHECK(xfiTakeEq(XFileDialog_selectedFile(dlg), want));
    XQ_CHECK(strcmp(xfiCStr(XLineEdit_text((XLineEdit*)edit)), want) == 0);

    /* selectFile 替换语义 + 行编辑回填（qfiledialog.cpp:1094-1097：
     * 对话框可见但行编辑未持焦时 setText）。 */
    {
        char path[512];
        XSnprintf(path, sizeof(path), "%s/b.log", dirPath);
        p = XString_create_utf8(path);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XSnprintf(want, sizeof(want), "%s/b.log", dirPath);
        XQ_CHECK(xfiTakeEq(XFileDialog_selectedFile(dlg), want));
        XQ_CHECK(strcmp(xfiCStr(XLineEdit_text((XLineEdit*)edit)), want) == 0);
    }

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
    xfiRemoveSample(dirPath);
}

/* ==================== ③b ExistingFiles 多选收集（评审反证锁） ==========
 * 复审反证（probe_filedlg.c 实跑）：XTreeWidget_selectedItems 实现在
 * outRows==NULL 或 maxCount<=0 时**恒返回 0**
 * （Src/XGui/Widget/XTreeWidget.c:1532-1533），旧调用点以
 * `selectedItems(view, NULL, 0)` 取行数 ⇒ 多选分支永不执行、selectedFiles
 * 只剩最后单击的一行。本用例以 ExtendedSelection + 两行选中锁住
 * 「选中集合全量进 selectedFiles」与「OK 收口取多条」。 */

XQ_TEST(XFileDialogInstance, multiSelectionCollectedFromTree)
{
    const char* dirPath = xfiTmpDir("xfi_instance_multi");
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XTreeWidget* view;
    XWidget* ok;
    XString* dir;
    XStringList* files;
    int rowA;
    int rowB;
    int buf[8];
    char wantA[512];
    char wantB[512];
    XQ_REQUIRE(dlg != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFiles);
    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfiChild(dlg, "qt_file_dialog_view");
    ok = xfiChild(dlg, "qt_file_dialog_ok");
    XQ_REQUIRE(view != NULL && ok != NULL);
    /* ExistingFiles ⇒ ExtendedSelection（P0-31 兑现点）。 */
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_ExtendedSelection);
    rowA = xfiTreeRowOf(view, "a.txt");
    rowB = xfiTreeRowOf(view, "b.log");
    XQ_REQUIRE(rowA > 0 && rowB > 0);

    /* 两行选中（Ctrl 语义：选择模型 Select 命令并入选区，等价
     * QItemSelectionModel::select(index, Select)）。XTreeWidget_setCurrentItem_2
     * 的 Select|Current 在本实现下不追加（只落当前行），故直接走选择
     * 模型——与真实 Ctrl 点击写入同一事实源。 */
    {
        XItemSelectionModel* sm =
            XAbstractItemView_selectionModel((XAbstractItemView*)view);
        XQ_REQUIRE(sm != NULL);
        XQ_CHECK(XItemSelectionModel_select(
            sm, rowA, 0, XItemSelectionModelSelectionFlag_Select));
        XQ_CHECK(XItemSelectionModel_select(
            sm, rowB, 0, XItemSelectionModelSelectionFlag_Select));
        XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    }
    XQ_EQ_I64(XTreeWidget_selectedItems(view, buf, 8), 2);

    /* 单击其中一行：回填不得把多选收窄（旧实现此处 selectedFiles=1）。 */
    XTreeWidget_itemClicked_signal(view, rowA);
    files = XFileDialog_selectedFiles(dlg);
    XQ_EQ_I64(xfiListCount(files), 2);
    XSnprintf(wantA, sizeof(wantA), "%s/a.txt", dirPath);
    XSnprintf(wantB, sizeof(wantB), "%s/b.log", dirPath);
    /* 收集按行号升序（helper 从 0 扫描），行 A 在行 B 前。 */
    XQ_CHECK(xfiListAtEq(files, 0, wantA));
    XQ_CHECK(xfiListAtEq(files, 1, wantB));
    if (files) XClassDelete((XClass*)files);

    /* OK 收口走 xff_acceptSlot 的 ExistingFiles 分支：两条都进
     * selectedFiles 并逐个存在性校验后收口（旧实现只取行编辑单条）。 */
    XAbstractButton_clicked_signal((XAbstractButton*)ok, false);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));
    XQ_EQ_I64(XDialog_result((XDialog*)dlg), (int)XDialogCode_Accepted);
    files = XFileDialog_selectedFiles(dlg);
    XQ_EQ_I64(xfiListCount(files), 2);
    XQ_CHECK(xfiListAtEq(files, 0, wantA));
    XQ_CHECK(xfiListAtEq(files, 1, wantB));
    if (files) XClassDelete((XClass*)files);

    XClassDelete(dlg);
    xfiRemoveSample(dirPath);
}

/* ==================== ④ 过滤器切换刷新列表 ==================== */

XQ_TEST(XFileDialogInstance, nameFilterSwitchRefreshesList)
{
    const char* dirPath = xfiTmpDir("xfi_instance_filter");
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XTreeWidget* view;
    XComboBox* combo;
    XStringList* filters;
    XString* dir;
    XString* f;
    XQ_REQUIRE(dlg != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfiChild(dlg, "qt_file_dialog_view");
    combo = (XComboBox*)xfiChild(dlg, "qt_file_dialog_filter_combo");
    XQ_REQUIRE(view != NULL && combo != NULL);
    /* 缺省 "All Files (*)"：两种扩展名都在列。 */
    XQ_CHECK(xfiTreeHasRow(view, "a.txt"));
    XQ_CHECK(xfiTreeHasRow(view, "b.log"));

    /* setNameFilters（运行期）：下拉整体重建 + 选中首条 + 文件列表按
     * 新过滤器重列（Qt qfiledialog.cpp:1415-1438）。 */
    filters = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(filters != NULL);
    XStringList_push_back_utf8(filters, "Text (*.txt)");
    XStringList_push_back_utf8(filters, "All (*)");
    XFileDialog_setNameFilters(dlg, filters);
    XClassDelete((XClass*)filters);
    XQ_EQ_I64(XComboBox_count(combo), 2);
    XQ_EQ_STR(xfiCStr(XComboBox_currentText_2(combo)), "Text (*.txt)");
    XQ_CHECK(xfiTreeHasRow(view, "a.txt"));
    XQ_CHECK(!xfiTreeHasRow(view, "b.log"));

    /* selectNameFilter（运行期）：命中项切换 combo 选中并重列
     * （Qt qfiledialog.cpp:1455-1475）。 */
    f = XString_create_utf8("All (*)");
    XQ_REQUIRE(f != NULL);
    XFileDialog_selectNameFilter(dlg, f);
    XClassDelete((XClass*)f);
    XQ_EQ_I64(XComboBox_currentIndex(combo), 1);
    XQ_CHECK(xfiTreeHasRow(view, "a.txt"));
    XQ_CHECK(xfiTreeHasRow(view, "b.log"));

    /* setNameFilter（单串，"*" 通配）：重建为单条并只留匹配文件。 */
    f = XString_create_utf8("Log (*.log)");
    XQ_REQUIRE(f != NULL);
    XFileDialog_setNameFilter(dlg, f);
    XClassDelete((XClass*)f);
    XQ_EQ_I64(XComboBox_count(combo), 1);
    XQ_EQ_STR(xfiCStr(XComboBox_currentText_2(combo)), "Log (*.log)");
    XQ_CHECK(xfiTreeHasRow(view, "b.log"));
    XQ_CHECK(!xfiTreeHasRow(view, "a.txt"));

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
    xfiRemoveSample(dirPath);
}

/* ==================== ⑤ saveState/restoreState 走实例树 ============== */

XQ_TEST(XFileDialogInstance, saveRestoreStateUsesInstanceTree)
{
    const char* dirPath = xfiTmpDir("xfi_instance_state");
    XFileDialog* a = XFileDialog_create(NULL, 0);
    XFileDialog* b = XFileDialog_create(NULL, 0);
    XStringList* hist = NULL;
    XStringList* side = NULL;
    XByteArray* state = NULL;
    XString* dir = NULL;
    XTreeWidget* viewB;
    XListView* navB;
    XAbstractItemModel* modelB;
    XQ_REQUIRE(a != NULL && b != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(a, dir);
    XFileDialog_setViewMode(a, XFileDialogViewMode_List);
    hist = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    side = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(hist != NULL && side != NULL);
    XStringList_push_back_utf8(hist, "/tmp");
    XStringList_push_back_utf8(hist, dirPath);
    XStringList_push_back_utf8(side, dirPath);
    XStringList_push_back_utf8(side, "/var");
    XFileDialog_setHistory(a, hist);
    XFileDialog_setSidebarUrls(a, side);
    XClassDelete((XClass*)hist);
    XClassDelete((XClass*)side);

    /* 两个实例都先建树：A 存（带表头状态），B 恢复并须重列。 */
    XWidget_show((XWidget*)a);
    XWidget_show((XWidget*)b);
    XQ_REQUIRE(xfiChild(a, "qt_file_dialog_view") != NULL);
    viewB = (XTreeWidget*)xfiChild(b, "qt_file_dialog_view");
    navB = (XListView*)xfiChild(b, "qt_file_dialog_sidebar");
    XQ_REQUIRE(viewB != NULL && navB != NULL);

    state = XByteArray_create();
    XQ_REQUIRE(state != NULL);
    XFileDialog_saveState(a, state);
    /* 私有格式非空（实例树参与表头状态序列化）。 */
    XQ_CHECK(XByteArray_size_base((const XVector*)state) > 0);

    XQ_CHECK(XFileDialog_restoreState(b, state));
    XQ_EQ_I64(XFileDialog_viewMode(b), XFileDialogViewMode_List);
    XQ_CHECK(xfiTakeEq(XFileDialog_directory(b), dirPath));
    /* 恢复目录后实例树重列：临时目录的 a.txt 在场（此前 B 在 cwd）。 */
    XQ_CHECK(xfiTreeHasRow(viewB, "a.txt"));
    /* 恢复 sidebarUrls 后导航窗格重建（Qt restoreWidgetState → sidebar
     * 更新）：条目名取路径末段，行数=2。 */
    modelB = XAbstractItemView_model((XAbstractItemView*)navB);
    XQ_REQUIRE(modelB != NULL);
    XQ_EQ_I64(XAbstractItemModel_rowCount(modelB), 2);
    XQ_EQ_STR(xfiCStr(XAbstractItemModel_data_2(modelB, 1, 0)), "var");
    /* 历史列表按存档回填。 */
    {
        XStringList* gotHist = XFileDialog_history(b);
        XQ_EQ_I64(gotHist ? XStringList_size_base((const XContainer*)gotHist)
                          : 0, 2);
        XClassDelete((XClass*)gotHist);
    }
    /* 地址下拉随恢复目录同步（xff_syncDirCombo）。 */
    {
        XComboBox* combo =
            (XComboBox*)xfiChild(b, "qt_file_dialog_dir_combo");
        XQ_REQUIRE(combo != NULL);
        XQ_EQ_STR(xfiCStr(XComboBox_currentText_2(combo)), dirPath);
    }

    XClassDelete((XClass*)state);
    XClassDelete((XClass*)dir);
    XWidget_hide((XWidget*)a);
    XWidget_hide((XWidget*)b);
    XClassDelete(a);
    XClassDelete(b);
    xfiRemoveSample(dirPath);
}

/* ==================== ⑥ 确定/取消与模式文案（实例路径） ============= */

XQ_TEST(XFileDialogInstance, buttonsAndModeUiOnInstance)
{
    const char* dirPath = xfiTmpDir("xfi_instance_btns");
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XWidget* ok;
    XWidget* cancel;
    XWidget* nameLabel;
    XString* dir;
    XString* t;
    char path[512];
    XQ_REQUIRE(dlg != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XWidget_show((XWidget*)dlg);
    ok = xfiChild(dlg, "qt_file_dialog_ok");
    cancel = xfiChild(dlg, "qt_file_dialog_cancel");
    nameLabel = xfiChild(dlg, "qt_file_dialog_name_label");
    XQ_REQUIRE(ok != NULL && cancel != NULL && nameLabel != NULL);
    XQ_EQ_STR(xfiCStr(XString_toUtf8(
                  XAbstractButton_text((XAbstractButton*)ok))), "确定");
    XQ_EQ_STR(xfiCStr(XString_toUtf8(
                  XLabel_text((XLabel*)nameLabel))), "文件名(N):");

    /* setFileMode 运行期兑现（Qt qfiledialog.cpp:1686-1714，选择模式
     * :1696-1702、标签/按钮文案 :1711-1712）：目录模式的名称标签/
     * 确定按钮/名称框只读态随动。 */
    XFileDialog_setFileMode(dlg, XFileDialog_Directory);
    XQ_EQ_STR(xfiCStr(XString_toUtf8(
                  XLabel_text((XLabel*)nameLabel))), "文件夹:");
    XQ_EQ_STR(xfiCStr(XString_toUtf8(
                  XAbstractButton_text((XAbstractButton*)ok))), "选择文件夹");
    XQ_CHECK(XLineEdit_isReadOnly(
        (XLineEdit*)xfiChild(dlg, "qt_file_dialog_name_edit")));
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XQ_EQ_STR(xfiCStr(XString_toUtf8(
                  XAbstractButton_text((XAbstractButton*)ok))), "确定");

    /* setLabelText 运行期落到按钮（Qt setLabelText :2001-2006 →
     * setLabelTextControl :1967-1995）。 */
    t = XString_create_utf8("选它");
    XQ_REQUIRE(t != NULL);
    XFileDialog_setLabelText(dlg, XFileDialogDialogLabel_Accept, t);
    XClassDelete((XClass*)t);
    XQ_EQ_STR(xfiCStr(XString_toUtf8(
                  XAbstractButton_text((XAbstractButton*)ok))), "选它");

    /* 确定收口：选中现存文件后点确定 ⇒ accepted（result=1）+ 隐藏；
     * 实例路径与静态路径同一 accept 漏斗。 */
    XSnprintf(path, sizeof(path), "%s/a.txt", dirPath);
    t = XString_create_utf8(path);
    XQ_REQUIRE(t != NULL);
    XFileDialog_selectFile(dlg, t);
    XClassDelete((XClass*)t);
    XAbstractButton_clicked_signal((XAbstractButton*)ok, false);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));
    XQ_EQ_I64(XDialog_result((XDialog*)dlg), (int)XDialogCode_Accepted);

    /* 取消不崩：重新显示后点取消 ⇒ rejected（result=0）+ 隐藏；删除
     * 对话框走与静态路径同一析构帧回收纪律（泄漏由宿主泄漏门判定）。 */
    XWidget_show((XWidget*)dlg);
    XQ_REQUIRE(xfiChild(dlg, "qt_file_dialog_view") != NULL);
    XAbstractButton_clicked_signal((XAbstractButton*)cancel, false);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));
    XQ_EQ_I64(XDialog_result((XDialog*)dlg), (int)XDialogCode_Rejected);

    XClassDelete(dlg);
    xfiRemoveSample(dirPath);
}

/* ============ B3-filedlg ① 双视图首显 + ② 运行期切页 + ⑥ 单列几何 ====
 * 对齐依据（Qt 6.8.3 src/widgets/dialogs）：
 *  - qfiledialog.ui:180-236：stackedWidget 双页（page 184-209 载
 *    QFileDialogListView、page_2 210-235 载 QFileDialogTreeView）；
 *  - QFileDialog::setViewMode / viewMode（qfiledialog.cpp:1651-1669）：
 *    Detail→showDetailsView、List→showListView；viewMode() 由当前页派生；
 *  - QFileDialogPrivate::showListView/showDetailsView（:3480-3498）：
 *    切页只 hide/show + setCurrentWidget，**不重建模型/不重列目录**；
 *  - 两视图共享同一 selectionModel（:3075）⇒ 切页不丢选择。
 * 本库选择模型与视图一对一（setSelectionModel 接管所有权并绑定本视图
 * 模型），切页时按条目路径重建目标视图选中集合并同步**视图级当前行**
 * （键盘 Return 的激活行取自视图 m_currentRow，见
 * XAbstractItemView_setCurrentIndex_2）。 */

XQ_TEST(XFileDialogInstance, dualViewBuildAndRuntimeSwitch)
{
    const char* dirPath = xfiTmpDir("xfi_instance_dual");
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStackedWidget* stack;
    XTreeWidget* tree;
    XListView* list;
    XAbstractItemModel* listModel;
    XItemSelectionModel* sm;
    XTreeWidgetItem* itemBefore;
    XString* dir;
    char want[512];
    int rowA;
    int rowB;
    int listRowA;
    int treeCountBefore;
    int listCountBefore;

    XQ_REQUIRE(dlg != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    /* 未装配只记值（同 Qt options 先记、createWidgets 后应用）。 */
    XQ_EQ_I64(XFileDialog_viewMode(dlg), XFileDialogViewMode_Detail);
    XWidget_show((XWidget*)dlg);

    stack = xfiStackOf(dlg);
    tree = (XTreeWidget*)xfiChild(dlg, "qt_file_dialog_view");
    list = (XListView*)xfiChild(dlg, "qt_file_dialog_list_view");
    XQ_REQUIRE(stack != NULL && tree != NULL && list != NULL);

    /* ① 首显后两视图都在树中（同容器两页），当前页=viewMode(Detail)。 */
    XQ_EQ_I64(XStackedWidget_count(stack), 2);
    XQ_EQ_I64(XStackedWidget_indexOf(stack, (XWidget*)list), 0);
    XQ_EQ_I64(XStackedWidget_indexOf(stack, (XWidget*)tree), 1);
    XQ_EQ_I64(XStackedWidget_currentIndex(stack), 1);
    XQ_EQ_I64(XFileDialog_viewMode(dlg), XFileDialogViewMode_Detail);
    XQ_CHECK(XStackedWidget_currentWidget(stack) == (XWidget*)tree);
    XQ_CHECK(XWidget_isVisible((XWidget*)tree));
    XQ_CHECK(!XWidget_isVisible((XWidget*)list));

    /* ⑥ List 视图是单列（无多列表头）：模型 1 列、行 0 贴顶（无表头带）、
     * 行距=槽位高（逐行累加无额外表头高）。 */
    listModel = XAbstractItemView_model((XAbstractItemView*)list);
    XQ_REQUIRE(listModel != NULL);
    XQ_EQ_I64(XAbstractItemModel_columnCount(listModel), 1);
    XQ_EQ_I64(XListView_viewMode(list), XListViewViewMode_ListMode);
    {
        XRect r0 = XListView_visualRect(list, 0);
        XRect r1 = XListView_visualRect(list, 1);
        XQ_EQ_I64(r0.y, 0); /* 无表头带：首行贴顶。 */
        XQ_CHECK(r0.height > 0 && r0.height <= 32);
        XQ_CHECK(r1.y >= r0.height && r1.y <= r0.height + 8);
        XQ_CHECK(r1.height == r0.height);
    }
    /* 条目装饰（图标）落在 DecorationRole：行 0/目录行=目录图、文件行=
     * 文件图（与 Qt 的 QFileSystemModel DecorationRole 同位置；XGui 无
     * QFileIconProvider，取样式标准位图 16x16）。 */
    {
        int dirRow = xfiListRowOf(list, "sub");
        int fileRow = xfiListRowOf(list, "a.txt");
        const void* upIcon = XAbstractItemView_itemDecoration(
            (XAbstractItemView*)list, 0, 0);
        const void* dirIcon;
        const void* fileIcon;
        XQ_REQUIRE(dirRow > 0 && fileRow > 0);
        dirIcon = XAbstractItemView_itemDecoration(
            (XAbstractItemView*)list, dirRow, 0);
        fileIcon = XAbstractItemView_itemDecoration(
            (XAbstractItemView*)list, fileRow, 0);
        XQ_CHECK(upIcon != NULL && dirIcon != NULL && fileIcon != NULL);
        XQ_CHECK(upIcon == dirIcon);   /* 上级目录与目录同一枚图。 */
        XQ_CHECK(fileIcon != dirIcon); /* 文件与目录区分。 */
    }

    /* ② 运行期切 List：页索引变、目录不重列、选中路径保持。 */
    rowA = xfiTreeRowOf(tree, "a.txt");
    XQ_REQUIRE(rowA > 0);
    treeCountBefore = XTreeWidget_topLevelItemCount(tree);
    listCountBefore = xfiListRowCount(list);
    itemBefore = XTreeWidget_topLevelItem(tree, rowA);
    /* 真实单击的选择副作用（视图按压路径先写选择模型再发 clicked），
     * 测试侧显式补上模型态后发信号（与既有单选用例同口径）。 */
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)tree, rowA, 0);
    XTreeWidget_itemClicked_signal(tree, rowA);
    XSnprintf(want, sizeof(want), "%s/a.txt", dirPath);
    XQ_CHECK(xfiTakeEq(XFileDialog_selectedFile(dlg), want));

    XFileDialog_setViewMode(dlg, XFileDialogViewMode_List);
    XQ_EQ_I64(XStackedWidget_currentIndex(stack), 0);
    XQ_EQ_I64(XFileDialog_viewMode(dlg), XFileDialogViewMode_List);
    XQ_CHECK(XStackedWidget_currentWidget(stack) == (XWidget*)list);
    XQ_CHECK(XWidget_isVisible((XWidget*)list));
    XQ_CHECK(!XWidget_isVisible((XWidget*)tree));
    /* 目录未被重列：树行数/条目指针/List 行数全不变。 */
    XQ_EQ_I64(XTreeWidget_topLevelItemCount(tree), treeCountBefore);
    XQ_CHECK(XTreeWidget_topLevelItem(tree, rowA) == itemBefore);
    XQ_EQ_I64(xfiListRowCount(list), listCountBefore);
    /* 选中路径保持：selectedFile 不变 + List 同路径行处于选中态。 */
    XQ_CHECK(xfiTakeEq(XFileDialog_selectedFile(dlg), want));
    listRowA = xfiListRowOf(list, "a.txt");
    XQ_REQUIRE(listRowA > 0);
    sm = XAbstractItemView_selectionModel((XAbstractItemView*)list);
    XQ_REQUIRE(sm != NULL);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, listRowA, 0));
    /* 视图级当前行同步（键盘 Return 的激活行/方向键起点读它，见
     * XAbstractItemView_currentRow 与激活键路径）——不是只写选择模型。 */
    XQ_EQ_I64(XAbstractItemView_currentRow((XAbstractItemView*)list),
              listRowA);

    /* List 里改选 b.log（当前行 + ClearAndSelect = 真实单击的选择副作用），
     * 名称框与 selectedFile 随动（两视图共用同一组槽）。 */
    rowB = xfiListRowOf(list, "b.log");
    XQ_REQUIRE(rowB > 0);
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)list, rowB, 0);
    XAbstractItemView_clicked_signal((XAbstractItemView*)list, rowB, 0);
    XSnprintf(want, sizeof(want), "%s/b.log", dirPath);
    XQ_CHECK(xfiTakeEq(XFileDialog_selectedFile(dlg), want));

    /* 切回 Detail：选中按路径同步回树。 */
    XFileDialog_setViewMode(dlg, XFileDialogViewMode_Detail);
    XQ_EQ_I64(XStackedWidget_currentIndex(stack), 1);
    XQ_EQ_I64(XFileDialog_viewMode(dlg), XFileDialogViewMode_Detail);
    XQ_CHECK(xfiTakeEq(XFileDialog_selectedFile(dlg), want));
    sm = XAbstractItemView_selectionModel((XAbstractItemView*)tree);
    XQ_REQUIRE(sm != NULL);
    XQ_CHECK(XItemSelectionModel_isSelected(sm,
                                           xfiTreeRowOf(tree, "b.log"), 0));
    /* 视图级当前行同样按路径同步：切回后回车/方向键落在 b.log 行。 */
    XQ_EQ_I64(XAbstractItemView_currentRow((XAbstractItemView*)tree),
              xfiTreeRowOf(tree, "b.log"));

    /* 端到端回归（复核意见②的原复现路径）：切回 Detail 后按 Return，
     * 激活的必须是**选中的 b.log**（旧实现只同步选择模型 current、视图
     * m_currentRow 停在 a.txt ⇒ 回车错误地确认 a.txt）。激活去伪窗口
     * 是进程级静态，先等过去伪窗口。 */
    XThread_msleep(450);
    {
        int cur = XAbstractItemView_currentRow((XAbstractItemView*)tree);
        XStringList* files;
        char wantB[512];
        XQ_REQUIRE(cur >= 0);
        XAbstractItemView_activated_signal((XAbstractItemView*)tree, cur, 0);
        XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));
        XQ_EQ_I64(XDialog_result((XDialog*)dlg),
                  (int)XDialogCode_Accepted);
        XSnprintf(wantB, sizeof(wantB), "%s/b.log", dirPath);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfiListCount(files), 1);
        XQ_CHECK(xfiListAtEq(files, 0, wantB));
        if (files) XClassDelete((XClass*)files);
    }

    /* 预设 List 后首显：首装配即落在 List 页（未装配只存值的兑现，
     * 同 Qt 首显 createWidgets 后 setViewMode(options->viewMode())，
     * qfiledialog.cpp:3110）。 */
    {
        XFileDialog* dlg2 = XFileDialog_create(NULL, 0);
        XStackedWidget* stack2;
        XQ_REQUIRE(dlg2 != NULL);
        XFileDialog_setViewMode(dlg2, XFileDialogViewMode_List);
        XQ_EQ_I64(XFileDialog_viewMode(dlg2), XFileDialogViewMode_List);
        XWidget_show((XWidget*)dlg2);
        stack2 = xfiStackOf(dlg2);
        XQ_REQUIRE(stack2 != NULL);
        XQ_EQ_I64(XStackedWidget_count(stack2), 2);
        XQ_EQ_I64(XStackedWidget_currentIndex(stack2), 0);
        XQ_EQ_I64(XFileDialog_viewMode(dlg2), XFileDialogViewMode_List);
        XWidget_hide((XWidget*)dlg2);
        XClassDelete(dlg2);
    }

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
    xfiRemoveSample(dirPath);
}

/* ============ B3-filedlg ③ List 激活 + 多选结算 + ④ 双视图刷新一致 ====
 * 对齐依据：QFileDialogListView/TreeView 各自 connect activated →
 * enterDirectory（qfiledialog.cpp:3037 / :3077），双击文件即
 * accept；selectedFiles 收集走选择模型（userSelectedFiles :1222-1242）。 */

XQ_TEST(XFileDialogInstance, dualListViewActivationAndFilterParity)
{
    const char* dirPath = xfiTmpDir("xfi_instance_dual_act");
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XFileDialog* multi = XFileDialog_create(NULL, 0);
    XStackedWidget* stack;
    XTreeWidget* tree;
    XListView* list;
    XAbstractItemModel* listModel;
    XItemSelectionModel* sm;
    XString* dir;
    XString* f;
    XStringList* files;
    XWidget* ok;
    char want[512];
    int row;
    int i;
    int n;

    XQ_REQUIRE(dlg != NULL && multi != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XFileDialog_setViewMode(dlg, XFileDialogViewMode_List);
    XWidget_show((XWidget*)dlg);
    stack = xfiStackOf(dlg);
    tree = (XTreeWidget*)xfiChild(dlg, "qt_file_dialog_view");
    list = (XListView*)xfiChild(dlg, "qt_file_dialog_list_view");
    XQ_REQUIRE(stack != NULL && tree != NULL && list != NULL);
    XQ_EQ_I64(XStackedWidget_currentIndex(stack), 0);
    listModel = XAbstractItemView_model((XAbstractItemView*)list);
    XQ_REQUIRE(listModel != NULL);

    /* ④ 过滤器刷新后两视图条目数一致；逐行同名同序（同源装载）。 */
    XQ_EQ_I64(xfiListRowCount(list), XTreeWidget_topLevelItemCount(tree));
    f = XString_create_utf8("Text (*.txt)");
    XQ_REQUIRE(f != NULL);
    XFileDialog_setNameFilter(dlg, f);
    XClassDelete((XClass*)f);
    XQ_EQ_I64(xfiListRowCount(list), XTreeWidget_topLevelItemCount(tree));
    n = xfiListRowCount(list);
    XQ_CHECK(n > 0);
    for (i = 0; i < n; ++i) {
        const char* ln = XAbstractItemModel_data_2(listModel, i, 0);
        XTreeWidgetItem* it = XTreeWidget_topLevelItem(tree, i);
        const char* tn = it ? XTreeWidgetItem_textAt_2(it, 0) : NULL;
        XQ_CHECK(ln != NULL && tn != NULL && strcmp(ln, tn) == 0);
    }
    /* 过滤器切换同样落到 List：只剩 a.txt（b.log 被滤掉）。 */
    XQ_CHECK(xfiListRowOf(list, "a.txt") > 0);
    XQ_CHECK(xfiListRowOf(list, "b.log") < 0);

    /* ③ List 双击文件 = 确认（Qt 双击文件 accept）：selectedFiles 单条。
     * 激活去伪窗口（xfiledialog.c XFF_ACTIVATE_PAIR_MS=50 /
     * XFF_DBL_CHAIN_MS=400，进程级）先等过：同进程前序用例的激活/换目录
     * 不得把本次激活当残留吞掉。 */
    row = xfiListRowOf(list, "a.txt");
    XQ_REQUIRE(row > 0);
    XThread_msleep(450);
    XAbstractItemView_doubleClicked_signal((XAbstractItemView*)list, row, 0);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));
    XQ_EQ_I64(XDialog_result((XDialog*)dlg), (int)XDialogCode_Accepted);
    XSnprintf(want, sizeof(want), "%s/a.txt", dirPath);
    files = XFileDialog_selectedFiles(dlg);
    XQ_EQ_I64(xfiListCount(files), 1);
    XQ_CHECK(xfiListAtEq(files, 0, want));
    if (files) XClassDelete((XClass*)files);

    /* ③ List 双击目录 = 进目录（与 Detail 同一条激活体）。 */
    {
        XFileDialog* nav = XFileDialog_create(NULL, 0);
        XListView* navList;
        XStackedWidget* navStack;
        XString* sub = NULL;
        char subPath[512];
        XQ_REQUIRE(nav != NULL);
        XFileDialog_setDirectory(nav, dir);
        XFileDialog_setViewMode(nav, XFileDialogViewMode_List);
        XWidget_show((XWidget*)nav);
        navStack = xfiStackOf(nav);
        navList = (XListView*)xfiChild(nav, "qt_file_dialog_list_view");
        XQ_REQUIRE(navStack != NULL && navList != NULL);
        XQ_EQ_I64(XStackedWidget_currentIndex(navStack), 0);
        row = xfiListRowOf(navList, "sub");
        XQ_REQUIRE(row > 0);
        XThread_msleep(450); /* 同上去伪窗口：避免上一激活/换目录残留吞本次。 */
        XAbstractItemView_doubleClicked_signal((XAbstractItemView*)navList,
                                               row, 0);
        XSnprintf(subPath, sizeof(subPath), "%s/sub", dirPath);
        sub = XFileDialog_directory(nav);
        XQ_CHECK(xfiTakeEq(sub, subPath));
        /* 仍在打开态（进目录不关窗），且两视图已按新目录重列。 */
        XQ_CHECK(XWidget_isVisible((XWidget*)nav));
        XQ_CHECK(xfiListRowOf(navList, "a.txt") < 0); /* sub 为空目录。 */
        /* ③ List 键盘激活（Enter 同为基类 activated(row,col)）：空目录只剩
         * 行 0 上级目录，激活即回上级（进目录换了布局 ⇒ 等过去伪 400ms）。 */
        XQ_EQ_I64(xfiListRowCount(navList), 1);
        XThread_msleep(450);
        XAbstractItemView_activated_signal((XAbstractItemView*)navList, 0, 0);
        {
            XString* back = XFileDialog_directory(nav);
            XQ_CHECK(xfiTakeEq(back, dirPath));
        }
        XQ_CHECK(xfiListRowOf(navList, "a.txt") > 0); /* 回上级后条目复原。 */
        XWidget_hide((XWidget*)nav);
        XClassDelete(nav);
    }

    /* ③ List 多选（ExistingFiles）收集与 OK 结算：与 Detail 同口径。 */
    XFileDialog_setDirectory(multi, dir);
    XFileDialog_setFileMode(multi, XFileDialog_ExistingFiles);
    XFileDialog_setViewMode(multi, XFileDialogViewMode_List);
    XWidget_show((XWidget*)multi);
    list = (XListView*)xfiChild(multi, "qt_file_dialog_list_view");
    ok = xfiChild(multi, "qt_file_dialog_ok");
    XQ_REQUIRE(list != NULL && ok != NULL);
    /* ExistingFiles ⇒ ExtendedSelection（两视图同设，同 Qt :1698-1701）。 */
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)list),
              XAbstractItemViewSelectionMode_ExtendedSelection);
    {
        int rowA = xfiListRowOf(list, "a.txt");
        int rowB = xfiListRowOf(list, "b.log");
        char wantA[512];
        char wantB[512];
        XQ_REQUIRE(rowA > 0 && rowB > 0);
        XAbstractItemView_setCurrentIndex((XAbstractItemView*)list, rowA, 0);
        sm = XAbstractItemView_selectionModel((XAbstractItemView*)list);
        XQ_REQUIRE(sm != NULL);
        XQ_CHECK(XItemSelectionModel_select(
            sm, rowB, 0, XItemSelectionModelSelectionFlag_Select));
        XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
        /* 单击其中一行：多选集合不因最后单击收窄。 */
        XAbstractItemView_clicked_signal((XAbstractItemView*)list, rowA, 0);
        files = XFileDialog_selectedFiles(multi);
        XQ_EQ_I64(xfiListCount(files), 2);
        XSnprintf(wantA, sizeof(wantA), "%s/a.txt", dirPath);
        XSnprintf(wantB, sizeof(wantB), "%s/b.log", dirPath);
        XQ_CHECK(xfiListAtEq(files, 0, wantA));
        XQ_CHECK(xfiListAtEq(files, 1, wantB));
        if (files) XClassDelete((XClass*)files);
        /* 多选跨视图同步（切页按路径同步，多选同量）：List→Detail 后
         * 两行仍在树选区，再切回 List 两行仍在列表选区。 */
        {
            XTreeWidget* treeM = (XTreeWidget*)xfiChild(
                multi, "qt_file_dialog_view");
            XItemSelectionModel* smT;
            XQ_REQUIRE(treeM != NULL);
            XFileDialog_setViewMode(multi, XFileDialogViewMode_Detail);
            smT = XAbstractItemView_selectionModel((XAbstractItemView*)treeM);
            XQ_REQUIRE(smT != NULL);
            XQ_EQ_I64(XItemSelectionModel_selectedCount(smT), 2);
            XQ_CHECK(XItemSelectionModel_isSelected(smT, rowA, 0));
            XQ_CHECK(XItemSelectionModel_isSelected(smT, rowB, 0));
            /* 视图级当前行同步（源视图当前行=rowA）。 */
            XQ_EQ_I64(XAbstractItemView_currentRow(
                          (XAbstractItemView*)treeM), rowA);
            XFileDialog_setViewMode(multi, XFileDialogViewMode_List);
            XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
            XQ_CHECK(XItemSelectionModel_isSelected(sm, rowA, 0));
            XQ_CHECK(XItemSelectionModel_isSelected(sm, rowB, 0));
            XQ_EQ_I64(XAbstractItemView_currentRow((XAbstractItemView*)list),
                      rowA);
        }
        /* OK 收口：选中行全量进 selectedFiles 并逐个存在性校验。 */
        XAbstractButton_clicked_signal((XAbstractButton*)ok, false);
        XQ_CHECK(!XWidget_isVisible((XWidget*)multi));
        XQ_EQ_I64(XDialog_result((XDialog*)multi), (int)XDialogCode_Accepted);
        files = XFileDialog_selectedFiles(multi);
        XQ_EQ_I64(xfiListCount(files), 2);
        XQ_CHECK(xfiListAtEq(files, 0, wantA));
        XQ_CHECK(xfiListAtEq(files, 1, wantB));
        if (files) XClassDelete((XClass*)files);
    }

    XClassDelete((XClass*)dir);
    XClassDelete(dlg);
    XClassDelete(multi);
    xfiRemoveSample(dirPath);
}

/* ============ B3-filedlg ⑤ saveState/restoreState 的 viewMode 与页 ====
 * Qt：saveState 写 `qint32(viewMode())`（qfiledialog.cpp:448），
 * restoreState 读回后 `setViewMode(...)`（:493）⇒ 恢复后当前页随存档。 */

XQ_TEST(XFileDialogInstance, dualViewStateRestoresViewMode)
{
    const char* dirPath = xfiTmpDir("xfi_instance_dual_state");
    XFileDialog* a = XFileDialog_create(NULL, 0);
    XFileDialog* b = XFileDialog_create(NULL, 0);
    XByteArray* state = NULL;
    XString* dir = NULL;
    XStackedWidget* stackB;

    XQ_REQUIRE(a != NULL && b != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));
    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(a, dir);
    XFileDialog_setDirectory(b, dir);

    /* a：先按缺省 Detail 建树，再运行期切到 List（存档取当前页派生值）。 */
    XWidget_show((XWidget*)a);
    XQ_REQUIRE(xfiStackOf(a) != NULL);
    XQ_EQ_I64(XFileDialog_viewMode(a), XFileDialogViewMode_Detail);
    XFileDialog_setViewMode(a, XFileDialogViewMode_List);
    XQ_EQ_I64(XStackedWidget_currentIndex(xfiStackOf(a)), 0);
    state = XByteArray_create();
    XQ_REQUIRE(state != NULL);
    XFileDialog_saveState(a, state);
    XQ_CHECK(XByteArray_size_base((const XVector*)state) > 0);

    /* b：Detail 页在场，restore 后 viewMode/当前页/可见态一致。 */
    XWidget_show((XWidget*)b);
    stackB = xfiStackOf(b);
    XQ_REQUIRE(stackB != NULL);
    XQ_EQ_I64(XStackedWidget_currentIndex(stackB), 1);
    XQ_CHECK(XFileDialog_restoreState(b, state));
    XQ_EQ_I64(XFileDialog_viewMode(b), XFileDialogViewMode_List);
    XQ_EQ_I64(XStackedWidget_currentIndex(stackB), 0);
    XQ_CHECK(XWidget_isVisible(
        (XWidget*)xfiChild(b, "qt_file_dialog_list_view")));
    XQ_CHECK(!XWidget_isVisible((XWidget*)xfiChild(b, "qt_file_dialog_view")));
    /* 恢复目录同样落到两视图（同源刷新）。 */
    XQ_CHECK(xfiTreeHasRow((XTreeWidget*)xfiChild(b, "qt_file_dialog_view"),
                           "a.txt"));
    XQ_CHECK(xfiListRowOf(
                 (XListView*)xfiChild(b, "qt_file_dialog_list_view"),
                 "a.txt") > 0);

    XClassDelete((XClass*)state);
    XClassDelete((XClass*)dir);
    XWidget_hide((XWidget*)a);
    XWidget_hide((XWidget*)b);
    XClassDelete(a);
    XClassDelete(b);
    xfiRemoveSample(dirPath);
}

/* ==================== ⑦ exec：阻塞到收口（应用模态，XDialog 口径） ====
 * Qt QFileDialog 无自有 exec，继承 QDialog::exec（阻塞事件循环直到
 * done()）。X 侧同口径复用 XDialog_exec；本用例以定时器探针在 exec
 * 循环内调用 accept 收口，并挂 3s 兜底 reject —— 收口失效时用例判失败
 * 而不是挂死（对齐 XObjectAlignTest 的 timer driver 反挂死模式）。 */

XCLASS_DEFINE_BEGING(XFiExecDriver)
XCLASS_DEFINE_EXTEND_END(XFiExecDriver, XObject)

typedef struct XFiExecDriver
{
    XObject m_base;            /**< 基类；必须是第一个成员。 */
    XFileDialog* m_dialog;     /**< 目标对话框（借用）。 */
    XTimerId m_acceptId;       /**< 20ms：exec 循环内 accept。 */
    XTimerId m_backstopId;     /**< 3000ms：兜底 reject（防挂死）。 */
    int m_acceptHits;          /**< accept 定时器命中次数。 */
    int m_backstopHits;        /**< 兜底定时器命中次数。 */
} XFiExecDriver;

static void VXFiExecDriver_timerEvent(XObject* self, XTimerEvent* event)
{
    XFiExecDriver* driver = (XFiExecDriver*)self;
    XTimerId id = XTimerEvent_timerId(event);
    XEvent_accept((XEvent*)event);
    if (!driver) return;
    if (id == driver->m_acceptId) {
        ++driver->m_acceptHits;
        if (driver->m_dialog)
            XFileDialog_accept(driver->m_dialog);
        return;
    }
    if (id == driver->m_backstopId) {
        ++driver->m_backstopHits;
        if (driver->m_dialog)
            XDialog_reject((XDialog*)driver->m_dialog);
    }
}

static XVtable* XFiExecDriver_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XFiExecDriver)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXFiExecDriver_timerEvent);
    return XVTABLE_DEFAULT;
}

static XFiExecDriver* XFiExecDriver_create(void)
{
    XFiExecDriver* d = (XFiExecDriver*)XMemory_malloc(
        sizeof(XFiExecDriver), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!d) return NULL;
    XObject_init(&d->m_base);
    XClassGetVtable(d) = XFiExecDriver_class_init();
    Set_Class_Memory(d, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(d, true);
    d->m_dialog = NULL;
    d->m_acceptId = XTIMER_INVALID_ID;
    d->m_backstopId = XTIMER_INVALID_ID;
    d->m_acceptHits = 0;
    d->m_backstopHits = 0;
    return d;
}

XQ_TEST(XFileDialogInstance, execBlocksUntilAccept)
{
    const char* dirPath = xfiTmpDir("xfi_instance_exec");
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XFiExecDriver* driver = NULL;
    XString* dir = NULL;
    XString* p = NULL;
    char path[512];
    int result;
    XQ_REQUIRE(dlg != NULL);
    xfiRemoveSample(dirPath);
    XQ_REQUIRE(xfiMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XSnprintf(path, sizeof(path), "%s/a.txt", dirPath);
    p = XString_create_utf8(path);
    XQ_REQUIRE(p != NULL);
    XFileDialog_selectFile(dlg, p);
    XClassDelete((XClass*)p);

    driver = XFiExecDriver_create();
    XQ_REQUIRE(driver != NULL);
    driver->m_dialog = dlg;
    driver->m_acceptId = XObject_startTimer((XObject*)driver, 20,
                                            XTimerType_CoarseTimer);
    driver->m_backstopId = XObject_startTimer((XObject*)driver, 3000,
                                              XTimerType_CoarseTimer);
    XQ_REQUIRE(driver->m_acceptId != XTIMER_INVALID_ID);
    XQ_REQUIRE(driver->m_backstopId != XTIMER_INVALID_ID);

    /* exec 阻塞返回：accept 在循环内收口 ⇒ Accepted(1)。 */
    result = XDialog_exec((XDialog*)dlg);
    XQ_EQ_I64(result, (int)XDialogCode_Accepted);
    XQ_EQ_I64(driver->m_acceptHits, 1);
    XQ_EQ_I64(driver->m_backstopHits, 0);
    /* exec 首显同样装配控件树（show 路径统一）。 */
    XQ_CHECK(xfiChild(dlg, "qt_file_dialog_view") != NULL);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));

    XObject_killTimer((XObject*)driver, driver->m_acceptId);
    XObject_killTimer((XObject*)driver, driver->m_backstopId);
    driver->m_dialog = NULL;
    XClassDelete((XClass*)driver);
    XClassDelete(dlg);
    xfiRemoveSample(dirPath);
}

/**
 * @brief 侧栏（裸 XListView）内的 Return/Enter **不落对话框默认按钮**
 *        （[B23 base-keys 连带] 回归锁）。
 * @details 真值依据（Qt 6.8.3 源码）：文件对话框两视图 keyPressEvent 一律
 *          `e->accept()` 收口（QFileDialogListView/QFileDialogTreeView，
 *          qfiledialog.cpp:4106-4118/:4137-4149），防键到对话框默认按钮。
 *          X 侧基类 Return/Enter 已改「发 activated + ignore」（B23 对齐
 *          qabstractitemview.cpp:2544-2554）⇒ 裸 XListView 侧栏的回车沿
 *          父链上抛；VXFileDialog_keyPressEvent（XFileDialog.c，B23 新增）
 *          在焦点落侧栏内时接受，XDialog 的 Return→默认按钮分支
 *          （XDialog.c:908-930）不得触发 ⇒ 对话框 result 保持非 Accepted。
 *          改前口径（基类 Return accept 消费）下事件到不了对话框，本用例
 *          同样通过；本用例锁的是**新链路**（ignore 上抛 → 对话框收口）
 *          不把回车漏给默认按钮。
 */
XQ_TEST(XFileDialogInstance, navListReturnDoesNotHitDefaultButton)
{
    XFileDialog* dlg;
    XListView* nav;
    XKeyEvent enter;
    XQ_REQUIRE(1);
    dlg = XFileDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);
    XWidget_show((XWidget*)dlg); /* SHOW 装配控件树（show 路径统一）。 */
    nav = (XListView*)xfiChild(dlg, "qt_file_dialog_sidebar");
    XQ_REQUIRE(nav != NULL);

    /* 焦点落侧栏 → 全链路投递 Return（基类 ignore 上抛 → 对话框收口）。 */
    XWidget_setFocus((XWidget*)nav);
    XQ_CHECK(XWidget_focusWidget((XWidget*)dlg) == (XWidget*)nav);
    XKeyEvent_init(&enter, XEVENT_TYPE_KEY_PRESS, XKey_Return,
                   XKeyboardModifier_NoModifier);
    (void)XCoreApplication_sendEvent((XObject*)nav, (XEvent*)&enter);
    /* 默认按钮不得被点击（改前链路会经 XDialog Return 分支点 OK）。 */
    XQ_CHECK(XDialog_result((XDialog*)dlg) != (int)XDialogCode_Accepted);
    /* Enter 同口径。 */
    XKeyEvent_init(&enter, XEVENT_TYPE_KEY_PRESS, XKey_Enter,
                   XKeyboardModifier_NoModifier);
    (void)XCoreApplication_sendEvent((XObject*)nav, (XEvent*)&enter);
    XQ_CHECK(XDialog_result((XDialog*)dlg) != (int)XDialogCode_Accepted);

    /* 焦点在对话框本体（非侧栏）时，Return 仍走 XDialog 缺省分支
     * （默认按钮路径不受本收口影响）——焦点移出侧栏后重投。 */
    XWidget_setFocus((XWidget*)dlg);
    XKeyEvent_init(&enter, XEVENT_TYPE_KEY_PRESS, XKey_Return,
                   XKeyboardModifier_NoModifier);
    (void)XCoreApplication_sendEvent((XObject*)dlg, (XEvent*)&enter);
    XQ_CHECK(XWidget_isVisible((XWidget*)dlg)); /* 对话框未被本用例关闭。 */
    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

#endif /* XFILE_ON && XDIR_ON */

#endif /* XGUI_ON && XWIDGET_ON && XDIALOG_ON */
