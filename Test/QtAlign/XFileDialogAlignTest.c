/**
 * @file       XFileDialogAlignTest.c
 * @brief      XFileDialog × Qt 6.8 QFileDialog 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qfiledialog.h
 *             与 Qt 6.8 源码 src/widgets/dialogs/qfiledialog.cpp（jsdelivr
 *             v6.8.0 原文），关键行为用本机 Qt 6.8.0（QT_QPA_PLATFORM=
 *             offscreen）探针实测：
 *             - 构造默认 fileMode=AnyFile(0)、acceptMode=AcceptOpen(0)、
 *               options=0（F0，qfiledialog.cpp:2921 `setFileMode(AnyFile)`）；
 *               viewMode=Detail（qfiledialog.cpp:166 文档 + 本机 Qt 6.8
 *               探针 F0 实测 0=Detail）；
 *             - 构造缺省 nameFilters==["All Files (*)"]、selectedNameFilter
 *               同值（qplatformdialoghelper.cpp:587-603；探针 F0）；
 *             - 无选择且 fileMode 不是 ExistingFile/ExistingFiles 时
 *               selectedFiles 回落当前目录（qfiledialog.cpp:1291-1306；
 *               探针 F0/F5）；
 *             - selectFile 为**替换**语义并按当前目录补全绝对路径，空串
 *               忽略（qfiledialog.cpp:1058-1098；探针 F7）；
 *             - setNameFilters 整体替换后当前选中过滤器取**首条**
 *               （qfiledialog.cpp:1409-1436 `useNameFilter(0)`；F1 实测
 *               selectedNameFilter=="Text (*.txt)"），空列表则清空；
 *               逐条先经 `QString::simplified()` 规范化
 *               （qfiledialog.cpp:1420-1421；锁
 *               setNameFiltersSimplifiesWhitespace）；
 *             - selectNameFilter 只对**列表内**过滤器生效（qfiledialog.cpp:
 *               1449-1475 findText 判定；F2 未知过滤器不改状态、F3 已知
 *               过滤器切换）；
 *             - 静态 `_3` 重载的 selectedFilter **输入**选中与 options
 *               传递（qfiledialog.cpp:2143-2144/:2255-2256/:2486-2487）；
 *             - 静态入口 selectedFilter 出参**两路口径**（2026-11-29
 *               file-dialog 波锁）：GUI 路径只在 Accepted 写出（取消
 *               保留调用方传入值，qfiledialog.cpp:2146-2148/:2258-2260/
 *               :2489-2491）；无 GUI 桩路径维持自有约定（旧入口置 0、
 *               `_3`/`_4` 回填初始过滤器下标）——本文件无头宿主锁桩侧；
 *               GUI 取消交互断言登记在 GUI 宿主套件
 *               Test/XGuiDemo/xgui_demo_apitest_dialogs.c 5b 小节
 *               （定时器驱动真实模态框：改选过滤器→取消→出参=哨兵）；
 *             - history() 全对齐（2026-11-29 file-dialog 波定稿）：构造期
 *               directory 取 cwd（qfiledialog.cpp:2628-2642）⇒ 未导航时
 *               history() 也至少含当前目录；之后按 contains 判重追加
 *               当前根目录（qfiledialog.cpp:1892-1903；本库无原生对话框
 *               ⇒ Qt usingWidgets() 门恒真，不按 m_ffBuilt 分叉）；
 *             - MIME 过滤器族（2026-11-27 锁）：setMimeTypeFilters 逐 MIME
 *               生成名称过滤器并选中首条（qfiledialog.cpp:1531-1544 /
 *               :1563-1574 / :1437），selectedMimeTypeFilter 由当前名称
 *               过滤器反推（:1616-1635），未知 MIME 不进 nameFilters 但仍
 *               登记；
 *             - XAbstractFileIconProvider（2026-11-27 锁）：provider 图标
 *               覆盖 XStyle 条目装饰、空图标回落 XStyle、撤销后回落同一张
 *               固定图；DontUseCustomDirectoryIcons 下发 provider options
 *               （qfiledialog.cpp:794-799 / :1946-1956）；
 *             - proxyModel 默认 NULL、视图实际模型优先（qfiledialog.cpp:
 *               :517 / :3215-3219）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XDIALOG_ON

#include "XFileDialog.h"
#include "XDialog.h"
#include "XSystem.h" /* [2026-12-02 测试隔离] XSystem_pid：每进程唯一临时文件名。 */
#include "XWidget.h"
#include "XObject.h"
#include "XString.h"
#include "XStringList.h"
#include "XByteArray.h"
#include "XClass.h"
#include "XGuiApplication.h" /* xfdHeadlessHost：_3 静态用例的宿主判定 */
#include "XFileSystem_config.h"
/* P3-37~47 断言所需控件类型（实例控件树/委托/枚举位集）。 */
#include "XTreeWidget.h"
#include "XListView.h"
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XComboBox.h"
#include "XLabel.h"
#include "XAbstractButton.h"
#include "XItemDelegate.h"
#include "XLineEdit.h"     /* Options 消费：文件名输入只读态断言 */
#include "XPainter.h"      /* 委托 Paint 探针签名 */
#include "XStyleOption.h"  /* XStyleOptionViewItem（委托选项） */
#include "XImage.h"        /* XWidget_grab 产物 / 条目装饰图 */
#include "XIcon.h"         /* 图标提供者虚槽产物（provider 覆盖 Style 锁） */
#include "XPixmap.h"       /* provider 测试图标像素图 */
#include "XPixmapCache.h"  /* provider 图标渲染落全局像素图缓存，收尾清理（防泄漏门误报） */
#include "XColor.h"        /* XImage_pixelColor 产物取 RGB */
#include "XStringUtils.h" /* XSnprintf（格式化纪律：经 StringUtils） */

/* [2026-11-18 平台化夹具] 下面两个用例的夹具原先写死 POSIX 路径
 *   （/tmp、/var、/etc），在 Windows 主机上必红（**基线自带债**，非合并
 *   引入；a4d9af05 同款红）。两条根因都在产品侧口径上：
 *   ① 侧栏点击走 `xff_cdEx`：目标目录**不可枚举**（不存在/不可读）时
 *      **回退家目录**（XFileDialog.c:2333）⇒ Windows 上 "/var" 不存在
 *      ⇒ 跳到家目录 ⇒「点第 2 行跳到 /var」的断言必红；
 *   ② 目录状态统一**绝对路径**（`xff_absPath`，XFileDialog.c:2342）⇒
 *      地址下拉显示的是绝对形式，Windows 上与写死的 POSIX 串不等。
 *   ⇒ 夹具改成「平台上真实存在、且已是绝对形式」的三个目录，断言随之
 *      平台化（末段名取路径末段，实现侧同时认 '/' 与 '\\'）。 */
#if defined(_WIN32)
#define XFD_DIR_A       "C:\\Windows"             /* 存在、绝对 */
#define XFD_DIR_B       "C:\\Windows\\System32"   /* 存在、绝对 */
#define XFD_DIR_C       "C:\\Windows\\Fonts"      /* 存在、绝对 */
#define XFD_NAME_A      "Windows"
#define XFD_NAME_B      "System32"
#else
#define XFD_DIR_A       "/tmp"
#define XFD_DIR_B       "/var"
#define XFD_DIR_C       "/etc"
#define XFD_NAME_A      "tmp"
#define XFD_NAME_B      "var"
#endif

#if XFILE_ON && XDIR_ON
#include "XDir.h"
#endif

/** @brief 取列表元素数（借用列表）。 */
static int64_t xfdCount(const XStringList* list)
{
    if (!list) return 0;
    return XStringList_size_base((const XContainer*)list);
}

/** @brief 空串安全转换：本库 XString_toUtf8 对空串返回 NULL。 */
static const char* xfdCStr(const char* s)
{
    return s ? s : "";
}

/** @brief 判断列表下标元素是否等于给定 UTF-8 文本。 */
static bool xfdAtEq(const XStringList* list, int64_t index, const char* utf8)
{
    const XString* item;
    if (!list || !utf8) return false;
    item = (const XString*)(const void*)XStringList_at_base(
        (const XVector*)list, index);
    if (!item) return false;
    return strcmp(xfdCStr(XString_toUtf8(item)), utf8) == 0;
}

/** @brief 消费一个堆上 XString 并判断其 UTF-8 内容（失败也释放）。 */
static bool xfdTakeEq(XString* text, const char* utf8)
{
    bool same;
    if (!text || !utf8) {
        if (text) XClassDelete((XClass*)text);
        return false;
    }
    same = strcmp(xfdCStr(XString_toUtf8(text)), utf8) == 0;
    XClassDelete((XClass*)text);
    return same;
}

/** @brief 无头宿主判定：只有「无 XGuiApplication」时静态便捷入口才不
 *  进真实模态循环（XFileDialog.c 的 xff_guiReady 取反）。
 *  @details 本文件 `_3` 用例靠桩路径 outDialog 回执断言静态参数落地；
 *  交互式 Test 菜单宿主有 XGuiApplication ⇒ 调 `_3` 会真实弹窗等待
 *  用户，故这些用例在交互宿主直接跳过（无头 `--test qt-align` 宿主
 *  只建 XCoreApplication，用例正常执行）。 */
static bool xfdHeadlessHost(void)
{
    return XGuiApplication_instance() == NULL;
}

/* ==================== ① 构造默认值 ==================== */

XQ_TEST(XFileDialog, constructorDefaults)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStringList* filters;
    XStringList* files;
    XQ_REQUIRE(dlg != NULL);

    /* 实测 F0：fileMode=0（AnyFile）、acceptMode=0（AcceptOpen）、
     * options=0（qfiledialog.cpp:2921 + 属性文档 :1678）；viewMode 缺省
     * Detail（qfiledialog.cpp:166，本机 6.8 探针 F0 实测 0）。 */
    XQ_EQ_I64(XFileDialog_fileMode(dlg), XFileDialog_AnyFile);
    XQ_EQ_I64(XFileDialog_acceptMode(dlg), XFileDialog_AcceptOpen);
    XQ_EQ_I64(XFileDialog_viewMode(dlg), XFileDialogViewMode_Detail);
    XQ_EQ_I64(XFileDialog_options(dlg), 0);
    XQ_CHECK(!XFileDialog_testOption(dlg,
                                     XFileDialog_DontUseNativeDialog));

    /* 缺省 nameFilters==["All Files (*)"]、selectedNameFilter 同值
     * （qplatformdialoghelper.cpp:587-603；探针 F0）。 */
    filters = XFileDialog_nameFilters(dlg);
    XQ_EQ_I64(xfdCount(filters), 1);
    XQ_CHECK(xfdAtEq(filters, 0, "All Files (*)"));
    if (filters) XClassDelete((XClass*)filters);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), "All Files (*)"));

    /* 无选择 + AnyFile：selectedFiles 回落当前目录（qfiledialog.cpp:
     * 1291-1306；探针 F0）。裁剪构建（XDIR_ON=0）取不到当前目录，
     * 回落为空列表。 */
    files = XFileDialog_selectedFiles(dlg);
#if XFILE_ON && XDIR_ON
    XQ_EQ_I64(xfdCount(files), 1);
    {
        XString* cwd = XDir_currentPath();
        if (cwd) {
            XQ_CHECK(xfdAtEq(files, 0, xfdCStr(XString_toUtf8(cwd))));
            XClassDelete((XClass*)cwd);
        }
    }
#else
    XQ_EQ_I64(xfdCount(files), 0);
#endif
    if (files) XClassDelete((XClass*)files);

    /* ExistingFile 模式无选择：空列表（探针 F5）；selectedFile 同口径。 */
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    files = XFileDialog_selectedFiles(dlg);
    XQ_EQ_I64(xfdCount(files), 0);
    if (files) XClassDelete((XClass*)files);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedFile(dlg), ""));
    XFileDialog_setFileMode(dlg, XFileDialog_AnyFile);

    /* 构造即带缺省目录 = cwd（Qt QFileDialogArgs 空 URL 落 lastVisited/
       currentPath，qfiledialog.cpp:2628-2642；2026-11-27 T 批复核订正）。 */
    {
        XString* d = XFileDialog_directory(dlg);
        const char* u8 = d ? XString_toUtf8(d) : NULL;
        XQ_CHECK_MSG(u8 != NULL && u8[0] != '\0',
                     "构造后 directory() 应为非空 cwd（Qt 口径）");
        if (d) XClassDelete((XClass*)d);
    }

    XClassDelete(dlg);
}

/* ==================== ①-2 构造参数（Qt 4 参构造） ====================
 * 对标 Qt QFileDialog(parent, caption, directory, filter)
 * （qfiledialog.cpp:345-356）+ QFileDialogPrivate::init 的应用次序
 * （:2911-2915 标题、:2922-2923 过滤器、:2924 目录）：构造后三项即就位，
 * 且空串口径照 Qt（caption/filter 空串跳过、保留缺省）。 */

XQ_TEST(XFileDialog, constructorArgsApplyCaptionFilterDirectory)
{
    XFileDialog* dlg;
    XStringList* filters;
    const XString* title;

    dlg = XFileDialog_create_2(NULL, 0, "打开文件", XFD_DIR_A,
                               "文本 (*.txt);;全部 (*)");
    XQ_REQUIRE(dlg != NULL);
    /* ① 标题 → windowTitle（Qt :2911-2915 setWindowTitle）。 */
    title = XWidget_windowTitle((XWidget*)dlg);
    XQ_CHECK(title != NULL);
    XQ_EQ_STR(xfdCStr(title ? XString_toUtf8(title) : NULL), "打开文件");
    /* ② 过滤器 → nameFilter（Qt :2922-2923 setNameFilter，";;" 拆分）。 */
    filters = XFileDialog_nameFilters(dlg);
    XQ_EQ_I64(xfdCount(filters), 2);
    XQ_CHECK(xfdAtEq(filters, 0, "文本 (*.txt)"));
    XQ_CHECK(xfdAtEq(filters, 1, "全部 (*)"));
    if (filters) XClassDelete((XClass*)filters);
    /* setNameFilter 后首条即选中（Qt useNameFilter(0)）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), "文本 (*.txt)"));
    /* ③ 目录 → directory（Qt :2924 setDirectoryUrl→setDirectory）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_directory(dlg), XFD_DIR_A));
    /* 构造参数不改变其余缺省（fileMode/acceptMode/options）。 */
    XQ_EQ_I64(XFileDialog_fileMode(dlg), XFileDialog_AnyFile);
    XQ_EQ_I64(XFileDialog_acceptMode(dlg), XFileDialog_AcceptOpen);
    XQ_EQ_I64(XFileDialog_options(dlg), 0);
    XClassDelete(dlg);

    /* 栈实例 init_2 同源（create_ex_2 = init_2 + 堆标志）；filter 给 NULL
     * = Qt `if (!args.filter.isEmpty())` 跳过 ⇒ 缺省 "All Files (*)"
     * 必须保留（不是空列表）。 */
    {
        XFileDialog stackDlg;
        XFileDialog_init_2(&stackDlg, NULL, 0, "另存为", XFD_DIR_B, NULL);
        title = XWidget_windowTitle((XWidget*)&stackDlg);
        XQ_CHECK(title != NULL);
        XQ_EQ_STR(xfdCStr(title ? XString_toUtf8(title) : NULL), "另存为");
        filters = XFileDialog_nameFilters(&stackDlg);
        XQ_EQ_I64(xfdCount(filters), 1);
        XQ_CHECK(xfdAtEq(filters, 0, "All Files (*)"));
        if (filters) XClassDelete((XClass*)filters);
        XQ_CHECK(xfdTakeEq(XFileDialog_directory(&stackDlg), XFD_DIR_B));
        XClassDeinit((XClass*)&stackDlg);
    }
}

/* ==================== ② 名称过滤器选择语义（F1~F3） ==================== */

XQ_TEST(XFileDialog, nameFilterSelection)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStringList* filters;
    XString* f;
    XQ_REQUIRE(dlg != NULL);
    filters = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(filters != NULL);
    {
        XString* a = XString_create_utf8("Text (*.txt)");
        XString* b = XString_create_utf8("All (*)");
        XQ_REQUIRE(a != NULL && b != NULL);
        XStringList_push_back_move_base((XVector*)filters, a);
        XStringList_push_back_move_base((XVector*)filters, b);
        XClassDelete((XClass*)a);
        XClassDelete((XClass*)b);
    }

    /* 实测 F1：setNameFilters 后选中首条（useNameFilter(0)）。 */
    XFileDialog_setNameFilters(dlg, filters);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "Text (*.txt)"));

    /* 实测 F2：列表外过滤器不改变选中。 */
    f = XString_create_utf8("Nope (*.zzz)");
    XQ_REQUIRE(f != NULL);
    XFileDialog_selectNameFilter(dlg, f);
    XClassDelete((XClass*)f);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "Text (*.txt)"));

    /* 实测 F3：列表内过滤器切换成功。 */
    f = XString_create_utf8("All (*)");
    XQ_REQUIRE(f != NULL);
    XFileDialog_selectNameFilter(dlg, f);
    XClassDelete((XClass*)f);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), "All (*)"));

    /* 空列表清空选中（本机 Qt 6.8 实测 setNameFilters(空) 后为 ""）。 */
    XFileDialog_setNameFilters(dlg, NULL);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), ""));
    {
        XStringList* got = XFileDialog_nameFilters(dlg);
        XQ_EQ_I64(xfdCount(got), 0);
        if (got) XClassDelete((XClass*)got);
    }

    XClassDelete((XClass*)filters);
    XClassDelete(dlg);
}

/* ==================== ③ setNameFilter 的 ";;" 拆分 ==================== */

XQ_TEST(XFileDialog, setNameFilterSplit)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XString* filter;
    XStringList* got;
    XQ_REQUIRE(dlg != NULL);

    /* 对标 qfiledialog.cpp:1363-1367 setNameFilter = setNameFilters(
     * qt_make_filter_list(filter))——按 ";;" 拆分，首条成为选中。 */
    filter = XString_create_utf8("图片 (*.png);;文本 (*.txt)");
    XQ_REQUIRE(filter != NULL);
    XFileDialog_setNameFilter(dlg, filter);
    XClassDelete((XClass*)filter);

    got = XFileDialog_nameFilters(dlg);
    XQ_EQ_I64(xfdCount(got), 2);
    XQ_CHECK(xfdAtEq(got, 0, "图片 (*.png)"));
    XQ_CHECK(xfdAtEq(got, 1, "文本 (*.txt)"));
    if (got) XClassDelete((XClass*)got);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "图片 (*.png)"));

    XClassDelete(dlg);
}

/* ==================== ③b setNameFilters 逐条 simplified() ====================
 * Qt 6.8.3 原文（qfiledialog.cpp:1415-1423 setNameFilters）：
 *   QStringList cleanedFilters;
 *   cleanedFilters.reserve(filters.size());
 *   for (const QString &filter : filters)
 *       cleanedFilters << filter.simplified();
 *   d->options->setNameFilters(cleanedFilters);
 * -> nameFilters() 回读、selectedNameFilter 首条（:1437 useNameFilter(0)）
 * 与 selectNameFilter 命中全部基于规范化串；setNameFilter 走同一漏斗
 * （:1369-1372 委托 setNameFilters）。旧实现原样深拷贝 -> 回读带首尾/
 * 连续空白，且 selectNameFilter 按原串命中口径与回读不一致。 */

XQ_TEST(XFileDialog, setNameFiltersSimplifiesWhitespace)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStringList* filters;
    XStringList* got;
    XString* f;
    XQ_REQUIRE(dlg != NULL);

    filters = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(filters != NULL);
    XStringList_push_back_utf8(filters, "  Text \t (*.txt)  ");
    XStringList_push_back_utf8(filters, "\n All   files (*.bin)\t");
    XFileDialog_setNameFilters(dlg, filters);
    XClassDelete((XClass*)filters);

    /* ① 回读逐条 simplified：去首尾空白、内部连续空白折叠单空格
     *    （旧实现原样拷贝 -> 回读仍带空白，本条先红后绿）。 */
    got = XFileDialog_nameFilters(dlg);
    XQ_REQUIRE(got != NULL);
    XQ_EQ_I64(xfdCount(got), 2);
    XQ_CHECK(xfdAtEq(got, 0, "Text (*.txt)"));
    XQ_CHECK(xfdAtEq(got, 1, "All files (*.bin)"));
    XClassDelete((XClass*)got);

    /* ② 选中首条取 cleanedFilters[0]（useNameFilter(0)，:1437）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), "Text (*.txt)"));

    /* ③ selectNameFilter 以规范化串命中（旧实现列表是原串 -> 不命中）。 */
    f = XString_create_utf8("All files (*.bin)");
    XQ_REQUIRE(f != NULL);
    XFileDialog_selectNameFilter(dlg, f);
    XClassDelete((XClass*)f);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "All files (*.bin)"));

    /* ④ setNameFilter 同一漏斗（:1369-1372）：拆分出的每段也 simplified。 */
    f = XString_create_utf8("  A  (*.a)  ;;  B   (*.b)\t");
    XQ_REQUIRE(f != NULL);
    XFileDialog_setNameFilter(dlg, f);
    XClassDelete((XClass*)f);
    got = XFileDialog_nameFilters(dlg);
    XQ_REQUIRE(got != NULL);
    XQ_EQ_I64(xfdCount(got), 2);
    XQ_CHECK(xfdAtEq(got, 0, "A (*.a)"));
    XQ_CHECK(xfdAtEq(got, 1, "B (*.b)"));
    XClassDelete((XClass*)got);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), "A (*.a)"));

    XClassDelete(dlg);
}

/* ==================== ④ fileMode / acceptMode / 选项往返 ==================== */

XQ_TEST(XFileDialog, modeAndOptionsRoundTrip)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);

    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XQ_EQ_I64(XFileDialog_fileMode(dlg), XFileDialog_ExistingFile);
    XFileDialog_setFileMode(dlg, XFileDialog_Directory);
    XQ_EQ_I64(XFileDialog_fileMode(dlg), XFileDialog_Directory);

    XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptSave);
    XQ_EQ_I64(XFileDialog_acceptMode(dlg), XFileDialog_AcceptSave);

    /* 选项位值与 Qt::Option 一致（qfiledialog.h:43-56）。 */
    XFileDialog_setOption(dlg, XFileDialog_DontConfirmOverwrite, true);
    XQ_CHECK(XFileDialog_testOption(dlg,
                                    XFileDialog_DontConfirmOverwrite));
    XFileDialog_setOption(dlg, XFileDialog_ReadOnly, true);
    XQ_EQ_I64(XFileDialog_options(dlg),
              (XFileDialog_DontConfirmOverwrite | XFileDialog_ReadOnly));
    XFileDialog_setOption(dlg, XFileDialog_DontConfirmOverwrite, false);
    XQ_CHECK(!XFileDialog_testOption(dlg,
                                     XFileDialog_DontConfirmOverwrite));
    XQ_EQ_I64(XFileDialog_options(dlg), XFileDialog_ReadOnly);

    XClassDelete(dlg);
}

/* ==================== ⑤ selectFile 替换 + 路径补全（F7） ============== */

XQ_TEST(XFileDialog, selectFileReplacesAndResolves)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XString* a;
    XString* b;
    XStringList* files;
    XQ_REQUIRE(dlg != NULL);

    /* 目录 "doc"（相对）用于验证相对名补全口径：QDir::filePath 拼接
     * → "doc/<name>"（探针 F7 在 cwd="/home/..." 时得到绝对路径；
     * 本库 setDirectory 保留调用方给的相对目录，拼接口径一致）。 */
    {
        XString* d = XString_create_utf8("doc");
        XQ_REQUIRE(d != NULL);
        XFileDialog_setDirectory(dlg, d);
        XClassDelete((XClass*)d);
    }
    a = XString_create_utf8("a.txt");
    b = XString_create_utf8("b.txt");
    XQ_REQUIRE(a != NULL && b != NULL);
    XFileDialog_selectFile(dlg, a);
    XFileDialog_selectFile(dlg, b);
    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);

    /* 替换而非累积（qfiledialog.cpp:1088 clear + setText；探针 F7：
     * 两次 selectFile 后 selectedFiles()==1 条）。 */
    files = XFileDialog_selectedFiles(dlg);
    XQ_EQ_I64(xfdCount(files), 1);
    XQ_CHECK(xfdAtEq(files, 0, "doc/b.txt"));
    if (files) XClassDelete((XClass*)files);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedFile(dlg), "doc/b.txt"));

    /* 空串忽略（qfiledialog.cpp:1060 `if (filename.isEmpty()) return`）。 */
    {
        XString* empty = XString_create_utf8("");
        XQ_REQUIRE(empty != NULL);
        XFileDialog_selectFile(dlg, empty);
        XClassDelete((XClass*)empty);
    }
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedFile(dlg), "doc/b.txt"));

    /* 绝对名原样保留，并把目录切到父目录（qfiledialog.cpp:1069-1075）。 */
    {
        XString* abs = XString_create_utf8("/tmp/xfd_abs.txt");
        XQ_REQUIRE(abs != NULL);
        XFileDialog_selectFile(dlg, abs);
        XClassDelete((XClass*)abs);
    }
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedFile(dlg), "/tmp/xfd_abs.txt"));
#if XFILE_ON && XDIR_ON && XFILEINFO_ON
    XQ_CHECK(xfdTakeEq(XFileDialog_directory(dlg), "/tmp"));

    /* 无选择 + AnyFile → selectedFiles 回落 directory（探针 F0/F5）。 */
    if (dlg->m_selectedFiles)
        XStringList_clear_base((XContainer*)dlg->m_selectedFiles);
    files = XFileDialog_selectedFiles(dlg);
    XQ_EQ_I64(xfdCount(files), 1);
    XQ_CHECK(xfdAtEq(files, 0, "/tmp"));
    if (files) XClassDelete((XClass*)files);
#endif

    /* selectUrl 转发 selectFile（Qt selectUrl→selectFile(toLocalFile)，
     * qfiledialog.cpp:1099-1112）——[P0-42] 旧断言锁的是「原串入选中
     * 表」的反 Qt 行为（file:///tmp/x.c 原样往返），已按台账改为
     * 「父目录切换 + 1 条绝对路径」：X 侧 URL 恒为路径串（不做
     * toLocalFile 转换），故以绝对路径串 /tmp/x.c 扮演本地 URL。 */
    {
        XString* u = XString_create_utf8("/tmp/x.c");
        XQ_REQUIRE(u != NULL);
        XFileDialog_selectUrl(dlg, u);
        XClassDelete((XClass*)u);
    }
    files = XFileDialog_selectedFiles(dlg);
    XQ_EQ_I64(xfdCount(files), 1);
    XQ_CHECK(xfdAtEq(files, 0, "/tmp/x.c"));
    if (files) XClassDelete((XClass*)files);
#if XFILE_ON && XDIR_ON && XFILEINFO_ON
    /* 绝对 URL 同时把 directory 切到父目录（selectFile 语义）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_directory(dlg), "/tmp"));
#endif
#if XFILE_ON && XDIR_ON && XFILEINFO_ON
    /* 相对 URL 按当前目录补全（selectFile 语义，非原样记录）——
     * 绝对名已把目录切到 /tmp，相对名落 /tmp/rel.c。裁剪构建
     * （XFILEINFO_ON=0）不切父目录，此断言不成立。 */
    {
        XString* u = XString_create_utf8("rel.c");
        XQ_REQUIRE(u != NULL);
        XFileDialog_selectUrl(dlg, u);
        XClassDelete((XClass*)u);
    }
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedFile(dlg), "/tmp/rel.c"));
#endif

    XClassDelete(dlg);
}

/* ==================== ⑤b 目录 URL 单一事实源（P0-41） ==================== */

XQ_TEST(XFileDialog, directoryUrlSingleSource)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XString* p;
    XQ_REQUIRE(dlg != NULL);

    /* setDirectory ⇒ directoryUrl 由 directory 派生（Qt
     * qfiledialog.cpp:1040-1044 同口径）。旧实现两个字段互不联动：
     * setDirectory 后 directoryUrl()==""、setDirectoryUrl 后
     * directory() 仍旧值。 */
    p = XString_create_utf8("/tmp");
    XQ_REQUIRE(p != NULL);
    XFileDialog_setDirectory(dlg, p);
    XClassDelete((XClass*)p);
    XQ_CHECK(xfdTakeEq(XFileDialog_directory(dlg), "/tmp"));
    XQ_CHECK(xfdTakeEq(XFileDialog_directoryUrl(dlg), "/tmp"));

    /* setDirectoryUrl ⇒ 本地 URL 直接 setDirectory（qfiledialog.cpp:
     * 1031-1038）；X 侧 URL 恒为路径串，无 file:// 前缀往返。 */
    p = XString_create_utf8("/var");
    XQ_REQUIRE(p != NULL);
    XFileDialog_setDirectoryUrl(dlg, p);
    XClassDelete((XClass*)p);
    XQ_CHECK(xfdTakeEq(XFileDialog_directory(dlg), "/var"));
    XQ_CHECK(xfdTakeEq(XFileDialog_directoryUrl(dlg), "/var"));

    /* 清空：两 getter 同为空串（不存在一空一旧的矛盾态）。 */
    XFileDialog_setDirectory(dlg, NULL);
    XQ_CHECK(xfdTakeEq(XFileDialog_directory(dlg), ""));
    XQ_CHECK(xfdTakeEq(XFileDialog_directoryUrl(dlg), ""));

    XClassDelete(dlg);
}

/* ==================== ⑤c selectUrl 空串忽略（P0-42 边界） ============ */

XQ_TEST(XFileDialog, selectUrlIgnoresEmpty)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XString* p;
    XString* empty;
    XQ_REQUIRE(dlg != NULL);
    p = XString_create_utf8("/tmp/keep.c");
    empty = XString_create_utf8("");
    XQ_REQUIRE(p != NULL && empty != NULL);
    XFileDialog_selectUrl(dlg, p);
    XFileDialog_selectUrl(dlg, empty); /* 空串忽略（selectFile 同口径） */
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedFile(dlg), "/tmp/keep.c"));
    XClassDelete((XClass*)p);
    XClassDelete((XClass*)empty);
    XClassDelete(dlg);
}

/* ==================== ⑥ 父子所有权 ==================== */

XQ_TEST(XFileDialog, parentOwnership)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XFileDialog* dlg;
    XQ_REQUIRE(parent != NULL);
    dlg = XFileDialog_create(parent, 0);
    XQ_REQUIRE(dlg != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)dlg) == parent);
    XQ_CHECK(XClassGetVtable((XObject*)dlg) == XFileDialog_class_init());
    XQ_CHECK(XWidget_isWindow((XWidget*)dlg));
    XClassDelete(dlg);
    XClassDelete(parent);
}

/* ==================== P3-37 实例路径控件树 ====================
 * Qt：QFileDialogPrivate::setVisible 在首次显示时 createWidgets()
 * （qfiledialog.cpp:858-876）。X 侧此前 init 只置状态、实例路径显示
 * 空壳；现 VXFileDialog_showEvent 首显经 xff_buildInto 装配。 */

#if XFILE_ON && XDIR_ON
/** @brief 按 objectName 查对话框子控件（测试侧；等价 QObject::
 *  findChild，缺省递归语义）。
 *  @note [B3 filedlg 共享改动] 两件文件视图自本批起挂在双视图容器
 *  XStackedWidget 内（对标 Qt qFileDialogUi->stackedWidget 的 page/
 *  page_2，qfiledialog.ui:180-236），不再是对话框直接子控件 ⇒ 查找改
 *  递归（缺省 FindChildrenRecursively，与 QObject::findChild 同）。
 *  其余子控件仍为直接子控件且名字全局唯一，命中结果不变。 */
static XWidget* xfdChild(XFileDialog* dlg, const char* name)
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
static int64_t xfdChildCount(XFileDialog* dlg)
{
    const XVector* kids = dlg ? XObject_children((XObject*)dlg) : NULL;
    return kids ? (int64_t)XVector_size_base(kids) : 0;
}

/** @brief 文件列表树中是否存在文本为 name 的行（列 0）。 */
static bool xfdTreeHasRow(const XTreeWidget* view, const char* name)
{
    int n = view ? XTreeWidget_topLevelItemCount(view) : 0;
    int i;
    for (i = 0; i < n; ++i) {
        XTreeWidgetItem* item = XTreeWidget_topLevelItem(view, i);
        const char* t = item ? XTreeWidgetItem_textAt_2(item, 0) : NULL;
        if (t && strcmp(t, name) == 0) return true;
    }
    return false;
}
#endif /* XFILE_ON && XDIR_ON */

#if XFILE_ON && XDIR_ON
XQ_TEST(XFileDialog, instanceShowBuildsWidgetTree)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    int64_t before;
    XQ_REQUIRE(dlg != NULL);

    /* 构造后不建树（对标 Qt：createWidgets 在首次显示时才跑）。 */
    before = xfdChildCount(dlg);
    XQ_CHECK(xfdChild(dlg, "qt_file_dialog_view") == NULL);

    XWidget_show((XWidget*)dlg);
    XQ_CHECK(xfdChildCount(dlg) > before);
    /* 控件树关键成员在场（地址栏/导航窗格/文件树/名称框/两按钮）。 */
    XQ_CHECK(xfdChild(dlg, "qt_file_dialog_dir_combo") != NULL);
    XQ_CHECK(xfdChild(dlg, "qt_file_dialog_view") != NULL);
    XQ_CHECK(xfdChild(dlg, "qt_file_dialog_sidebar") != NULL);
    XQ_CHECK(xfdChild(dlg, "qt_file_dialog_name_edit") != NULL);
    XQ_CHECK(xfdChild(dlg, "qt_file_dialog_ok") != NULL);
    XQ_CHECK(xfdChild(dlg, "qt_file_dialog_cancel") != NULL);

    /* 幂等：重复 SHOW 不再装配（子控件数不翻倍）。 */
    {
        int64_t after1 = xfdChildCount(dlg);
        XWidget_hide((XWidget*)dlg);
        XWidget_show((XWidget*)dlg);
        XQ_EQ_I64(xfdChildCount(dlg), after1);
    }

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* 回收纪律（取消崩溃根修）：实例对话框析构走与静态路径同一登记表，
 * 析构帧兑现布局句柄/导航模型——本用例以「建-显-删」验证析构不崩
 * 且 QtAlign 宿主堆计数零增长（布局/模型若泄漏即被泄漏门抓到）。 */
XQ_TEST(XFileDialog, instanceShowThenDeleteReclaimsLayouts)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);
    XWidget_show((XWidget*)dlg);
    XQ_REQUIRE(xfdChild(dlg, "qt_file_dialog_view") != NULL);
    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
    XQ_CHECK(true); /* 未崩溃即通过；泄漏由宿主泄漏门判定。 */
}
#endif /* XFILE_ON && XDIR_ON */

/* ==================== P3-38 open_2（非阻塞打开 + 关闭断开） ========== */

static int g_xfdOpenHits;
static char g_xfdOpenPayload[256];

static void xfdOpenSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_xfdOpenHits;
    if (args) {
        /* 解包首参（XString*；fileSelected 载荷）。 */
        XVarList_args_1(args, XString*, s);
        const char* u = s ? XString_toUtf8(s) : NULL;
        if (u) {
            size_t i;
            for (i = 0; u[i] && i + 1 < sizeof(g_xfdOpenPayload); ++i)
                g_xfdOpenPayload[i] = u[i];
            g_xfdOpenPayload[i] = '\0';
        }
    }
}

XQ_TEST(XFileDialog, openConnectsSelectedAndDisconnectsOnClose)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XObject* receiver = XObject_create();
    XString* p;
    /* [2026-12-02 测试隔离] 探针文件名带 PID：此前固定
     * `/tmp/xfd_open_probe.c`，**多个测试进程并行**（如 ASan 全套 +
     * 普通全套/单族同跑）会互相删除对方刚建的探针 ⇒ 第二次 accept
     * 因文件不存在被拒 ⇒ g_xfdOpenHits 停在 1 的假红。每进程唯一
     * 文件名后互不干扰（同进程内两轮顺序复用同名无妨）。 */
    char probe[128];
    snprintf(probe, sizeof(probe), "/tmp/xfd_open_probe_%lld.c",
             (long long)XSystem_pid());
    XQ_REQUIRE(dlg != NULL && receiver != NULL);

    /* 单文件模式 ⇒ 连 fileSelected（Qt 文档：fileMode 非 ExistingFiles
     * 时连 fileSelected）。open 后窗口模态显示并立即返回。 */
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    g_xfdOpenHits = 0;
    g_xfdOpenPayload[0] = '\0';
    XFileDialog_open_2(dlg, receiver, xfdOpenSlot, false);
    XQ_CHECK(XWidget_isVisible((XWidget*)dlg));

    /* 结算一个真实存在的路径（accept 的 ExistingFile 分支校验存在性）
     * 后收口：filesSelected 恒发、单选补发 fileSelected ⇒ 槽恰一次。 */
    p = XString_create_utf8(probe);
    XQ_REQUIRE(p != NULL);
    {
        FILE* f = fopen(probe, "wb");
        if (f) fclose(f);
    }
    XFileDialog_selectFile(dlg, p);
    XClassDelete((XClass*)p);
    XFileDialog_accept(dlg);
    XQ_EQ_I64(g_xfdOpenHits, 1);
    XQ_CHECK(strcmp(g_xfdOpenPayload, probe) == 0);
    /* 关闭收口自动断开（对标 receiverToDisconnectOnClose）：记录清空。 */
    XQ_CHECK(dlg->m_openReceiver == NULL && dlg->m_openMember == NULL);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));
    remove(probe);

    /* 重复 open 不叠连：再开一次、再收口，槽只加一（无残留旧连接
     * 导致一次收口触发两次）。 */
    XFileDialog_open_2(dlg, receiver, xfdOpenSlot, false);
    XQ_EQ_I64(g_xfdOpenHits, 1);
    {
        FILE* f = fopen(probe, "wb");
        if (f) fclose(f);
    }
    p = XString_create_utf8(probe);
    XQ_REQUIRE(p != NULL);
    XFileDialog_selectFile(dlg, p);
    XClassDelete((XClass*)p);
    XFileDialog_accept(dlg);
    XQ_EQ_I64(g_xfdOpenHits, 2);
    remove(probe);

    XClassDelete((XClass*)receiver);
    XClassDelete(dlg);
}

/* ==================== 演示页路径静态断言：非阻塞 open_2 ====================
 * 演示页（Test/XGuiDemo）里的文件对话框必须是**非阻塞实例路径**
 * XFileDialog_open_2（对标 QFileDialog::open），不得再使用有应用实例时
 * 即 exec 阻塞的静态便捷入口（getOpenFileName/getSaveFileName/
 * getExistingDirectory/getOpenFileNames 族）。
 *
 * XinYueC_Static 不链接 XGuiWindowDemo 源码（Demo 是自带 main 的独立
 * 目标，见 Test/CMakeLists.txt 的 XGUI_DEMO_FILE 剔除），无法在运行期
 * 调用演示页函数 ⇒ 这里做**源码静态断言**：以 __FILE__（编译期路径）
 * 定位仓库根，逐文件检查「无阻塞静态入口」+「已接线 XFileDialog_open_2」。
 * 断言扫的是原始文本（含注释）：注释里若还写旧入口名也会被抓出，逼文档
 * 与实现同口径。前提是仓库内运行（bin/XinYueC_Static --test qt-align）；
 * 源码不在原位时该用例失败并打印缺失路径（不静默跳过）。 */

/** @brief 静态断言用源码缓冲（BSS；演示页单文件远小于此值）。 */
static char g_xfdDemoSrc[524288];

/** @brief 由 __FILE__ 反推仓库根（支持 / 与 \\ 分隔符、绝对/相对）。
 *  @return true=已写入 out（相对路径时 out 为空串）。 */
static bool xfdDemoSourceRoot(char* out, size_t cap)
{
    static const char* kMarkers[] = {
        "/Test/QtAlign/", "\\Test\\QtAlign\\",
        "Test/QtAlign/", "Test\\QtAlign\\"
    };
    const char* self = __FILE__;
    size_t i;
    if (!out || cap == 0)
        return false;
    for (i = 0; i < sizeof(kMarkers) / sizeof(kMarkers[0]); ++i) {
        const char* p = strstr(self, kMarkers[i]);
        if (p) {
            size_t n = (size_t)(p - self);
            if (n >= cap)
                return false;
            if (n)
                XMemcpy(out, self, n);
            out[n] = '\0';
            return true;
        }
    }
    return false;
}

/** @brief 整文件读入缓冲（超长判失败；只读源码，不落盘）。 */
static bool xfdDemoReadFile(const char* path, char* out, size_t cap)
{
    FILE* f;
    size_t n;
    int extra;
    if (!path || !out || cap == 0)
        return false;
    f = fopen(path, "rb");
    if (!f)
        return false;
    n = fread(out, 1, cap - 1, f);
    extra = fgetc(f);
    fclose(f);
    if (extra != EOF)
        return false; /* 缓冲不足：静态断言不完整，按失败处理。 */
    out[n] = '\0';
    return true;
}

XQ_TEST(XFileDialog, demoPagesUseNonBlockingOpen)
{
    static const char* kFiles[] = {
        "Test/XGuiDemo/xgui_demo_page_dialogs.c",
        "Test/XGuiDemo/xgui_demo_page_qrcode.c",
        "Test/XGuiDemo/xgui_dialog_portrait_probe.c"
    };
    /* 有应用实例即 exec 阻塞的静态便捷入口（按前缀匹配，覆盖 _2/_3 与
     * URL 变体）。 */
    static const char* kBlocking[] = {
        "XFileDialog_getOpenFileName",
        "XFileDialog_getOpenFileNames",
        "XFileDialog_getSaveFileName",
        "XFileDialog_getExistingDirectory",
        "XFileDialog_getOpenFileUrl",
        "XFileDialog_getSaveFileUrl",
        "XFileDialog_getExistingDirectoryUrl"
    };
    char root[1024];
    size_t i;
    XQ_REQUIRE(xfdDemoSourceRoot(root, sizeof(root)));
    for (i = 0; i < sizeof(kFiles) / sizeof(kFiles[0]); ++i) {
        char path[1400];
        bool blocked = false;
        bool open2;
        size_t j;
        if (root[0])
            XSnprintf(path, sizeof(path), "%s/%s", root, kFiles[i]);
        else
            XSnprintf(path, sizeof(path), "%s", kFiles[i]);
        if (!xfdDemoReadFile(path, g_xfdDemoSrc, sizeof(g_xfdDemoSrc))) {
            XQ_CHECK_MSG(0,
                         "演示页源码不可读（静态断言前提：仓库内运行）：%s",
                         path);
            continue;
        }
        for (j = 0; j < sizeof(kBlocking) / sizeof(kBlocking[0]); ++j) {
            if (strstr(g_xfdDemoSrc, kBlocking[j])) {
                blocked = true;
                XQ_CHECK_MSG(0,
                             "演示页 %s 仍含阻塞静态入口 %s（应改 "
                             "XFileDialog_open_2 非阻塞实例路径）",
                             kFiles[i], kBlocking[j]);
            }
        }
        open2 = strstr(g_xfdDemoSrc, "XFileDialog_open_2") != NULL;
        XQ_CHECK_MSG(!blocked,
                     "演示页 %s 不得再走 XFileDialog 阻塞打开", kFiles[i]);
        XQ_CHECK_MSG(open2,
                     "演示页 %s 未接线 XFileDialog_open_2（非阻塞实例路径）",
                     kFiles[i]);
    }
}

/* ==================== P3-40 getOpenFileUrls 转发 getOpenFileNames ========
 * Qt：getOpenFileUrls 即 getOpenFileNames 的 URL 变体，但 X 侧 URL 恒为
 * 路径串（无 file:// 前缀往返），二者结果等价（QFileDialog::getOpenFileUrls
 * 在 X 对齐中直接转发，不做 toLocalFile）。自动化宿主（无显示）下两便捷
 * 函数走桩路径返回同口径的空列表契约（URL==path 由转发保持，断言体在
 * 有头环境下同样成立：条目逐项相等、无 file:// 前缀）；真实弹窗交互不
 * 在自动化中驱动。 */

XQ_TEST(XFileDialog, openFileUrlsForwardsToNames)
{
    XStringList* names = XFileDialog_getOpenFileNames(NULL, NULL, NULL, NULL, NULL);
    XStringList* urls = XFileDialog_getOpenFileUrls(NULL, NULL, NULL, NULL, NULL);
    XQ_REQUIRE(names != NULL && urls != NULL);
    /* 两便捷函数返回同口径（转发等价；X URL==path 无前缀转换）。 */
    XQ_EQ_I64(xfdCount(names), xfdCount(urls));
    {
        int64_t i, n = xfdCount(names);
        for (i = 0; i < n; ++i) {
            XString* ni = (XString*)XStringList_at_base((const XVector*)names, i);
            XString* ui = (XString*)XStringList_at_base((const XVector*)urls, i);
            XQ_CHECK(ni && ui &&
                     strcmp(XString_toUtf8(ni), XString_toUtf8(ui)) == 0);
            /* URL 即路径串：不得出现 file:// 前缀（X 侧不往返 toLocalFile）。 */
            if (ui) {
                const char* u = XString_toUtf8(ui);
                XQ_CHECK(u && (u[0] != 'f' || strncmp(u, "file:", 5) != 0));
            }
        }
    }
    XClassDelete((XClass*)names);
    XClassDelete((XClass*)urls);
}

/* ==================== P3-48 静态 _3 重载：初始过滤器 / options ========
 * Qt 6.8 静态入口的 `QString *selectedFilter` 是**输入选中 + 输出回填**
 * 双语义：`getOpenFileUrl`/`getOpenFileUrls`/`getSaveFileUrl` 在对话框
 * 构造后、exec 前执行
 *     if (selectedFilter && !selectedFilter->isEmpty())
 *         dialog->selectNameFilter(*selectedFilter);
 * （qfiledialog.cpp:2143-2144 / :2255-2256 / :2486-2487）。
 * 旧 X `_2` 入口只回填下标、不接受初始选中；`getSaveFileName` 还把
 * options 硬编码为 0 ⇒ DontConfirmOverwrite 无法从静态入口下发。
 * `_3` 重载补上这两个形参；无 GUI 桩路径经 outDialog 回传临时实例，
 * 令对齐宿主可直接断言参数落地（GUI 路径 exec 后实例已回收）。
 *
 * 宿主前提：xq_align_run 只建 XCoreApplication、无 XGuiApplication ⇒
 * xff_guiReady()==false，静态入口走桩路径（outDialog 必非 NULL）；
 * 交互宿主（有 XGuiApplication）由 xfdHeadlessHost 闸跳过，避免真实
 * 模态弹窗等待用户。 */

XQ_TEST(XFileDialog, staticOpenInitialFilterSelectsNameFilter)
{
    XString* filter;
    XString* initial;
    XFileDialog* probe = NULL;
    int index = -1;
    XString* result;
    if (!xfdHeadlessHost()) return; /* 交互宿主会真实弹窗，见 helper 注。 */
    filter = XString_create_utf8("Text (*.txt);;All (*)");
    initial = XString_create_utf8("All (*)");
    XQ_REQUIRE(filter != NULL && initial != NULL);

    result = XFileDialog_getOpenFileName_3(NULL, NULL, NULL, filter, initial,
                                           &index, &probe);
    XQ_REQUIRE(result != NULL);
    XQ_REQUIRE(probe != NULL); /* 桩路径回执（见段首注）。 */
    /* 初始过滤器已选中（对照 selectNameFilter 的列表内判定）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe), "All (*)"));
    XQ_EQ_I64(index, 1);
    /* 静态入口的 fileMode/acceptMode 口径不变（Qt getOpenFileUrl）。 */
    XQ_EQ_I64(XFileDialog_fileMode(probe), XFileDialog_ExistingFile);
    XQ_EQ_I64(XFileDialog_acceptMode(probe), XFileDialog_AcceptOpen);
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, "")); /* 无 GUI：返回空串（桩约定）。 */

    /* 列表外过滤器不改变首条缺省（Qt selectNameFilter findText 不命中）。 */
    probe = NULL;
    index = -1;
    {
        XString* outside = XString_create_utf8("Nope (*.zzz)");
        XQ_REQUIRE(outside != NULL);
        result = XFileDialog_getOpenFileName_3(NULL, NULL, NULL, filter,
                                               outside, &index, &probe);
        XClassDelete((XClass*)outside);
    }
    XQ_REQUIRE(result != NULL && probe != NULL);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe),
                       "Text (*.txt)"));
    XQ_EQ_I64(index, 0);
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, ""));

    XClassDelete((XClass*)filter);
    XClassDelete((XClass*)initial);
}

/* ==================== 静态打开入口 Options 形参（_4）====================
 * Qt 静态 `getOpenFileName` / `getOpenFileUrl` 收 `Options` 并填入
 * QFileDialogArgs（qfiledialog.cpp:2083-2100 / :2129-2150，args.options
 * 在 :361-369 落实），旧 X `_3` 把 options 硬编码 0 ⇒ ReadOnly /
 * HideNameFilterDetails / DontUseNativeDialog 无法从便捷函数下发。
 * `_4` 是**纯增量**重载（`_3` 签名与行为不变，仍硬传 0）；无 GUI 宿主由
 * outDialog 回执临时实例，直接断言 options 位落地与初始过滤器输入语义。 */

XQ_TEST(XFileDialog, staticOpenOptionsPropagate)
{
    const XFileDialogOptions bits =
        (XFileDialogOptions)(XFileDialog_DontUseNativeDialog |
                             XFileDialog_ReadOnly);
    XString* filter;
    XString* initial;
    XFileDialog* probe = NULL;
    int index = -1;
    XString* result;
    if (!xfdHeadlessHost()) return; /* 交互宿主会真实弹窗，见 helper 注。 */
    filter = XString_create_utf8("Text (*.txt);;All (*)");
    initial = XString_create_utf8("All (*)");
    XQ_REQUIRE(filter != NULL && initial != NULL);

    /* ① _4：options 原样落到对话框（建框后、exec 前生效），且
     * initialFilter 的输入选中语义与 _3 一致（qfiledialog.cpp:2143-2144）。 */
    result = XFileDialog_getOpenFileName_4(NULL, NULL, NULL, filter, initial,
                                           bits, &index, &probe);
    XQ_REQUIRE(result != NULL && probe != NULL); /* 桩路径回执（见段首注）。 */
    XQ_CHECK(XFileDialog_testOption(probe,
                                    XFileDialog_DontUseNativeDialog));
    XQ_CHECK(XFileDialog_testOption(probe, XFileDialog_ReadOnly));
    XQ_EQ_I64(XFileDialog_options(probe), (int)bits);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe), "All (*)"));
    XQ_EQ_I64(index, 1);
    /* 静态打开入口模式口径不变（Qt getOpenFileUrl args.mode =
     * ExistingFile，qfiledialog.cpp:2138）。 */
    XQ_EQ_I64(XFileDialog_fileMode(probe), XFileDialog_ExistingFile);
    XQ_EQ_I64(XFileDialog_acceptMode(probe), XFileDialog_AcceptOpen);
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, "")); /* 无 GUI：返回空串（桩约定）。 */

    /* ② 对照组 _3：同样参数但无 options ⇒ options 恒 0（旧签名不变，
     * 证明 _4 是真实下发而非全局恒置位）。 */
    probe = NULL;
    index = -1;
    result = XFileDialog_getOpenFileName_3(NULL, NULL, NULL, filter, initial,
                                           &index, &probe);
    XQ_REQUIRE(result != NULL && probe != NULL);
    XQ_CHECK(!XFileDialog_testOption(probe,
                                     XFileDialog_DontUseNativeDialog));
    XQ_CHECK(!XFileDialog_testOption(probe, XFileDialog_ReadOnly));
    XQ_EQ_I64(XFileDialog_options(probe), 0);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe), "All (*)"));
    XQ_EQ_I64(index, 1);
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, ""));

    /* ③ 边界：options=0 时与 _3 同口径（不改变任何既有含义）。 */
    probe = NULL;
    index = -1;
    result = XFileDialog_getOpenFileName_4(NULL, NULL, NULL, filter, NULL,
                                           0, &index, &probe);
    XQ_REQUIRE(result != NULL && probe != NULL);
    XQ_EQ_I64(XFileDialog_options(probe), 0);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe),
                       "Text (*.txt)")); /* 未给初始过滤器：首条缺省。 */
    XQ_EQ_I64(index, 0);
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, ""));

    XClassDelete((XClass*)filter);
    XClassDelete((XClass*)initial);
}

/* ==================== Options 真消费（终审 low）========================
 * Qt 6.8 QFileDialog::setOptions 在 `usingWidgets()` 时逐位消费
 * （qfiledialog.cpp:768-805）：
 *   ReadOnly              ⇒ model 只读 + newFolder/rename/delete 禁用
 *                           （:786-792），**文件名输入框仍可编辑**
 *   DontResolveSymlinks   ⇒ model->setResolveSymlinks(false)
 *   DontUseCustomDirectoryIcons ⇒ iconProvider 选项
 *   HideNameFilterDetails ⇒ setNameFilters 走 qt_strip_filters
 * 本仓可落地面（XFileDialog.c xff_applyOptionsUi / xff_filterDisplayText）：
 *   ReadOnly ⇒ 三个禁用面均无对应物（无新建目录按钮/改名/删除动作或
 *     上下文菜单；文件列表模型条目 flags 恒无 ItemIsEditable、两视图
 *     itemsEditable 恒 false ⇒ 模型本就只读）⇒ **不触碰文件名输入框**
 *     （旧实现把它设只读，与 Qt :786-792 相反，[ReadOnly 终审修正]）；
 *   HideNameFilterDetails ⇒ 过滤器下拉只显示描述、回报仍完整原文；
 *   DontResolveSymlinks ⇒ 结算漏斗按平台接线（2026-11-30 接线；
 *     2026-12-10 Unix 语义订正，见下方
 *     dontResolveSymlinksOptionBranchesSettle：POSIX 恒 Absolute
 *     不解析（选项位无效果）、Windows 缺省 Canonical 解析 / 设位
 *     Absolute 保持）；
 *     DontUseCustomDirectoryIcons ⇒ 无 icon provider 面，位保持。
 * 两条锁：GUI 已装配执行面 + 无 GUI 桩路径位不丢。 */

#if XFILE_ON && XDIR_ON
/* 用例名沿用旧名（docs 台账按 `XFileDialog.readOnlyOptionDrivesNameEdit`
 * 引用）：锁的仍是「ReadOnly 选项对文件名框的语义」，只是断言按 Qt
 * qfiledialog.cpp:786-792 翻正为「可编辑」。 */
XQ_TEST(XFileDialog, readOnlyOptionDrivesNameEdit)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XWidget* edit;
    XQ_REQUIRE(dlg != NULL);

    /* 装配前下发（静态 _4 同序：setOptions → buildInto）。 */
    XFileDialog_setOptions(
        dlg, (XFileDialogOptions)(XFileDialog_ReadOnly |
                                  XFileDialog_DontResolveSymlinks |
                                  XFileDialog_DontUseCustomDirectoryIcons));
    XWidget_show((XWidget*)dlg);
    edit = xfdChild(dlg, "qt_file_dialog_name_edit");
    XQ_REQUIRE(edit != NULL);
    /* [ReadOnly 终审修正] Qt qfiledialog.cpp:786-792：ReadOnly 只置
     * model 只读 + 禁 newFolderButton/renameAction/deleteAction，**文件名
     * 输入框仍可编辑**（Qt 全文无 fileNameEdit 的 setReadOnly/setEnabled）。
     * 旧实现把该框设只读 ⇒ 语义相反；此断言防回潮。 */
    XQ_CHECK(!XLineEdit_isReadOnly((XLineEdit*)edit));
    /* 新建/改名/删除在本对话框架构上不存在 ⇒ ReadOnly 的禁用项无可触发
     * 入口：按 Qt 对象名断言子树里没有这些控件（`newFolderButton` 见
     * qfiledialog.ui:94；`qt_rename_action`/`qt_delete_action` 见
     * qfiledialog.cpp:3304/3310）。日后若补上对应面，本断言变红，提醒
     * 把「ReadOnly ⇒ 禁用」接上，而不是回头去锁文件名框。 */
    XQ_CHECK(xfdChild(dlg, "newFolderButton") == NULL);
    XQ_CHECK(xfdChild(dlg, "qt_rename_action") == NULL);
    XQ_CHECK(xfdChild(dlg, "qt_delete_action") == NULL);
    /* 模型只读面（Qt `d->model->setReadOnly(ro)` 的本仓对应物，恒只读）：
     * 文件列表条目 flags 不含 ItemIsEditable 且视图 itemsEditable 关闭
     * ⇒ 改名/新建/删除没有写回模型的入口（两视图同一模型口径）。 */
    {
        XWidget* view = xfdChild(dlg, "qt_file_dialog_view");
        XAbstractItemModel* model;
        XQ_REQUIRE(view != NULL);
        model = XAbstractItemView_model((XAbstractItemView*)view);
        XQ_REQUIRE(model != NULL);
        XQ_CHECK((XAbstractItemModel_flags_base(model, 0, 0) &
                  XItemFlag_ItemIsEditable) == 0);
        XQ_CHECK(!XAbstractItemView_itemsEditable((XAbstractItemView*)view));
    }
    /* 本仓无对应面的位不丢（见 xff_applyOptionsUi 注释）。 */
    XQ_CHECK(XFileDialog_testOption(dlg, XFileDialog_DontResolveSymlinks));
    XQ_CHECK(XFileDialog_testOption(dlg,
                                    XFileDialog_DontUseCustomDirectoryIcons));

    /* 已装配运行期开关 ReadOnly 仍不碰文件名框（Qt setOptions 的
     * usingWidgets() 即时兑现点；setOption 经 setOptions 同一漏斗）。 */
    XFileDialog_setOption(dlg, XFileDialog_ReadOnly, false);
    XQ_CHECK(!XLineEdit_isReadOnly((XLineEdit*)edit));
    XQ_CHECK(XFileDialog_testOption(dlg, XFileDialog_DontResolveSymlinks));
    XFileDialog_setOption(dlg, XFileDialog_ReadOnly, true);
    XQ_CHECK(!XLineEdit_isReadOnly((XLineEdit*)edit));

    /* Directory 模式的「文件夹回显」只读（Win10 FOS_PICKFOLDERS 口径）与
     * ReadOnly 无关：模式切换仍按模式单源下发读/可编辑。 */
    XFileDialog_setFileMode(dlg, XFileDialog_Directory);
    XQ_CHECK(XLineEdit_isReadOnly((XLineEdit*)edit));
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XQ_CHECK(!XLineEdit_isReadOnly((XLineEdit*)edit));

    /* 未装配实例：ReadOnly 位仅承载，首装配（xff_buildInto）也不得把
     * 文件名框设只读。 */
    {
        XFileDialog* dlg2 = XFileDialog_create(NULL, 0);
        XQ_REQUIRE(dlg2 != NULL);
        XFileDialog_setOption(dlg2, XFileDialog_ReadOnly, true);
        XQ_CHECK(XFileDialog_testOption(dlg2, XFileDialog_ReadOnly));
        XWidget_show((XWidget*)dlg2);
        {
            XWidget* e2 = xfdChild(dlg2, "qt_file_dialog_name_edit");
            XQ_REQUIRE(e2 != NULL);
            XQ_CHECK(!XLineEdit_isReadOnly((XLineEdit*)e2));
        }
        XWidget_hide((XWidget*)dlg2);
        XClassDelete(dlg2);
    }

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

XQ_TEST(XFileDialog, hideNameFilterDetailsStripsTypeCombo)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStringList* filters;
    XComboBox* combo;
    XQ_REQUIRE(dlg != NULL);

    filters = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(filters != NULL);
    XStringList_push_back_utf8(filters, "图片 (*.png *.jpg)");
    XStringList_push_back_utf8(filters, "文本 (*.txt)");
    XFileDialog_setNameFilters(dlg, filters);
    XClassDelete((XClass*)filters);

    /* Qt setOptions 的 `if (changed & HideNameFilterDetails)
     * setNameFilters(...)`（qfiledialog.cpp:802-803）同义：显示文本去细节。 */
    XFileDialog_setOptions(dlg, XFileDialog_HideNameFilterDetails);
    XWidget_show((XWidget*)dlg);
    combo = (XComboBox*)xfdChild(dlg, "qt_file_dialog_filter_combo");
    XQ_REQUIRE(combo != NULL);
    XQ_EQ_I64(XComboBox_count(combo), 2);
    XQ_CHECK(strcmp(xfdCStr(XComboBox_itemText_2(combo, 0)), "图片") == 0);
    XQ_CHECK(strcmp(xfdCStr(XComboBox_itemText_2(combo, 1)), "文本") == 0);

    /* 存储/回报仍是完整过滤器原文（Qt selectedNameFilter :1488-1495）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "图片 (*.png *.jpg)"));

    /* 选中第 2 条：按源列表下标解析（显示文本已去细节，不能按文本反查；
     * Qt useNameFilter(index) 取 options->nameFilters().at(index)）。 */
    {
        XString* sel = XString_create_utf8("文本 (*.txt)");
        XQ_REQUIRE(sel != NULL);
        XFileDialog_selectNameFilter(dlg, sel);
        XClassDelete((XClass*)sel);
    }
    XQ_EQ_I64(XComboBox_currentIndex(combo), 1);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), "文本 (*.txt)"));

    /* 关闭选项 ⇒ 下拉恢复完整过滤器串（选项退回原显示面）。 */
    XFileDialog_setOptions(dlg, 0);
    XQ_CHECK(strcmp(xfdCStr(XComboBox_itemText_2(combo, 0)),
                    "图片 (*.png *.jpg)") == 0);
    XQ_CHECK(strcmp(xfdCStr(XComboBox_itemText_2(combo, 1)),
                    "文本 (*.txt)") == 0);
    XQ_EQ_I64(XComboBox_currentIndex(combo), 1);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== DontResolveSymlinks（2026-11-30 波4；2026-12-10
 *                                                     Unix 语义订正）====
 * Qt 6.8.3 实证（/home/xinyue/Qt-src/6.8.3 源码实读）：
 *   - setOptions 逐位消费：`if (changed & DontResolveSymlinks)
 *     d->model->setResolveSymlinks(!(options & DontResolveSymlinks))`
 *     （qfiledialog.cpp:784-785）；
 *   - **解析仅 Windows 生效**：QFileInfoGatherer::setResolveSymlinks 在
 *     非 Windows 是 no-op（qfileinfogatherer.cpp:98-106），
 *     resolveSymlinks() 非 Windows 恒 false（qfileinfogatherer.cpp:
 *     120-127）；属性文档「This is only relevant on Windows」
 *     （qfilesystemmodel.cpp:1646-1650）。Windows 缺省解析
 *     （qfileinfogatherer_p.h:193 `m_resolveSymlinks = true`，在
 *     `#ifdef Q_OS_WIN` 内）；
 *   - 解析落点是「取文件名」：selectedFiles → FilePathRole →
 *     QFileSystemModel::filePath 对符号链接条目换 canonicalFilePath
 *     （qfilesystemmodel.cpp:743-744 / :1392-1412；入口
 *     qfiledialog.cpp:1222-1238 userSelectedFiles），Unix 上 resolvedSymLinks
 *     的填充本身也在 `#ifdef Q_OS_WIN` 内（qfileinfogatherer.cpp:369-377）
 *     ⇒ Unix 返回路径保留符号链接分量。
 * 本仓落地面：结算漏斗 XFileDialog_accept 对结算名单逐条经
 * xff_settleResolvePath 按**平台**选分支——POSIX 一律 XPathStyle_Absolute
 * （只归一化 "."/".."；Qt 恒不解析，DontResolveSymlinks 位无效果），
 * Windows 未设位走 XPathStyle_Canonical（realpath）、设位走 Absolute
 * （Drive/Posix/Device/File/XDeviceFile_posix_api.c:706-719）。本用例
 * 在 POSIX 构建上跑真实符号链接 fixture（symlink()；Windows 无免特权
 * 等价 ⇒ 平台门跳过），锁定「缺省不解析、设位也不解析」的 Unix 语义
 * （旧实现缺省 Canonical 会解析成真实目标 ⇒ 断言失败）。
 * 锁名（矩阵同步引用）：dontResolveSymlinksOptionBranchesSettle。 */
#if !defined(_WIN32)
#include <unistd.h> /* symlink/unlink/rmdir（真实符号链接 fixture） */

/** @brief 建/复用符号链接 fixture：root/real（目录，含 a.txt）、
 *  root/link_dir → root/real、root/link_file → root/real/a.txt。
 *  重建先摘旧链接（symlink 撞已存在名即失败）；失败返回 false。 */
static bool xfdMakeSymlinkFixture(char* root, size_t cap)
{
    char realDir[256], realFile[256], linkDir[256], linkFile[256];
    FILE* f;
    XDir d;
    XString* s;
    bool ok;
    XSnprintf(root, cap, "/tmp/xfd_symlink_probe_%lld", (long long)XSystem_pid());
    XSnprintf(realDir, sizeof(realDir), "%s/real", root);
    XSnprintf(realFile, sizeof(realFile), "%s/a.txt", realDir);
    XSnprintf(linkDir, sizeof(linkDir), "%s/link_dir", root);
    XSnprintf(linkFile, sizeof(linkFile), "%s/link_file", root);
    unlink(linkDir);
    unlink(linkFile);
    s = XString_create_utf8(root);
    if (!s) return false;
    XDir_init_2(&d, s);
    ok = XDir_mkpath(&d, s);
    XClassDeinit((XClass*)&d);
    XClassDelete((XClass*)s);
    if (!ok) return false;
    s = XString_create_utf8(realDir);
    if (!s) return false;
    XDir_init_2(&d, s);
    ok = XDir_mkpath(&d, s);
    XClassDeinit((XClass*)&d);
    XClassDelete((XClass*)s);
    if (!ok) return false;
    f = fopen(realFile, "wb");
    if (f) fclose(f);
    if (!f) return false;
    if (symlink(realDir, linkDir) != 0) return false;
    if (symlink(realFile, linkFile) != 0) return false;
    return true;
}

/** @brief 摘 fixture 链接与文件（目录 mkpath 产物留给 /tmp 常规清理；
 *  与本文件其它 /tmp probe 用例同一收尾口径）。 */
static void xfdClearSymlinkFixture(const char* root)
{
    char path[256];
    XSnprintf(path, sizeof(path), "%s/link_dir", root);
    unlink(path);
    XSnprintf(path, sizeof(path), "%s/link_file", root);
    unlink(path);
    XSnprintf(path, sizeof(path), "%s/real/a.txt", root);
    remove(path);
    XSnprintf(path, sizeof(path), "%s/real", root);
    rmdir(path);
}

XQ_TEST(XFileDialog, dontResolveSymlinksOptionBranchesSettle)
{
    char root[128];
    char linkDirFile[256], linkFilePath[256];
    char saveNew[256];
    XQ_REQUIRE(xfdMakeSymlinkFixture(root, sizeof(root)));
    XSnprintf(linkDirFile, sizeof(linkDirFile), "%s/link_dir/a.txt", root);
    XSnprintf(linkFilePath, sizeof(linkFilePath), "%s/link_file", root);
    XSnprintf(saveNew, sizeof(saveNew), "%s/new_save_name.bin", root);

    /* ① 缺省（options=0）：POSIX 上 Qt 恒不解析符号链接
     *    （qfileinfogatherer.cpp:120-127 resolveSymlinks() 非 Windows
     *    返回 false），结算名单保留链接目录分量 link_dir（旧实现缺省
     *    走 Canonical 会解析成 root/real/a.txt ⇒ 本断言先红后绿）。 */
    {
        XFileDialog* dlg = XFileDialog_create(NULL, 0);
        XStringList* files;
        XString* p;
        XQ_REQUIRE(dlg != NULL);
        XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
        p = XString_create_utf8(linkDirFile);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XFileDialog_accept(dlg);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfdCount(files), 1);
        XQ_CHECK_MSG(xfdAtEq(files, 0, linkDirFile),
                     "POSIX 缺省结算应保留符号链接路径（Qt 不解析）");
        if (files) XClassDelete((XClass*)files);
        XClassDelete(dlg);
    }
    /* ② 设 DontResolveSymlinks：POSIX 上该位无效果（Qt
     *    qfileinfogatherer.cpp:98-106 setResolveSymlinks 非 Windows
     *    no-op），结算名单同样保留链接路径——与 ① 同为 Absolute
     *    归一化口径。 */
    {
        XFileDialog* dlg = XFileDialog_create(NULL, 0);
        XStringList* files;
        XString* p;
        XQ_REQUIRE(dlg != NULL);
        XFileDialog_setOptions(dlg, XFileDialog_DontResolveSymlinks);
        XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
        p = XString_create_utf8(linkDirFile);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XFileDialog_accept(dlg);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfdCount(files), 1);
        XQ_CHECK_MSG(xfdAtEq(files, 0, linkDirFile),
                     "DontResolveSymlinks 结算应保持符号链接路径");
        if (files) XClassDelete((XClass*)files);
        XClassDelete(dlg);
    }
    /* ③ 目录模式（getExistingDirectory 口径）：POSIX 缺省同样不解析，
     *    结算保持 link_dir；设位无效果，同为 link_dir。 */
    {
        XFileDialog* dlg = XFileDialog_create(NULL, 0);
        XStringList* files;
        XString* p;
        XQ_REQUIRE(dlg != NULL);
        XFileDialog_setFileMode(dlg, XFileDialog_Directory);
        XSnprintf(linkDirFile, sizeof(linkDirFile), "%s/link_dir", root);
        p = XString_create_utf8(linkDirFile);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XFileDialog_accept(dlg);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfdCount(files), 1);
        XQ_CHECK_MSG(xfdAtEq(files, 0, linkDirFile),
                     "POSIX 目录模式结算应保留符号链接目录");
        if (files) XClassDelete((XClass*)files);
        XClassDelete(dlg);
    }
    {
        XFileDialog* dlg = XFileDialog_create(NULL, 0);
        XStringList* files;
        XString* p;
        char linkDir[256];
        XQ_REQUIRE(dlg != NULL);
        XSnprintf(linkDir, sizeof(linkDir), "%s/link_dir", root);
        XFileDialog_setOptions(dlg, XFileDialog_DontResolveSymlinks);
        XFileDialog_setFileMode(dlg, XFileDialog_Directory);
        p = XString_create_utf8(linkDir);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XFileDialog_accept(dlg);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfdCount(files), 1);
        XQ_CHECK_MSG(xfdAtEq(files, 0, linkDir),
                     "目录模式设位结算应保持符号链接路径");
        if (files) XClassDelete((XClass*)files);
        XClassDelete(dlg);
    }
    /* ④ 文件符号链接（link_file）：POSIX 缺省也不解析，结算保持
     *    root/link_file；设位无效果，同为 root/link_file
     *    （qfileinfogatherer.cpp:120-127）。 */
    {
        XFileDialog* dlg = XFileDialog_create(NULL, 0);
        XStringList* files;
        XString* p;
        XQ_REQUIRE(dlg != NULL);
        XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
        p = XString_create_utf8(linkFilePath);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XFileDialog_accept(dlg);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfdCount(files), 1);
        XQ_CHECK_MSG(xfdAtEq(files, 0, linkFilePath),
                     "POSIX 缺省结算应保留文件符号链接路径");
        if (files) XClassDelete((XClass*)files);
        XClassDelete(dlg);
    }
    {
        XFileDialog* dlg = XFileDialog_create(NULL, 0);
        XStringList* files;
        XString* p;
        XQ_REQUIRE(dlg != NULL);
        XFileDialog_setOptions(dlg, XFileDialog_DontResolveSymlinks);
        XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
        p = XString_create_utf8(linkFilePath);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XFileDialog_accept(dlg);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfdCount(files), 1);
        XQ_CHECK_MSG(xfdAtEq(files, 0, linkFilePath),
                     "设位结算应保持文件符号链接路径");
        if (files) XClassDelete((XClass*)files);
        XClassDelete(dlg);
    }
    /* ⑤ 保存新名（不存在）：结算均落归一绝对路径（POSIX 恒 Absolute；
     *    Windows 缺省 Canonical 在 realpath 失败时回落 Absolute），
     *    解析不得把「尚不存在的新文件名」弄丢（AcceptSave 口径）。 */
    {
        XFileDialog* dlg = XFileDialog_create(NULL, 0);
        XStringList* files;
        XString* p;
        XQ_REQUIRE(dlg != NULL);
        XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptSave);
        XFileDialog_setFileMode(dlg, XFileDialog_AnyFile);
        p = XString_create_utf8(saveNew);
        XQ_REQUIRE(p != NULL);
        XFileDialog_selectFile(dlg, p);
        XClassDelete((XClass*)p);
        XFileDialog_accept(dlg);
        files = XFileDialog_selectedFiles(dlg);
        XQ_EQ_I64(xfdCount(files), 1);
        XQ_CHECK_MSG(xfdAtEq(files, 0, saveNew),
                     "Canonical 失败（新名）应回落归一绝对路径");
        if (files) XClassDelete((XClass*)files);
        XClassDelete(dlg);
    }
    remove(saveNew);
    xfdClearSymlinkFixture(root);
}
#endif /* !_WIN32（真实符号链接 fixture） */
#endif /* XFILE_ON && XDIR_ON（GUI 已装配执行面） */

/* 无 GUI 桩路径：静态入口下发的选项位一个都不能丢（临时实例是唯一
 * 观察面；_3 旧入口对照组恒 0 已由 staticOpenOptionsPropagate 锁住）。 */
XQ_TEST(XFileDialog, staticOpenOptionsAllBitsReachStubDialog)
{
    const XFileDialogOptions bits = (XFileDialogOptions)(
        XFileDialog_DontUseNativeDialog | XFileDialog_ReadOnly |
        XFileDialog_DontResolveSymlinks |
        XFileDialog_DontUseCustomDirectoryIcons |
        XFileDialog_HideNameFilterDetails);
    XString* filter;
    XFileDialog* probe = NULL;
    int index = -1;
    XString* result;
    if (!xfdHeadlessHost()) return;
    filter = XString_create_utf8("Text (*.txt);;All (*)");
    XQ_REQUIRE(filter != NULL);
    result = XFileDialog_getOpenFileName_4(NULL, NULL, NULL, filter, NULL,
                                           bits, &index, &probe);
    XQ_REQUIRE(result != NULL && probe != NULL);
    XQ_EQ_I64(XFileDialog_options(probe), (int)bits);
    XQ_CHECK(XFileDialog_testOption(probe, XFileDialog_ReadOnly));
    XQ_CHECK(XFileDialog_testOption(probe, XFileDialog_DontResolveSymlinks));
    XQ_CHECK(XFileDialog_testOption(
        probe, XFileDialog_DontUseCustomDirectoryIcons));
    XQ_CHECK(XFileDialog_testOption(probe,
                                    XFileDialog_HideNameFilterDetails));
    XQ_CHECK(XFileDialog_testOption(probe,
                                    XFileDialog_DontUseNativeDialog));
    /* 单选项清除只清该位（setOption → setOptions 漏斗不误伤其它位）。 */
    XFileDialog_setOption(probe, XFileDialog_ReadOnly, false);
    XQ_EQ_I64(XFileDialog_options(probe),
              (int)(bits & ~XFileDialog_ReadOnly));
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, "")); /* 无 GUI 桩约定：空串。 */
    XClassDelete((XClass*)filter);
}

XQ_TEST(XFileDialog, staticOpenNamesInitialFilterSelectsNameFilter)
{
    XString* filter;
    XString* initial;
    XFileDialog* probe = NULL;
    int index = -1;
    XStringList* result;
    if (!xfdHeadlessHost()) return; /* 交互宿主会真实弹窗，见 helper 注。 */
    filter = XString_create_utf8("Text (*.txt);;All (*)");
    initial = XString_create_utf8("All (*)");
    XQ_REQUIRE(filter != NULL && initial != NULL);

    result = XFileDialog_getOpenFileNames_3(NULL, NULL, NULL, filter, initial,
                                            &index, &probe);
    XQ_REQUIRE(result != NULL);
    XQ_REQUIRE(probe != NULL);
    XQ_EQ_I64(xfdCount(result), 0); /* 无 GUI：空列表（桩约定）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe), "All (*)"));
    XQ_EQ_I64(index, 1);
    XQ_EQ_I64(XFileDialog_fileMode(probe), XFileDialog_ExistingFiles);
    XClassDelete(probe);
    XClassDelete((XClass*)result);

    XClassDelete((XClass*)filter);
    XClassDelete((XClass*)initial);
}

XQ_TEST(XFileDialog, staticSaveInitialFilterAndOptionsPropagate)
{
    XString* filter;
    XString* initial;
    XFileDialog* probe = NULL;
    int index = -1;
    XString* result;
    if (!xfdHeadlessHost()) return; /* 交互宿主会真实弹窗，见 helper 注。 */
    filter = XString_create_utf8("Text (*.txt);;All (*)");
    initial = XString_create_utf8("All (*)");
    XQ_REQUIRE(filter != NULL && initial != NULL);

    /* Qt getSaveFileUrl（:2468-2495）：args.options 原样传到对话框；
     * DontConfirmOverwrite 由 QFileDialog::accept 的覆盖确认分支消费
     * （X 侧同口径：XFileDialog.c 的 XFileDialog_accept AnyFile 分支）。 */
    result = XFileDialog_getSaveFileName_3(
        NULL, NULL, NULL, filter, initial,
        (XFileDialogOptions)XFileDialog_DontConfirmOverwrite, &index, &probe);
    XQ_REQUIRE(result != NULL);
    XQ_REQUIRE(probe != NULL);
    /* 内部 flags 含该位（_3 把 options 传进临时实例，不再硬编码 0）。 */
    XQ_CHECK(XFileDialog_testOption(probe,
                                    XFileDialog_DontConfirmOverwrite));
    XQ_EQ_I64(XFileDialog_options(probe),
              (int)XFileDialog_DontConfirmOverwrite);
    XQ_EQ_I64(XFileDialog_acceptMode(probe), XFileDialog_AcceptSave);
    XQ_EQ_I64(XFileDialog_fileMode(probe), XFileDialog_AnyFile);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe), "All (*)"));
    XQ_EQ_I64(index, 1);
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, ""));

    /* 对照组：不传该位时 options 为 0（证明参数真实下发，而非恒置位）。 */
    probe = NULL;
    index = -1;
    result = XFileDialog_getSaveFileName_3(NULL, NULL, NULL, filter, NULL,
                                           0, &index, &probe);
    XQ_REQUIRE(result != NULL && probe != NULL);
    XQ_CHECK(!XFileDialog_testOption(probe,
                                     XFileDialog_DontConfirmOverwrite));
    XQ_EQ_I64(XFileDialog_options(probe), 0);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(probe),
                       "Text (*.txt)"));
    XQ_EQ_I64(index, 0); /* 未给初始过滤器：首条选中（useNameFilter(0)）。 */
    XClassDelete(probe);
    XQ_CHECK(xfdTakeEq(result, ""));

    XClassDelete((XClass*)filter);
    XClassDelete((XClass*)initial);
}

/* ==================== 静态入口出参两路口径（2026-11-29 file-dialog 波）==
 * Qt 6.8 静态便捷入口的 `QString *selectedFilter` 只在 Accepted 写出
 * （qfiledialog.cpp:2146-2148 getOpenFileUrl / :2258-2260
 * getOpenFileUrls / :2489-2491 getSaveFileUrl：赋值全在
 * `if (execResult == QDialog::Accepted)` 内）⇒ **取消时调用方传入值
 * 原样保留**；X 侧旧实现入口处无条件 `*selectedFilterIndex = 0`
 * （取消也清零）已按 Qt 根修。
 * **两路口径**：GUI 路径兑现 Qt Accepted 门；无 GUI 桩路径维持本库
 * 自有约定（旧入口置 0；`_3`/`_4` 回填初始过滤器下标，未命中/未给 0）。
 * **GUI 取消断言登记**（无法在本套件无头自动化）：xq_align_run 只建
 * XCoreApplication（Test/QtAlign/xq_align_run.c:301-304）⇒ xff_guiReady
 * 恒假 ⇒ 本套件根本进不了 GUI 模态路径（无模态 exec 可驱动）。该断言
 * 已落在 GUI 宿主套件 Test/XGuiDemo/xgui_demo_apitest_dialogs.c 的
 * 5b 小节：30ms 定时器在 exec 帧内改选过滤器（Text (*.txt)→All (*)）→
 * 点取消钮 → 断言 *selectedFilterIndex 仍是调用方哨兵 7、返回空串；
 * 3s 兜底 reject 防挂死。手工复现口径同此（GUI 宿主直接调
 * XFileDialog_getOpenFileName_3 + 定时器点取消）。
 * 本用例锁另一侧：去掉入口清零后，桩路径仍按自有约定写值（哨兵会被
 * 覆盖为 0/1，而不是「被保留」）。 */
XQ_TEST(XFileDialog, staticStubFilterIndexConvention)
{
    XString* filter = XString_create_utf8("Text (*.txt);;All (*)");
    XString* initial = XString_create_utf8("All (*)");
    int index = 7; /* 调用方传入哨兵：桩路径必须按约定覆盖它。 */
    XFileDialog* probe = NULL;
    XString* s;
    XStringList* list;
    if (!xfdHeadlessHost()) return; /* GUI 宿主取消断言见段首登记。 */
    XQ_REQUIRE(filter != NULL && initial != NULL);

    /* 旧入口（无初始过滤器）：桩约定置 0（不保留哨兵）。 */
    s = XFileDialog_getOpenFileName(NULL, NULL, NULL, filter, &index);
    XQ_CHECK(s != NULL);
    if (s) XClassDelete((XClass*)s);
    XQ_EQ_I64(index, 0);

    /* `_3` 列表内初始过滤器：桩约定回填其下标（覆盖哨兵 7）。 */
    index = 7;
    s = XFileDialog_getOpenFileName_3(NULL, NULL, NULL, filter, initial,
                                      &index, &probe);
    XQ_REQUIRE(s != NULL && probe != NULL);
    XClassDelete((XClass*)probe);
    probe = NULL;
    if (s) XClassDelete((XClass*)s);
    XQ_EQ_I64(index, 1);

    /* 列表外初始过滤器：桩约定落到首条 0（selectNameFilter findText 不命中）。 */
    index = 7;
    {
        XString* outside = XString_create_utf8("Nope (*.zzz)");
        XQ_REQUIRE(outside != NULL);
        s = XFileDialog_getOpenFileName_3(NULL, NULL, NULL, filter, outside,
                                          &index, &probe);
        XClassDelete((XClass*)outside);
    }
    XQ_REQUIRE(s != NULL && probe != NULL);
    XClassDelete((XClass*)probe);
    probe = NULL;
    if (s) XClassDelete((XClass*)s);
    XQ_EQ_I64(index, 0);

    /* 多选公共体同构：桩约定回填初始过滤器下标。 */
    index = 7;
    list = XFileDialog_getOpenFileNames_3(NULL, NULL, NULL, filter, initial,
                                          &index, &probe);
    XQ_REQUIRE(list != NULL && probe != NULL);
    XQ_EQ_I64(XStringList_size_base((const XContainer*)list), 0);
    XClassDelete((XClass*)probe);
    probe = NULL;
    XClassDelete((XClass*)list);
    XQ_EQ_I64(index, 1);

    /* 保存公共体同构。 */
    index = 7;
    s = XFileDialog_getSaveFileName_3(NULL, NULL, NULL, filter, initial, 0,
                                      &index, &probe);
    XQ_REQUIRE(s != NULL && probe != NULL);
    XClassDelete((XClass*)probe);
    if (s) XClassDelete((XClass*)s);
    XQ_EQ_I64(index, 1);

    XClassDelete((XClass*)filter);
    XClassDelete((XClass*)initial);
}

/* ==================== P3-41/42 saveState/restoreState 私有格式 ======== */

XQ_TEST(XFileDialog, saveRestoreStateRoundTrip)
{
    XFileDialog* a = XFileDialog_create(NULL, 0);
    XFileDialog* b = XFileDialog_create(NULL, 0);
    XByteArray* state = XByteArray_create();
    XByteArray* junk = XByteArray_create();
    XString* dir;
    XStringList* hist;
    XStringList* side;
    XStringList* got;
    XQ_REQUIRE(a != NULL && b != NULL && state != NULL && junk != NULL);

    XFileDialog_setViewMode(a, XFileDialogViewMode_List);
    dir = XString_create_utf8("/tmp");
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(a, dir);
    XClassDelete((XClass*)dir);
    hist = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    side = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(hist != NULL && side != NULL);
    XStringList_push_back_utf8(hist, "/tmp");
    XStringList_push_back_utf8(hist, "/home");
    XStringList_push_back_utf8(side, "/tmp");
    XFileDialog_setHistory(a, hist);
    XFileDialog_setSidebarUrls(a, side);
    XClassDelete((XClass*)hist);
    XClassDelete((XClass*)side);

    XFileDialog_saveState(a, state);
    /* 私有格式非空（旧桩输出空容器）。 */
    XQ_CHECK(XByteArray_size_base((const XVector*)state) > 0);

    /* 同格式回读：逐字段回填。 */
    XQ_CHECK(XFileDialog_restoreState(b, state));
    XQ_EQ_I64(XFileDialog_viewMode(b), XFileDialogViewMode_List);
    XQ_CHECK(xfdTakeEq(XFileDialog_directory(b), "/tmp"));
    got = XFileDialog_history(b);
    XQ_EQ_I64(xfdCount(got), 2);
    XQ_CHECK(xfdAtEq(got, 0, "/tmp"));
    XQ_CHECK(xfdAtEq(got, 1, "/home"));
    if (got) XClassDelete((XClass*)got);
    got = XFileDialog_sidebarUrls(b);
    XQ_EQ_I64(xfdCount(got), 1);
    XQ_CHECK(xfdAtEq(got, 0, "/tmp"));
    if (got) XClassDelete((XClass*)got);

    /* 校验先行：魔数/版本不符整体拒绝（不做部分恢复）。 */
    XByteArray_push_back_1(junk, (uint8_t)'B');
    XByteArray_push_back_1(junk, (uint8_t)'A');
    XByteArray_push_back_1(junk, (uint8_t)'D');
    XByteArray_push_back_1(junk, (uint8_t)'!');
    XQ_CHECK(!XFileDialog_restoreState(b, junk));
    XQ_CHECK(!XFileDialog_restoreState(b, NULL));
    /* 截断（只有魔数、无版本/字段）同样拒绝。 */
    {
        XByteArray* trunc = XByteArray_create();
        XQ_REQUIRE(trunc != NULL);
        XFileDialog_saveState(a, trunc);
        /* 截到 8 字节：魔数 + 版本在，字段缺 ⇒ 读取失败拒绝。 */
        while (XByteArray_size_base((const XVector*)trunc) > 8)
            XByteArray_pop_back_base((XVector*)trunc);
        XQ_CHECK(!XFileDialog_restoreState(b, trunc));
        XClassDelete((XClass*)trunc);
    }
    /* 拒绝时状态不被部分改写（viewMode 仍为 List 来自成功那次）。 */
    XQ_EQ_I64(XFileDialog_viewMode(b), XFileDialogViewMode_List);

    XClassDelete((XClass*)state);
    XClassDelete((XClass*)junk);
    XClassDelete(a);
    XClassDelete(b);
}

/* ==================== P3-43 setFilter 缺省值 + 接进枚举 ================ */

XQ_TEST(XFileDialog, filterDefaultIsQtValue)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);
    /* Qt QFileDialogPrivate::init 缺省 filter 口径（qfiledialog.cpp:166）：
     * AllEntries | NoDotAndDotDot | AllDirs。位值与 QDir::Filters 同域。 */
    XQ_EQ_I64(XFileDialog_filter(dlg),
              (int)(XDir_AllEntries | XDir_NoDotAndDotDot | XDir_AllDirs));
    XFileDialog_setFilter(dlg, (int)XDir_Files);
    XQ_EQ_I64(XFileDialog_filter(dlg), (int)XDir_Files);
    /* NoFilter(-1) 哨兵原样存取（合并式外处理，见 xff_listDir 注）。 */
    XFileDialog_setFilter(dlg, (int)XDir_NoFilter);
    XQ_EQ_I64(XFileDialog_filter(dlg), (int)XDir_NoFilter);
    XClassDelete(dlg);
}

#if XFILE_ON && XDIR_ON
/** @brief 建临时目录 + 指定条目（目录/文件）；失败返回 false。 */
static bool xfdMakeSample(const char* dir)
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

XQ_TEST(XFileDialog, filterDrivesEnumeration)
{
    /* [2026-12-02 测试隔离] 目录名带 PID：固定 `/tmp/xfd_filter_probe`
     * 在多测试进程并行时会互删夹具（一个进程收尾 remove 掉另一个正在
     * 枚举的 a.txt/sub ⇒ 假红）。 */
    char dirPathBuf[128];
    const char* dirPath;
    XFileDialog* dlg;
    snprintf(dirPathBuf, sizeof(dirPathBuf), "/tmp/xfd_filter_probe_%lld",
             (long long)XSystem_pid());
    dirPath = dirPathBuf;
    dlg = XFileDialog_create(NULL, 0);
    XTreeWidget* view;
    XString* dir;
    XQ_REQUIRE(dlg != NULL);
    XQ_REQUIRE(xfdMakeSample(dirPath));

    dir = XString_create_utf8(dirPath);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfdChild(dlg, "qt_file_dialog_view");
    XQ_REQUIRE(view != NULL);
    /* 缺省（AllEntries|AllDirs）：目录 sub + 文件 a.txt 都在列。 */
    XQ_CHECK(xfdTreeHasRow(view, "sub"));
    XQ_CHECK(xfdTreeHasRow(view, "a.txt"));

    /* 收窄到只文件：目录枚举关闭（类型位门控），目录行消失——位集
     * 真实接进枚举（此前硬编码恒列目录＋文件，setFilter 无效果）。 */
    XFileDialog_setFilter(dlg, (int)(XDir_Files | XDir_NoDotAndDotDot));
    XQ_CHECK(xfdTreeHasRow(view, "a.txt"));
    XQ_CHECK(!xfdTreeHasRow(view, "sub"));

    /* 收窄到只目录：文件枚举关闭。 */
    XFileDialog_setFilter(dlg,
                          (int)(XDir_Dirs | XDir_AllDirs |
                                XDir_NoDotAndDotDot));
    XQ_CHECK(xfdTreeHasRow(view, "sub"));
    XQ_CHECK(!xfdTreeHasRow(view, "a.txt"));

    /* NoFilter 哨兵按无限制处理（含目录与文件）。 */
    XFileDialog_setFilter(dlg, (int)XDir_NoFilter);
    XQ_CHECK(xfdTreeHasRow(view, "sub"));
    XQ_CHECK(xfdTreeHasRow(view, "a.txt"));

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
    {
        char cleanup[512];
        XSnprintf(cleanup, sizeof(cleanup), "%s/a.txt", dirPath);
        remove(cleanup);
        XSnprintf(cleanup, sizeof(cleanup), "%s/sub", dirPath);
        remove(cleanup);
        remove(dirPath);
    }
}

/* ==================== P3-44 sidebarUrls 驱动导航窗格 =================== */

XQ_TEST(XFileDialog, sidebarUrlsDriveNavPane)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStringList* urls;
    XListView* nav;
    XAbstractItemModel* model;
    XString* want;
    XQ_REQUIRE(dlg != NULL);

    urls = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(urls != NULL);
    XStringList_push_back_utf8(urls, XFD_DIR_A);
    XStringList_push_back_utf8(urls, XFD_DIR_B);
    XFileDialog_setSidebarUrls(dlg, urls);
    XClassDelete((XClass*)urls);

    XWidget_show((XWidget*)dlg);
    nav = (XListView*)xfdChild(dlg, "qt_file_dialog_sidebar");
    XQ_REQUIRE(nav != NULL);
    model = XAbstractItemView_model((XAbstractItemView*)nav);
    XQ_REQUIRE(model != NULL);
    /* 条目整体来自 m_sidebarUrls（2 条），不再是固定内置表（≥6 条）。 */
    XQ_EQ_I64(XAbstractItemModel_rowCount(model), 2);
    /* 条目名取路径末段（路径串承载的 basename 约定；夹具路径平台化，
     * 末段名随之平台化——见文件头 XFD_DIR_* 注）。 */
    XQ_EQ_STR(xfdCStr(XAbstractItemModel_data_2(model, 0, 0)), XFD_NAME_A);
    XQ_EQ_STR(xfdCStr(XAbstractItemModel_data_2(model, 1, 0)), XFD_NAME_B);

    /* 点击第 2 行 ⇒ 跳到该路径（行→路径映射与装配同源，点第 i 行不会
     * 跳到别的目录）。夹具目录平台上真实存在 ⇒ xff_cdEx 不回退家目录。 */
    XAbstractItemView_clicked_signal((XAbstractItemView*)nav, 1, 0);
    want = XFileDialog_directory(dlg);
    XQ_CHECK(want && strcmp(xfdCStr(XString_toUtf8(want)), XFD_DIR_B) == 0);
    if (want) XClassDelete((XClass*)want);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}
#endif /* XFILE_ON && XDIR_ON */

/* ==================== P3-45 history 驱动地址下拉 ====================== */

#if XFILE_ON && XDIR_ON
XQ_TEST(XFileDialog, historyPopulatesAddressCombo)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStringList* hist;
    XComboBox* combo;
    XString* dir;
    XStringList* got;
    XQ_REQUIRE(dlg != NULL);

    hist = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(hist != NULL);
    XStringList_push_back_utf8(hist, XFD_DIR_A);
    XStringList_push_back_utf8(hist, XFD_DIR_B);
    XFileDialog_setHistory(dlg, hist);
    XClassDelete((XClass*)hist);
    dir = XString_create_utf8(XFD_DIR_C);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);

    XWidget_show((XWidget*)dlg);
    combo = (XComboBox*)xfdChild(dlg, "qt_file_dialog_dir_combo");
    XQ_REQUIRE(combo != NULL);
    /* 历史逐项入下拉 + 当前目录置顶选中（3 条：当前目录 + 历史两项；
     * 夹具路径平台化——见文件头 XFD_DIR_* 注）。 */
    XQ_EQ_I64(XComboBox_count(combo), 3);
    XQ_CHECK(XComboBox_findText_2(combo, XFD_DIR_A) >= 0);
    XQ_CHECK(XComboBox_findText_2(combo, XFD_DIR_B) >= 0);
    XQ_CHECK(strcmp(xfdCStr(XComboBox_currentText_2(combo)), XFD_DIR_C) == 0);

    /* 本对话框 history 为 per-dialog（不接全局后退栈）：换目录后
     * history() 随地址下拉内容更新。 */
    dir = XString_create_utf8(XFD_DIR_A);
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);
    got = XFileDialog_history(dlg);
    XQ_CHECK(got != NULL && xfdCount(got) == 2);
    if (got) XClassDelete((XClass*)got);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== P3-48 history 恒含当前目录 =======================
 * Qt 6.8 qfiledialog.cpp:1892-1903：
 *     if (!d->usingWidgets()) return QStringList();
 *     QStringList currentHistory = lookInCombo->history();
 *     QString newHistory = <当前根目录>;
 *     if (!currentHistory.contains(newHistory))
 *         currentHistory << newHistory;
 * usingWidgets() = `!nativeDialogInUse && qFileDialogUi`（:710-713）；
 * 本库**恒走控件路径**（无原生对话框面）⇒ 门恒真，history() 不按
 * m_ffBuilt 分叉（[history 恒追加 2026-11-26]；旧实现未首显时只回读
 * 存储历史 ⇒ 首显前 history() 缺当前目录，已清除）。
 * 本用例锁「未首显就已含当前目录 + 同值不重复 + 不覆盖既有条目」，且
 * 首显后维持同一结果（不重复追加）。 */
XQ_TEST(XFileDialog, historyIncludesCurrentDirectoryAfterFirstShow)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XString* dir;
    XString* current = NULL;
    XStringList* hist;
    const char* currentUtf8;
    XQ_REQUIRE(dlg != NULL);

    /* 构造即带缺省目录 = cwd（Qt QFileDialogArgs 空 URL 落 currentPath，
       qfiledialog.cpp:2628-2642）⇒ 构造后 history 至少含 cwd（旧实现为空，
       2026-11-27 T 批复核订正）。 */
    hist = XFileDialog_history(dlg);
    XQ_EQ_I64(xfdCount(hist), 1);
    if (hist) XClassDelete((XClass*)hist);

    /* [2026-11-29 file-dialog 波补强] 构造后唯一历史条目 == directory()
     * 且非空：锁「构造期 cwd 缺省」与 history 的单一事实源（矩阵行
     * 「构造期 cwd 缺省 + contains 判重追加」全对齐口径的可执行证据）。 */
    {
        XString* cwd0 = XFileDialog_directory(dlg);
        XStringList* h0;
        XQ_REQUIRE(cwd0 != NULL);
        XQ_CHECK(xfdCStr(XString_toUtf8(cwd0))[0] != '\0');
        h0 = XFileDialog_history(dlg);
        XQ_REQUIRE(h0 != NULL);
        XQ_EQ_I64(xfdCount(h0), 1);
        XQ_CHECK(xfdAtEq(h0, 0, xfdCStr(XString_toUtf8(cwd0))));
        XClassDelete((XClass*)h0);
        XClassDelete((XClass*)cwd0);
    }

    dir = XString_create_utf8("/tmp");
    XQ_REQUIRE(dir != NULL);
    XFileDialog_setDirectory(dlg, dir);
    XClassDelete((XClass*)dir);

    current = XFileDialog_directory(dlg);
    XQ_REQUIRE(current != NULL);
    currentUtf8 = xfdCStr(XString_toUtf8(current));

    /* 未首显（m_ffBuilt 假）：history() 已含当前目录——无原生对话框 ⇒
     * Qt usingWidgets() 门恒真，不按控件树是否装配分叉。 */
    hist = XFileDialog_history(dlg);
    XQ_REQUIRE(hist != NULL);
    XQ_EQ_I64(xfdCount(hist), 1);
    XQ_CHECK(xfdAtEq(hist, 0, currentUtf8));
    XClassDelete((XClass*)hist);
    /* 再取不重复（contains 同值判重，与首显后同一判据）。 */
    hist = XFileDialog_history(dlg);
    XQ_REQUIRE(hist != NULL);
    XQ_EQ_I64(xfdCount(hist), 1);
    XQ_CHECK(xfdAtEq(hist, 0, currentUtf8));
    XClassDelete((XClass*)hist);

    XWidget_show((XWidget*)dlg);

    /* 首显未导航：m_history 仍为空，history() 含当前根目录且仍不重复
     * （装配期只填地址下拉、不写 m_history）。 */
    XClassDelete((XClass*)current);
    current = XFileDialog_directory(dlg);
    XQ_REQUIRE(current != NULL);
    currentUtf8 = xfdCStr(XString_toUtf8(current));
    hist = XFileDialog_history(dlg);
    XQ_REQUIRE(hist != NULL);
    XQ_EQ_I64(xfdCount(hist), 1);
    XQ_CHECK(xfdAtEq(hist, 0, currentUtf8));
    XClassDelete((XClass*)hist);

    /* 再取不重复追加（contains 同值判重）。 */
    hist = XFileDialog_history(dlg);
    XQ_REQUIRE(hist != NULL);
    XQ_EQ_I64(xfdCount(hist), 1);
    XQ_CHECK(xfdAtEq(hist, 0, currentUtf8));
    XClassDelete((XClass*)hist);

    /* 预置历史不含当前目录：追加在末尾，既有条目原序保留。 */
    hist = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(hist != NULL);
    XStringList_push_back_utf8(hist, "/var");
    XFileDialog_setHistory(dlg, hist);
    XClassDelete((XClass*)hist);
    hist = XFileDialog_history(dlg);
    XQ_REQUIRE(hist != NULL);
    XQ_EQ_I64(xfdCount(hist), 2);
    XQ_CHECK(xfdAtEq(hist, 0, "/var"));
    XQ_CHECK(xfdAtEq(hist, 1, currentUtf8));
    XClassDelete((XClass*)hist);

    /* 预置历史已含当前目录：不重复、不挪位。 */
    hist = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(hist != NULL);
    XStringList_push_back_utf8(hist, currentUtf8);
    XStringList_push_back_utf8(hist, "/var");
    XFileDialog_setHistory(dlg, hist);
    XClassDelete((XClass*)hist);
    hist = XFileDialog_history(dlg);
    XQ_REQUIRE(hist != NULL);
    XQ_EQ_I64(xfdCount(hist), 2);
    XQ_CHECK(xfdAtEq(hist, 0, currentUtf8));
    XQ_CHECK(xfdAtEq(hist, 1, "/var"));
    XClassDelete((XClass*)hist);

    XClassDelete((XClass*)current);
    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}
#endif /* XFILE_ON && XDIR_ON */

#if XFILE_ON && XDIR_ON
/* ==================== 详情树委托绘制（F 批接线 → [delegate-gate
   2026-11-28] 渲染链打通）=============================================
 * Qt 6.8：QFileDialog 非原生路径把 setItemDelegate 的委托同时设给
 * listView 与 treeView（qfiledialog.cpp:1923-1929），两视图的绘制面都经
 * `itemDelegateForIndex(modelIndex)->paint(...)` 分派（QTreeView::drawRow，
 * qtreeview.cpp:1852；QListView::paintEvent，qlistview.cpp:1078）。
 * [delegate-gate 2026-11-28] 起两个视图的条目内容**一律**走生效委托
 * （XItemDelegate_paint_base，缺省槽亦消费）：覆写 Paint 的委托用其实现
 * （本组第一用例锁），未覆写 Paint 的委托经缺省槽渲染（本组第二用例
 * itemDelegateDrivesDefaultPaintChain 锁）——视图条目自绘已拆除，设置的
 * 委托就是文件列表条目内容的唯一渲染器。
 * 夹具口径同 XItemDelegatePaintAlignTest.c 的探针（栈对象委托覆写 Paint
 * 虚槽，记录调用事实）。 */

/** @brief 详情树委托 Paint 调用记录（跨用例清零）。 */
typedef struct XfdPaintProbe
{
    int paintCalls;        /**< Paint 被调用次数。 */
    int colMask;           /**< bit c = 列 c 曾被委托绘制（3 列足够）。 */
    XRect lastRect;        /**< 最近一次条目矩形。 */
    const char* lastText;  /**< 最近一次显示文本（借用）。 */
    bool sawNonEmpty;      /**< 是否见过非空显示文本。 */
} XfdPaintProbe;

static XfdPaintProbe g_xfdPaint;

XCLASS_DEFINE_BEGING(XfdPaintProbeDelegate)
XCLASS_DEFINE_EXTEND_END(XfdPaintProbeDelegate, XItemDelegate)

typedef struct XfdPaintProbeDelegate
{
    XItemDelegate m_base;  /**< 基类；必须是第一个。 */
} XfdPaintProbeDelegate;

/** @brief 探针 Paint：记录调用（不落墨，grab 只为触发 paintEvent）。 */
static void xfd_paintProbePaint(XItemDelegate* self, XPainter* painter,
                                XStyleOptionViewItem* option,
                                XAbstractItemView* view, int row, int col)
{
    (void)self;
    (void)painter;
    (void)view;
    (void)row;
    ++g_xfdPaint.paintCalls;
    if (col >= 0 && col < 31) g_xfdPaint.colMask |= (1 << col);
    if (option) {
        g_xfdPaint.lastRect = option->m_base.m_rect;
        g_xfdPaint.lastText = option->m_base.m_text;
        if (option->m_base.m_text && option->m_base.m_text[0])
            g_xfdPaint.sawNonEmpty = true;
    }
}

static XVtable* XfdPaintProbeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XfdPaintProbeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xfd_paintProbePaint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化探针委托（栈对象；析构用 XClassDeinit）。 */
static void xfd_paintProbeInit(XfdPaintProbeDelegate* self)
{
    if (!self) return;
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XfdPaintProbeDelegate);
}

/**
 * @brief 详情树（XTreeWidget）绘制面消费委托 Paint（F 批接线取证；
 *        [delegate-gate 2026-11-28] 缺省槽消费锁见下一用例）。
 *
 * Qt 依据：QFileDialog::setItemDelegate 把委托同设 treeView
 * （qfiledialog.cpp:1923-1929），QTreeView::drawRow 对每列索引调
 * `itemDelegateForIndex(modelIndex)->paint(...)`（qtreeview.cpp:1852；
 * drawRow :1675）；
 * 本仓对应实现 = XTreeWidget.c 的 xtw_paintCellByDelegate（解析口径同
 * XListView.c / XTableView.c，[delegate-gate] 起缺省委托亦消费）。
 */
XQ_TEST(XFileDialog, detailTreePaintConsultsDelegate)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XfdPaintProbeDelegate probe;
    XTreeWidget* view;
    XImage* shot = NULL;
    XQ_REQUIRE(dlg != NULL);

    /* 详情视图为缺省视图模式（XFileDialogViewMode_Detail=0）；装配后树
     * 已填行（xff_refresh 恒有「..」行 + 当前目录条目）。显式给幅面：
     * 实例路径的 XWidget_show 不套 xff_exec 的 680x460，缺省 640x480 也会
     * 被布局分配，这里不留「几何为 0 ⇒ grab 失败」的环境偶然。 */
    XWidget_resize((XWidget*)dlg, 640, 480);
    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfdChild(dlg, "qt_file_dialog_view");
    XQ_REQUIRE(view != NULL);
    XQ_REQUIRE(XTreeWidget_columnCount(view) == 3);
    XQ_REQUIRE(XTreeWidget_topLevelItemCount(view) > 0);
    XQ_CHECK(XWidget_isVisible((const XWidget*)view));

    xfd_paintProbeInit(&probe);
    XAbstractItemView_setItemDelegate((XAbstractItemView*)view,
                                      &probe.m_base);
    /* 解析面：视图生效委托即探针且覆写 Paint。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate((XAbstractItemView*)view, 0,
                                               0) == &probe.m_base);
    XQ_CHECK(XItemDelegate_paintOverridden(
        XAbstractItemView_resolveDelegate((XAbstractItemView*)view, 0, 0)));

    /* 第一轮：带委托渲染 ⇒ 详情树逐列调用委托。 */
    XMemset(&g_xfdPaint, 0, sizeof(g_xfdPaint));
    shot = XWidget_grab((const XWidget*)view);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(g_xfdPaint.paintCalls > 0,
                 "详情树委托 Paint 调用次数 = %d（应 > 0）",
                 g_xfdPaint.paintCalls);
    /* 三列（名称/大小/类型）都在可见区内 ⇒ 每行三列逐列分派
     * （qtreeview.cpp:1852 的逐列 paint 同口径）。 */
    XQ_CHECK_MSG((g_xfdPaint.colMask & 0x7) == 0x7,
                 "详情树委托应覆盖列 0/1/2（colMask=0x%x）",
                 g_xfdPaint.colMask);
    XQ_CHECK(g_xfdPaint.lastRect.width > 0);
    XQ_CHECK(g_xfdPaint.lastRect.height > 0);
    XQ_CHECK(g_xfdPaint.sawNonEmpty); /* 显示文本来自条目（三段贯通）。 */
    XClassDelete((XClass*)shot);

    /* 第二轮：视图委托置 NULL（内建缺省委托未覆写 Paint）⇒ 探针不再被
     * 调用；条目内容改由内建缺省委托经缺省槽渲染（[delegate-gate
     * 2026-11-28] 缺省槽消费，像素锁见下一用例）。 */
    XAbstractItemView_setItemDelegate((XAbstractItemView*)view, NULL);
    {
        XItemDelegate* dflt = XAbstractItemView_resolveDelegate(
            (XAbstractItemView*)view, 0, 0);
        XQ_CHECK_PTR(dflt);
        if (dflt) XQ_CHECK(!XItemDelegate_paintOverridden(dflt));
    }
    g_xfdPaint.paintCalls = 0;
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK_PTR(shot);
    XQ_EQ_I64(g_xfdPaint.paintCalls, 0);
    if (shot) XClassDelete((XClass*)shot);

    XClassDeinit((XClass*)&probe);
    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/**
 * @brief [delegate-gate 2026-11-28] XFileDialog::setItemDelegate 的渲染链
 *        打开到底：**未覆写 Paint** 的委托（经 XFileDialog_setItemDelegate
 *        登记/接线）同样是条目内容的渲染器——缺省 Paint 槽被视图消费，
 *        条目文本真出墨。
 *
 * Qt 依据：QFileDialog::setItemDelegate 把委托同设两视图
 * （qfiledialog.cpp:1923-1929）；视图对每个可见索引调
 * `itemDelegateForIndex(index)->paint(...)`（qlistview.cpp:1078 /
 * qtreeview.cpp:1852）——委托（含缺省实现）是条目内容的唯一渲染器，
 * 视图从不自绘条目。本仓对应：XTreeWidget 的 xtw_paintCellByDelegate
 * 一律走 XItemDelegate_paint_base（paintOverridden 消费闸拆除）。
 */
XQ_TEST(XFileDialog, itemDelegateDrivesDefaultPaintChain)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XItemDelegate* plain = NULL;
    XTreeWidget* view;
    XImage* shot = NULL;
    XRect row0;
    int darkCount = 0;
    int x;
    int y;

    XQ_REQUIRE(dlg != NULL);
    XWidget_resize((XWidget*)dlg, 640, 480);
    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfdChild(dlg, "qt_file_dialog_view");
    XQ_REQUIRE(view != NULL);
    XQ_REQUIRE(XTreeWidget_topLevelItemCount(view) > 0);

    /* **未覆写任何虚槽**的裸 XItemDelegate（Paint 槽 = 缺省实现）经
     * setItemDelegate 接线到文件视图（未装配登记、装配接入、运行期即接
     * 三口径由 itemDelegateWiredToView 锁；本用例直接对已装配对话框设）。 */
    plain = XItemDelegate_create();
    XQ_REQUIRE(plain != NULL);
    XFileDialog_setItemDelegate(dlg, (void*)plain);
    /* 生效委托即该委托且未覆写 Paint（缺省槽路径的前提）。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate((XAbstractItemView*)view, 0,
                                               0) == plain);
    XQ_CHECK(!XItemDelegate_paintOverridden(
        XAbstractItemView_resolveDelegate((XAbstractItemView*)view, 0, 0)));

    /* 渲染链打通的像素锁：首行条目带内真出墨（文本）。视图自绘已拆除 ⇒
     * 墨迹唯一来源 = 该委托继承的缺省 Paint 槽；若消费闸回潮（缺省槽不
     * 被消费），行带内将只剩底色/分隔线，本断言变红。 */
    row0 = XTreeWidget_visualItemRect(view, 0);
    XQ_REQUIRE(row0.width > 10 && row0.height > 4);
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK(shot != NULL);
    if (shot) {
        int y1 = row0.y + row0.height;
        int x1 = row0.x + row0.width;
        if (x1 > XImage_width(shot)) x1 = XImage_width(shot);
        if (y1 > XImage_height(shot)) y1 = XImage_height(shot);
        for (y = row0.y; y < y1; ++y)
            for (x = row0.x; x < x1; ++x) {
                uint32_t p = XImage_pixel(shot, x, y);
                if (((p >> 16) & 0xFFu) < 100u &&
                    ((p >> 8) & 0xFFu) < 100u && (p & 0xFFu) < 100u)
                    ++darkCount;
            }
    }
    XQ_CHECK_MSG(darkCount > 0,
                 "未覆写 Paint 的委托未渲染文件条目（首行深色像素=%d）——"
                 "缺省委托 paint 消费闸回潮？",
                 darkCount);
    if (shot) XClassDelete((XClass*)shot);

    XFileDialog_setItemDelegate(dlg, NULL);
    XClassDelete((XClass*)plain);
    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

XQ_TEST(XFileDialog, itemDelegateWiredToView)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XItemDelegate* delegate = XItemDelegate_create();
    XTreeWidget* view;
    XQ_REQUIRE(dlg != NULL && delegate != NULL);

    /* 装配前登记：getter 回落登记值（未建树）。 */
    XFileDialog_setItemDelegate(dlg, (void*)delegate);
    XQ_CHECK(XFileDialog_itemDelegate(dlg) == (void*)delegate);

    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfdChild(dlg, "qt_file_dialog_view");
    XQ_REQUIRE(view != NULL);
    /* 装配后接线到视图：视图委托即登记值（编辑路径 + 绘制路径）。
     * 绘制面（[delegate-gate 2026-11-28]）：两视图条目内容一律走生效
     * 委托——List = XListView 逐行 paint_base；Detail = XTreeWidget 逐列
     * xtw_paintCellByDelegate；缺省槽亦消费（渲染链像素锁见
     * itemDelegateDrivesDefaultPaintChain / 覆写链见
     * detailTreePaintConsultsDelegate）。 */
    XQ_CHECK(XAbstractItemView_itemDelegate((XAbstractItemView*)view) ==
             (void*)delegate);
    XQ_CHECK(XFileDialog_itemDelegate(dlg) == (void*)delegate);

    /* 运行期换委托：立即接到视图。 */
    {
        XItemDelegate* d2 = XItemDelegate_create();
        XQ_REQUIRE(d2 != NULL);
        XFileDialog_setItemDelegate(dlg, (void*)d2);
        XQ_CHECK(XAbstractItemView_itemDelegate((XAbstractItemView*)view) ==
                 (void*)d2);
        /* NULL 恢复默认：视图与 getter 同为空。 */
        XFileDialog_setItemDelegate(dlg, NULL);
        XQ_CHECK(XAbstractItemView_itemDelegate((XAbstractItemView*)view) ==
                 NULL);
        XQ_CHECK(XFileDialog_itemDelegate(dlg) == NULL);
        XClassDelete((XClass*)d2);
    }

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
    XClassDelete((XClass*)delegate);
}

/* ==================== P3-47 setLabelText 三角色接线 =================== */

XQ_TEST(XFileDialog, labelTextDrivesControls)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XString* t;
    XWidget* cancel;
    XWidget* ok;
    XWidget* nameLabel;
    XWidget* typeLabel;
    XQ_REQUIRE(dlg != NULL);

    t = XString_create_utf8("名称:");
    XQ_REQUIRE(t != NULL);
    XFileDialog_setLabelText(dlg, XFileDialogDialogLabel_FileName, t);
    XClassDelete((XClass*)t);
    t = XString_create_utf8("类型:");
    XQ_REQUIRE(t != NULL);
    XFileDialog_setLabelText(dlg, XFileDialogDialogLabel_FileType, t);
    XClassDelete((XClass*)t);
    t = XString_create_utf8("不要");
    XQ_REQUIRE(t != NULL);
    XFileDialog_setLabelText(dlg, XFileDialogDialogLabel_Reject, t);
    XClassDelete((XClass*)t);
    t = XString_create_utf8("好");
    XQ_REQUIRE(t != NULL);
    XFileDialog_setLabelText(dlg, XFileDialogDialogLabel_Accept, t);
    XClassDelete((XClass*)t);

    XWidget_show((XWidget*)dlg);

    /* Reject → 取消钮文本；Accept → 确定钮文本（Accept 为既有接线）。 */
    cancel = xfdChild(dlg, "qt_file_dialog_cancel");
    XQ_REQUIRE(cancel != NULL);
    XQ_CHECK(strcmp(xfdCStr(XString_toUtf8(
                        XAbstractButton_text((XAbstractButton*)cancel))),
                    "不要") == 0);
    ok = xfdChild(dlg, "qt_file_dialog_ok");
    XQ_REQUIRE(ok != NULL);
    XQ_CHECK(strcmp(xfdCStr(XString_toUtf8(
                        XAbstractButton_text((XAbstractButton*)ok))),
                    "好") == 0);

    /* FileName/FileType → 两个底部标签。
     * 口径改用「按 objectName 经 findChild 取回」（与本文件其余命名子
     * 控件同一套路）：旧写法遍历 XObject_children 把每个子对象强转
     * XWidget 再比 XClassGetVtable==XLabel_class_init()，既依赖
     * 「类表单例指针等于实例 vtable」这一不成立的前提（实例 vt 为
     * 每对象一份拷贝），又会把非控件子对象（布局/装饰 XObject）一起
     * 强转读到脏指针 ⇒ 断言恒假/段错误。命名标签在 xff_buildInto
     * 装配时由 xff_setName 登记（XFF_NAME_NAMELABEL/TYPELABEL）。 */
    nameLabel = xfdChild(dlg, "qt_file_dialog_name_label");
    XQ_REQUIRE(nameLabel != NULL);
    XQ_CHECK(strcmp(xfdCStr(XString_toUtf8(
                        XLabel_text((XLabel*)nameLabel))), "名称:") == 0);
    typeLabel = xfdChild(dlg, "qt_file_dialog_type_label");
    XQ_REQUIRE(typeLabel != NULL);
    XQ_CHECK(strcmp(xfdCStr(XString_toUtf8(
                        XLabel_text((XLabel*)typeLabel))), "类型:") == 0);

    /* LookIn 无对应控件（Win10 地址行无「目录:」标签）：仅存取。 */
    t = XString_create_utf8("目录");
    XQ_REQUIRE(t != NULL);
    XFileDialog_setLabelText(dlg, XFileDialogDialogLabel_LookIn, t);
    XClassDelete((XClass*)t);
    XQ_CHECK(xfdTakeEq(XFileDialog_labelText(dlg,
                                             XFileDialogDialogLabel_LookIn),
                       "目录"));

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== P0-31 ExistingFiles 多选回归锁（F 批） ==========
 * Qt 6.8.3 原文 qfiledialog.cpp:1686-1702：QFileDialog::setFileMode 把
 * fileMode 兑现为视图 selectionMode——ExistingFiles ⇒
 * QAbstractItemView::ExtendedSelection，其余（AnyFile/ExistingFile/
 * Directory）⇒ SingleSelection。X 侧两处兑现点：
 *   XFileDialog.c:582-583（setFileMode：视图已装配时随动）
 *   XFileDialog.c:3861（装配体 xff_buildInto 收尾：先设模式后首显）
 * 未显式设置时树缺省 SelectRows+SingleSelection 会让 ExistingFiles 多选
 * 退化（本用例锁的就是这条）。查询走公开接口
 * XAbstractItemView_selectionMode（XAbstractItemView.h:367；实现
 * XAbstractItemView.c:596-599 与 setter 读写同一 m_selectionMode）。 */

XQ_TEST(XFileDialog, existingFilesSelectionMode)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XTreeWidget* view;
    XQ_REQUIRE(dlg != NULL);

    /* ① 先 setFileMode(ExistingFiles) 再首显：走装配体收尾兑现点
     * （XFileDialog.c:3861）——首显后视图须为 ExtendedSelection。 */
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFiles);
    XWidget_show((XWidget*)dlg);
    view = (XTreeWidget*)xfdChild(dlg, "qt_file_dialog_view");
    /* 取不到文件列表视图即前置条件不成立：明确判失败并提前返回，
     * 不再让下面的模式断言被 if(view) 守卫静默跳过（与本文件 767 行
     * 同款 REQUIRE 风格）。 */
    XQ_REQUIRE(view != NULL);
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_ExtendedSelection);

    /* ② 已装配时 setFileMode 随动（XFileDialog.c:582-583）：切回
     * ExistingFile ⇒ SingleSelection，fileMode getter 同步。 */
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XQ_EQ_I64(XFileDialog_fileMode(dlg), XFileDialog_ExistingFile);
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_SingleSelection);

    /* ③ 往返不残留：ExistingFile→ExistingFiles→AnyFile→Directory→
     * ExistingFiles→ExistingFile（6 个状态、5 次切换），每步选择模式
     * 都须紧跟当前 fileMode（不残留上一次的 ExtendedSelection）。 */
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFiles);
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_ExtendedSelection);
    XFileDialog_setFileMode(dlg, XFileDialog_AnyFile);
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_SingleSelection);
    XFileDialog_setFileMode(dlg, XFileDialog_Directory);
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_SingleSelection);
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFiles);
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_ExtendedSelection);
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XQ_EQ_I64(XFileDialog_fileMode(dlg), XFileDialog_ExistingFile);
    XQ_EQ_I64(XAbstractItemView_selectionMode((XAbstractItemView*)view),
              XAbstractItemViewSelectionMode_SingleSelection);

    /* ④ 收口：隐藏装配体 + 删除对话框。xfdChild 为借用子控件，不另释放；
     * 本组不含 XQ_ 断言，零泄漏由 xq_align.h 头注释设计要点③
     * （:13-15）的宿主泄漏门按用例前后堆计数判定。 */
    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== MIME 过滤器：生成名称过滤器 + 选中回读 ====================
 * Qt 6.8.3 依据（qtbase/src/widgets/dialogs/qfiledialog.cpp）：
 *   - setMimeTypeFilters(QStringList)（:1563-1574）：逐 MIME 经
 *     nameFilterForMime 生成名称过滤器（:1531-1544：无效 MIME→空串、
 *     application/octet-stream→"All files (*)"、其余
 *     `comment (globPatterns…)`），交 setNameFilters（整体替换 +
 *     useNameFilter(0) 选中首条，:1437），最后把**原 MIME 列表**记进
 *     options（:1573，位于 setNameFilters 之后）。
 *   - selectMimeTypeFilter（:1593-1610）：nameFilterForMime 非空才
 *     selectNameFilter（未知 MIME 不改当前名称过滤器）。
 *   - selectedMimeTypeFilter（:1616-1635）：**由当前选中名称过滤器反推**
 *     MIME（HideNameFilterDetails 时先去细节比较，:1627-1630）。
 * 本库无 QMimeDatabase ⇒ 内置 MIME 表（XFileDialog.c 的 xff_mimeTable）。
 * 本用例锁：nameFilters 同步、选中往返、未知 MIME 丢弃但仍登记、清空。 */

XQ_TEST(XFileDialog, mimeTypeFiltersDriveNameFilters)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XStringList* mimes;
    XStringList* names;
    XQ_REQUIRE(dlg != NULL);

    mimes = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(mimes != NULL);
    XStringList_push_back_utf8(mimes, "image/*");
    XStringList_push_back_utf8(mimes, "text/html");
    XStringList_push_back_utf8(mimes, "application/octet-stream");
    XStringList_push_back_utf8(mimes, "application/x-unknown-xyz");
    XFileDialog_setMimeTypeFilters(dlg, mimes);
    XClassDelete((XClass*)mimes); /* setter 深拷贝（Qt options 语义）。 */

    /* ① mimeTypeFilters() 原样登记（含表外 MIME；qfiledialog.cpp:1573）。 */
    names = XFileDialog_mimeTypeFilters(dlg);
    XQ_REQUIRE(names != NULL);
    XQ_EQ_I64(xfdCount(names), 4);
    XQ_CHECK(xfdAtEq(names, 0, "image/*"));
    XQ_CHECK(xfdAtEq(names, 1, "text/html"));
    XQ_CHECK(xfdAtEq(names, 2, "application/octet-stream"));
    XQ_CHECK(xfdAtEq(names, 3, "application/x-unknown-xyz"));
    XClassDelete((XClass*)names);

    /* ② nameFilters() 同步为逐 MIME 生成的过滤器串（表外 MIME 丢弃；
     * qfiledialog.cpp:1567-1570），并选中首条（:1437）。 */
    names = XFileDialog_nameFilters(dlg);
    XQ_REQUIRE(names != NULL);
    XQ_EQ_I64(xfdCount(names), 3);
    XQ_CHECK(xfdAtEq(names, 0,
                     "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.svg)"));
    XQ_CHECK(xfdAtEq(names, 1, "HTML files (*.html *.htm)"));
    XQ_CHECK(xfdAtEq(names, 2, "All files (*)"));
    XClassDelete((XClass*)names);
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.svg)"));

    /* ③ selectedMimeTypeFilter 由选中名称过滤器反推（:1616-1635）。 */
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedMimeTypeFilter(dlg), "image/*"));

    /* ④ selectMimeTypeFilter 切换名称过滤器（:1593-1610）。 */
    {
        XString* mime = XString_create_utf8("text/html");
        XQ_REQUIRE(mime != NULL);
        XFileDialog_selectMimeTypeFilter(dlg, mime);
        XClassDelete((XClass*)mime);
    }
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "HTML files (*.html *.htm)"));
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedMimeTypeFilter(dlg), "text/html"));

    /* ⑤ 表外 MIME：nameFilterForMime 为空 ⇒ 不改名称过滤器；
     * selectedMimeTypeFilter 仍按当前名称过滤器反推（不能回显上次
     * select 的参数——Qt 只把它记成 initiallySelectedMimeTypeFilter，
     * :1597，读取面不消费）。 */
    {
        XString* mime = XString_create_utf8("application/x-unknown-xyz");
        XQ_REQUIRE(mime != NULL);
        XFileDialog_selectMimeTypeFilter(dlg, mime);
        XClassDelete((XClass*)mime);
    }
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg),
                       "HTML files (*.html *.htm)"));
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedMimeTypeFilter(dlg), "text/html"));

    /* ⑥ 大小写不敏感（MIME 名归一化；QMimeDatabase 同款）。 */
    {
        XString* mime = XString_create_utf8("TEXT/HTML");
        XQ_REQUIRE(mime != NULL);
        XFileDialog_selectMimeTypeFilter(dlg, mime);
        XClassDelete((XClass*)mime);
    }
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedMimeTypeFilter(dlg), "text/html"));

    /* ⑦ 已装配实例路径：过滤器下拉同步重建 + 选中跟随。 */
    XWidget_show((XWidget*)dlg);
    {
        XWidget* w = xfdChild(dlg, "qt_file_dialog_filter_combo");
        XComboBox* combo = (XComboBox*)w;
        XString* mime;
        XQ_REQUIRE(combo != NULL);
        mimes = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        XQ_REQUIRE(mimes != NULL);
        XStringList_push_back_utf8(mimes, "image/*");
        XStringList_push_back_utf8(mimes, "text/html");
        XStringList_push_back_utf8(mimes, "application/octet-stream");
        XStringList_push_back_utf8(mimes, "application/x-unknown-xyz");
        XFileDialog_setMimeTypeFilters(dlg, mimes);
        XClassDelete((XClass*)mimes);
        XQ_EQ_I64(XComboBox_count(combo), 3); /* 表外 MIME 不进下拉。 */
        XQ_EQ_I64(XComboBox_currentIndex(combo), 0);
        XQ_CHECK(strcmp(xfdCStr(XComboBox_currentText_2(combo)),
                        "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.svg)")
                 == 0);
        mime = XString_create_utf8("text/html");
        XQ_REQUIRE(mime != NULL);
        XFileDialog_selectMimeTypeFilter(dlg, mime);
        XClassDelete((XClass*)mime);
        XQ_EQ_I64(XComboBox_currentIndex(combo), 1);
        XQ_CHECK(strcmp(xfdCStr(XComboBox_currentText_2(combo)),
                        "HTML files (*.html *.htm)") == 0);
    }

    /* ⑧ setMimeTypeFilters(NULL)：名称过滤器清空（Qt 空列表 →
     * setNameFilters(空)），MIME 列表清空，回读均为空。 */
    XFileDialog_setMimeTypeFilters(dlg, NULL);
    {
        XStringList* clearedMime = XFileDialog_mimeTypeFilters(dlg);
        XQ_REQUIRE(clearedMime != NULL);
        XQ_EQ_I64(xfdCount(clearedMime), 0);
        XClassDelete((XClass*)clearedMime);
    }
    {
        XStringList* cleared = XFileDialog_nameFilters(dlg);
        XQ_REQUIRE(cleared != NULL);
        XQ_EQ_I64(xfdCount(cleared), 0);
        XClassDelete((XClass*)cleared);
    }
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedNameFilter(dlg), ""));
    XQ_CHECK(xfdTakeEq(XFileDialog_selectedMimeTypeFilter(dlg), ""));

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
#if XPIXMAPCACHE_ON
    /* 装配期的 XStyle 标准图标经 XIcon_pixmap 落全局像素图缓存（纯性能
     * 缓存、非所有权泄漏）⇒ 收尾清缓存把条目还给基线（同
     * XComboBoxAlignTest.c:1344-1347 的「收自己的账」口径）。 */
    XPixmapCache_clear();
#endif
}

/* ==================== 图标提供者：provider 覆盖 XStyle 装饰 ====================
 * Qt 6.8.3 依据：
 *   - QAbstractFileIconProvider::icon(IconType)/icon(const QFileInfo&) 两虚槽
 *     （qabstractfileiconprovider.h:28-29）；QFileDialog::setIconProvider 把
 *     provider 交给 QFileSystemModel（qfiledialog.cpp:1946-1956），条目的
 *     DecorationRole 即 provider 产物。
 *   - QFileDialog::setOptions 的 DontUseCustomDirectoryIcons 分支把对话框
 *     选项位推给 provider（qfiledialog.cpp:794-799）。
 * 本库消费点 = List 视图条目装饰（xff_fillListView）：provider 优先、
 * 空图标回落 XStyle。本用例用「纯红 16×16」测试 provider：
 *   - 装上 provider ⇒ 装饰换成红色图（与 XStyle 基线不同指针/不同色）；
 *   - 撤销 provider ⇒ 装饰回落到基线同一张 XStyle 图（指针相等）；
 *   - DontUseCustomDirectoryIcons ⇒ provider options 位同向跟随。 */

XCLASS_DEFINE_BEGING(XfdTestIconProvider)
XCLASS_DEFINE_EXTEND_END(XfdTestIconProvider, XAbstractFileIconProvider)

typedef struct XfdTestIconProvider
{
    XAbstractFileIconProvider m_base; /**< 基类；必须是第一个。 */
} XfdTestIconProvider;

/** @brief 测试 provider：任意类别都给纯红 16×16 图标（out 已初始化）。 */
static void xfd_testProviderIcon(XAbstractFileIconProvider* self, int type,
                                 XIcon* out)
{
    XPixmap pixmap;
    (void)self;
    (void)type;
    if (!out) return;
    XPixmap_init_ex(&pixmap, 16, 16);
    XPixmap_fill(&pixmap, 0xFFFF0000u); /* ARGB 不透明红。 */
    XIcon_addPixmap(out, &pixmap, XIconMode_Normal, XIconState_Off);
    XClassDeinit((XClass*)&pixmap);
}

/** @brief 测试 provider：文件信息分支同给红图（锁 IconInfo 虚槽被消费）。 */
static void xfd_testProviderIconInfo(XAbstractFileIconProvider* self,
                                     const XFileInfo* info, XIcon* out)
{
    (void)info;
    xfd_testProviderIcon(self, XAbstractFileIconProvider_File, out);
}

static XVtable* XfdTestIconProvider_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XfdTestIconProvider)
    XVTABLE_INHERIT_XCLASS(XAbstractFileIconProvider);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractFileIconProvider_Icon,
                             xfd_testProviderIcon);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractFileIconProvider_IconInfo,
                             xfd_testProviderIconInfo);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化测试 provider（栈对象；析构用 XClassDeinit）。 */
static void xfd_testProviderInit(XfdTestIconProvider* self)
{
    if (!self) return;
    XAbstractFileIconProvider_init(&self->m_base);
    XClassSetVtable(self, XfdTestIconProvider);
}

/** @brief 取装饰图中心像素 RGB（无图返回 false）。 */
static bool xfd_decoCenterRgb(const void* deco, int* r, int* g, int* b)
{
    XColor color;
    if (!deco) return false;
    color = XImage_pixelColor((const XImage*)deco, 8, 8);
    XColor_getRgb(&color, r, g, b, NULL);
    return true;
}

XQ_TEST(XFileDialog, iconProviderDrivesEntryDecoration)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XfdTestIconProvider provider;
    XAbstractItemView* view;
    XAbstractItemModel* model;
    const void* baseDeco;
    int r = 0, g = 0, b = 0;
    XQ_REQUIRE(dlg != NULL);

    xfd_testProviderInit(&provider);
    XWidget_show((XWidget*)dlg);
    {
        XWidget* w = xfdChild(dlg, "qt_file_dialog_list_view");
        XQ_REQUIRE(w != NULL);
        view = (XAbstractItemView*)w;
    }
    model = XAbstractItemView_model(view);
    XQ_REQUIRE(model != NULL);
    /* List 视图恒有「.. (上级目录)」行 ⇒ 行数 ≥ 1（条目装饰可观测）。 */
    XQ_CHECK(XAbstractItemModel_rowCount(model) > 0);

    /* ① 基线：无 provider，装饰来自 XStyle（非红）。 */
    baseDeco = XAbstractItemView_itemDecoration(view, 0, 0);
    XQ_CHECK_PTR(baseDeco);
    if (xfd_decoCenterRgb(baseDeco, &r, &g, &b))
        XQ_CHECK_MSG(!(r == 255 && g == 0 && b == 0),
                     "无 provider 时装饰不应来自测试 provider（rgb=%d,%d,%d）",
                     r, g, b);

    /* ② 装上 provider：装饰换成 provider 产物（纯红）；上行目录行走
     * icon(IconType)、普通条目走 icon(const XFileInfo*) 两个虚槽。 */
    XFileDialog_setIconProvider(dlg, &provider.m_base);
    XQ_CHECK(XFileDialog_iconProvider(dlg) == &provider.m_base);
    {
        const void* deco = XAbstractItemView_itemDecoration(view, 0, 0);
        XQ_CHECK_PTR(deco);
        XQ_CHECK_MSG(deco != baseDeco,
                     "provider 装饰应按行重新生成（不是复用 XStyle 固定图）");
        if (xfd_decoCenterRgb(deco, &r, &g, &b))
            XQ_CHECK_MSG(r == 255 && g == 0 && b == 0,
                         "上行目录行装饰应取 provider icon(IconType) 红图"
                         "（rgb=%d,%d,%d）",
                         r, g, b);
    }
    if (XAbstractItemModel_rowCount(model) > 1) {
        const void* deco = XAbstractItemView_itemDecoration(view, 1, 0);
        XQ_CHECK_PTR(deco);
        if (deco && xfd_decoCenterRgb(deco, &r, &g, &b))
            XQ_CHECK_MSG(r == 255 && g == 0 && b == 0,
                         "普通条目装饰应取 provider icon(const XFileInfo*)"
                         " 红图（rgb=%d,%d,%d）",
                         r, g, b);
    }

    /* ③ 撤销 provider：回落 XStyle 固定图（与基线**同一张**借用图）。 */
    XFileDialog_setIconProvider(dlg, NULL);
    XQ_CHECK(XFileDialog_iconProvider(dlg) == NULL);
    XQ_CHECK(XAbstractItemView_itemDecoration(view, 0, 0) == baseDeco);

    /* ④ DontUseCustomDirectoryIcons 下发 provider options
     * （qfiledialog.cpp:794-799：位同向 set/clear，其它位保留）。 */
    XFileDialog_setIconProvider(dlg, &provider.m_base);
    XQ_EQ_I64(XAbstractFileIconProvider_options_base(&provider.m_base), 0);
    XFileDialog_setOption(dlg, XFileDialog_DontUseCustomDirectoryIcons, true);
    XQ_CHECK((XAbstractFileIconProvider_options_base(&provider.m_base) &
              XAbstractFileIconProvider_DontUseCustomDirectoryIcons) != 0);
    XFileDialog_setOption(dlg, XFileDialog_DontUseCustomDirectoryIcons, false);
    XQ_CHECK((XAbstractFileIconProvider_options_base(&provider.m_base) &
              XAbstractFileIconProvider_DontUseCustomDirectoryIcons) == 0);
    XFileDialog_setIconProvider(dlg, NULL);

    XWidget_hide((XWidget*)dlg);
    XClassDeinit((XClass*)&provider);
    XClassDelete(dlg);
#if XPIXMAPCACHE_ON
    /* provider 图标经 XIcon_pixmap 渲染 ⇒ 每个资源向全局像素图缓存插 1 条
     * （qt_icon_scale/ 前缀，纯性能缓存、非所有权泄漏）。收尾清缓存把条目
     * 还给基线——与 XComboBoxAlignTest.c:1344-1347 同款「收自己的账」。 */
    XPixmapCache_clear();
#endif
}

/* ==================== 代理模型：默认 NULL + 视图实际模型优先 ====================
 * Qt 6.8.3 依据：QFileDialog 构造期 d->proxyModel = nullptr
 * （qfiledialog.cpp:517）；QFileDialog::proxyModel 直接回 d->proxyModel
 * （:3215-3219）；setProxyModel 同值早退（:3160-3164）。
 * 本库无 XAbstractProxyModel 类型 ⇒ setProxyModel 只登记（不换视图模型，
 * 见实现注记）；proxyModel 读取顺序 = 视图实际模型（List 视图若不是对话框
 * 自己填行的源模型即视为代理）→ 登记值 → NULL。 */

XQ_TEST(XFileDialog, proxyModelReportsViewModelOrDefaultNull)
{
    XFileDialog* dlg = XFileDialog_create(NULL, 0);
    XAbstractItemModel* foreign;
    XAbstractItemView* view;
    XAbstractItemModel* original;
    XQ_REQUIRE(dlg != NULL);

    /* ① 缺省 NULL（Qt 构造期 nullptr）。 */
    XQ_CHECK(XFileDialog_proxyModel(dlg) == NULL);

    /* ② 未装配：登记值往返（Qt 构造期 d->proxyModel 已可在用）。 */
    XFileDialog_setProxyModel(dlg, (void*)dlg);
    XQ_CHECK(XFileDialog_proxyModel(dlg) == (void*)dlg);
    XFileDialog_setProxyModel(dlg, NULL);
    XQ_CHECK(XFileDialog_proxyModel(dlg) == NULL);

    /* ③ 装配后：List 视图用的是对话框自己的源模型 ⇒ 无代理 ⇒ NULL。 */
    XWidget_show((XWidget*)dlg);
    {
        XWidget* w = xfdChild(dlg, "qt_file_dialog_list_view");
        XQ_REQUIRE(w != NULL);
        view = (XAbstractItemView*)w;
    }
    XQ_CHECK(XFileDialog_proxyModel(dlg) == NULL);

    /* ④ 外部把 List 视图换成另一个模型（任何代理装配路径的等价物）：
     * getter 必须报**视图实际使用的模型**。 */
    foreign = XAbstractItemModel_create();
    XQ_REQUIRE(foreign != NULL);
    original = XAbstractItemView_model(view);
    XQ_REQUIRE(original != NULL);
    XAbstractItemView_setModel_base(view, foreign);
    XQ_CHECK(XFileDialog_proxyModel(dlg) == (void*)foreign);
    XAbstractItemView_setModel_base(view, original);
    XQ_CHECK(XFileDialog_proxyModel(dlg) == NULL);
    XClassDelete((XClass*)foreign);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
#if XPIXMAPCACHE_ON
    /* 装配期的 XStyle 标准图标落全局像素图缓存（纯性能缓存）⇒ 清回基线。 */
    XPixmapCache_clear();
#endif
}

#endif /* XFILE_ON && XDIR_ON */

#endif /* 模块开关 */
