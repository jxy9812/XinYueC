/******************************************************************************
 * @file       XFileDialog.c
 * @brief      文件对话框控件实现（对标 Qt 6.8 QFileDialog 公共 API）。
 * @details    与同名头文件的公共 API 一一对应。静态便捷函数创建临时实例、
 *             应用存储 setter（caption→窗口标题、dir→directory、filter→
 *             nameFilters、options），但无 GUI 对话框环境不执行模态循环，
 *             统一返回默认值（空串/空列表）；信号由应用按 Qt 载荷语义
 *             手动触发（测试用 XObject_emitSignal）。枚举数值与 Qt 6.8.3
 *             qfiledialog.h 核对一致。
 * @note       本文件不依赖任何平台 API；原生文件浏览为后续扩展。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XStringUtils.h"  /* strtok 直出改经可重入分词器（外部依赖约束） */
#include "XGuiConfig.h"
#include "XString.h"
#include "XStringList.h"
#include "XByteArray.h"
#include "XDataStream.h"   /* saveState/restoreState 私有格式序列化（P3-41/42） */
#include "XMemory.h"
#include "XVarList.h"
#include "XEvent.h"
/* 真实弹窗依赖（对标 Qt QFileDialog 静态便捷函数的对话框组装路径）：
   格式化与字符串原语统一经 XStringUtils（XSnprintf/XStrlen/XStrcmp/
   XStrstr/XStrchr/XStrrchr，外部依赖约束），不引入 C 标准库头。 */
#include "XSystem.h"           /* XSystem_environment：家目录回退/导航窗格 */
#include "XDateTime.h"         /* xff_nowMs：单调毫秒（时间源统一经 XDateTime） */
#include "XCoreApplication.h"  /* qApp 等价物：有应用实例才允许模态循环 */
#include "XGuiApplication.h"   /* 主屏查询（弹窗居中） */
#include "XScreen.h"           /* 屏幕几何 */
#include "XObject.h"           /* 动态属性：delegate/proxy 借用登记 */
#include "XVariant.h"          /* Ptr 变体承载不透明指针 */
#include "XLabel.h"            /* 目录/文件名/类型标签 */
#include "XLineEdit.h"         /* 文件名编辑 */
#include "XComboBox.h"         /* 目录路径与过滤器下拉 */
#include "XListView.h"         /* 导航窗格列表 */
#include "XTreeWidget.h"       /* 文件列表（Win10 详情多列：名称/大小/类型） */
#include "XAbstractScrollArea.h" /* 列表滚动状态同步（setContentSize/滚动条） */
#include "XAbstractItemModel.h"/* 导航窗格数据模型 */
#include "XPushButton.h"       /* 确定/取消/后退/上级 */
#include "XBoxLayout.h"        /* 对话框布局 */
#include "XPalette.h"          /* Win10 观感按控件级调色（面板白底/输入白底） */
#include "XDir.h"              /* 目录列举（XFILE_ON && XDIR_ON 时生效） */
#include "XFileInfo.h"         /* 条目大小/类型（W10b-3 详情列数据） */
#include "XFileSystem_config.h" /* XFILE_ON 定义源（内容读写便捷函数门控） */
#if XFILE_ON
#include "XFile.h"             /* 文件字节流读写（getOpenFileContent/
                                * saveFileContent 的内容管线） */
#endif

#if XWIDGET_ON && XDIALOG_ON

#include "XFileDialog.h"
#include "XWidget_Protected.h"
/* [B3 filedlg] List/Detail 双视图：两视图常驻同一 XStackedWidget（对标
 * Qt qFileDialogUi->stackedWidget 双页，qfiledialog.ui:180-236：page
 * 184-209 载 listView、page_2 210-235 载 treeView）。
 * XSTACKEDWIDGET_ON 与 XDIALOG_ON 的裁剪条件同源（XGuiConfig.h:861-871
 * 与 :916 同在「!XWIDGET_ON || !XGUIAPPLICATION_ON || !XWINDOW_ON」块内
 * ⇒ 本文件门控（XWIDGET_ON && XDIALOG_ON）成立时该开关恒为 1）。 */
#include "XStackedWidget.h"
#include "XImage.h"              /* List 视图条目装饰图（XStyle 标准位图转存） */
#include "XPixmap.h"             /* XStyle_standardPixmap_base 产物 → XImage */
#include "XIcon.h"               /* 图标提供者产物（XIcon → 装饰 XImage） */
#include "XStyle.h"              /* XStyleSP_DirClosedIcon/XStyleSP_FileIcon */
#include "XItemSelectionModel.h" /* 双视图选中集合按路径同步 */
/* accept 校验的 itemNotFound/itemAlreadyExists 提示弹窗（对标 Qt
 * QFileDialogPrivate 的 QMessageBox 用法）：依赖与 XMessageBox.h 同款
 * 门（缺一裁剪配置时静默跳过弹窗，仅保留「不关窗」语义）。 */
#if XMESSAGEBOX_ON && XDIALOGBUTTONBOX_ON && XPUSHBUTTON_ON && XLABEL_ON
#include "XMessageBox.h"
#define XFF_POPUP_ON 1
#endif

#if XFILE_ON && XDIR_ON
/* W10 表头段点击排序（实例级虚表接管承载；定义在真实弹窗组装区）：
 * XTreeWidget 表头为自绘带、无 sectionClicked 信号源，且框架指针
 * 事件经 XWidget_sendEvent 直投控件事件槽（绕过 notify/事件过滤器
 * 链）——故以克隆树实例虚表、替换 EXWidget_MousePressEvent 槽的
 * 钩子承载段点击拦截。 */
static void xff_treePressHook(XWidget* self, XEvent* event);
static int xff_treeSectionAt(const XTreeWidget* view, int x);
static void xff_headerClicked(XFileDialog* dlg, int section);
static bool xff_sortViewInstall(XFileDialog* dlg, XTreeWidget* view);
static void xff_sortViewUninstall(void);
#endif

/* ==================== 内部辅助 ==================== */

/** @brief 释放并清空拥有型 XString 字段。 */
static void xfiledialog_freeString(XString** slot)
{
    if (slot && *slot) {
        XClassDelete((XClass*)*slot);
        *slot = NULL;
    }
}

/** @brief 深拷贝 XString；NULL 视为空串。失败返回 NULL（按空处理）。 */
static XString* xfiledialog_dupString(const XString* src)
{
    if (!src) return XString_create();
    return XString_create_copy(src);
}

/* 子控件 objectName 常量（对标 Qt 对话框私有子对象命名；槽内经
 * findChild 取回）。前置到析构帧（VXFileDialog_deinit 的排序钩子属主
 * 核对需 XFF_NAME_VIEW 查子控件）。 */
#define XFF_NAME_DIRCOMBO "qt_file_dialog_dir_combo"
#define XFF_NAME_VIEW     "qt_file_dialog_view"
#define XFF_NAME_NAMEEDIT "qt_file_dialog_name_edit"
#define XFF_NAME_FILTERCOMBO "qt_file_dialog_filter_combo"
#define XFF_NAME_OK       "qt_file_dialog_ok"
#define XFF_NAME_CANCEL   "qt_file_dialog_cancel"
#define XFF_NAME_NAV      "qt_file_dialog_sidebar"
#define XFF_NAME_UPBTN    "qt_file_dialog_up_button"
#define XFF_NAME_BACKBTN  "qt_file_dialog_back_button"
#define XFF_NAME_SEARCH   "qt_file_dialog_search_box"
#define XFF_NAME_NAMELABEL "qt_file_dialog_name_label"
#define XFF_NAME_TYPELABEL "qt_file_dialog_type_label"
/* [B3 filedlg] 双视图容器与 List 视图（对标 Qt qFileDialogUi->stackedWidget
 * / listView 的子对象命名；两视图均在容器内 ⇒ 取回入口递归查找）。 */
#define XFF_NAME_VIEWSTACK "qt_file_dialog_view_stack"
#define XFF_NAME_LISTVIEW  "qt_file_dialog_list_view"

/* 前置声明（定义在文件后部装配区/收尾区）：
 * - xff_childByName：按 objectName 查子控件（递归）；
 * - xff_sortViewUninstall：树实例虚表接管回收（deinit 属主核对）；
 * - xff_buildInto：控件树装配体（P3-37 拆分；showEvent 首显装配与
 *   静态便捷路径共用同一份装配体与回收纪律），其 XFFLayouts 形参待
 *   该类型于「布局句柄集」区完整定义后再声明。 */
#if XFILE_ON && XDIR_ON
static XWidget* xff_childByName(XDialog* dlg, const char* name);
static void xff_sortViewUninstall(void);
static XTreeWidget* xff_sortView; /* 定义见排序接管区（初值 NULL）。 */
/* 实例路径首显装配（P3-37）：真实现受 XFILE/XDIR 门控（装配依赖目录
 * 枚举）；showEvent 槽本身无门地注册进虚表（class_init 无条件），
 * 门关闭时槽内不调本助手。 */
static void xff_showEnsureBuilt(XFileDialog* dlg);
/* 已装配的文件列表树借用查询（未建树 NULL；setFilter/
 * setItemDelegate/restoreState/saveState 共用）。 */
static XTreeWidget* xff_viewOf(const XFileDialog* dlg);
/* [B3 filedlg] 双视图查询/切换（定义见文件末视图区）：
 * - xff_stackOf：双视图容器借用查询（未装配 NULL）；
 * - xff_listViewOf：List 视图借用查询（未装配 NULL）；
 * - xff_activeView：当前页对应的视图（Detail 树 / List 列表；未装配
 *   回落树）；
 * - xff_applyViewMode：按 m_viewMode 切页（含两视图选中集合同步）。 */
static XStackedWidget* xff_stackOf(const XFileDialog* dlg);
static XListView* xff_listViewOf(const XFileDialog* dlg);
static XAbstractItemView* xff_activeView(const XFileDialog* dlg);
static void xff_applyViewMode(XFileDialog* dlg);
/* 视图行数/行名/选中行的通用读取（树与列表双口径，见视图区）。 */
static int xff_viewRowCount(const XFileDialog* dlg,
                            const XAbstractItemView* view);
static const char* xff_viewRowName(const XFileDialog* dlg,
                                   const XAbstractItemView* view, int row);
static int xff_collectSelectedRowsOf(const XFileDialog* dlg,
                                     const XAbstractItemView* view,
                                     int** outRows);
/* 按 fileMode 应用视图选择模式（P0-31：ExistingFiles→ExtendedSelection、
 * 其余→SingleSelection；setFileMode 与装配体收尾共用；双视图同设）。 */
static void xff_applySelectionMode(XFileDialog* dlg);
/* 按当前目录/过滤器/搜索前缀/排序态重填文件列表（setDirectory 后
 * 视图随动；定义见目录枚举区）。 */
static void xff_refresh(XFileDialog* dlg);
/* [实例路径属性兑现 2026-11-17] 已装配控件树的属性同步助手（定义见
 * 目录枚举区末）：Qt 的 setDirectory/setNameFilter(s)/selectNameFilter/
 * setHistory/setSidebarUrls/setLabelText/setFileMode 在非原生对话框建树
 * 后都直接改对应控件（qfiledialog.cpp:923-958 setDirectory→setRootIndex、
 * :1415-1438 setNameFilters→fileTypeCombo 重建+useNameFilter(0)、
 * :1455-1475 selectNameFilter→combo 选中+useNameFilter、
 * :401-406 setSidebarUrls→sidebar->setUrls、
 * :2001-2006 setLabelText→setLabelTextControl(:1967-1995)、
 * :1686-1714 setFileMode→选择模式(:1696-1702)/标签与按钮文案(:1711-1712)）。
 * 未装配时均为纯状态写入，由 xff_buildInto 首装配
 * 兑现——两条路径不得各造一套文案规则。 */
static void xff_refreshFilterUi(XFileDialog* dlg, bool rebuildItems);
static void xff_rebuildDirCombo(XFileDialog* dlg);
static void xff_syncDirCombo(XFileDialog* dlg);
static void xff_rebuildNav(XFileDialog* dlg);
static void xff_applyModeUi(XFileDialog* dlg);
/* [Options 消费 2026-11-26] 已装配控件树按选项位刷新（对标 Qt
 * QFileDialog::setOptions 的 usingWidgets() 分支，qfiledialog.cpp:768-805：
 * ReadOnly ⇒ 模型只读 + 禁 newFolder/rename/delete，**文件名输入框仍可
 * 编辑**；本仓前三面均无对应物，见 xff_applyOptionsUi 注记）。
 * HideNameFilterDetails 由过滤器下拉显示文本消费，见 xff_filterDisplayText）。 */
static void xff_applyOptionsUi(XFileDialog* dlg);
static void xff_applyLabelTextUi(XFileDialog* dlg, XFileDialogDialogLabel label);
#endif
/* showEvent 槽自身无门（class_init 无条件注册虚表槽）。 */
static void VXFileDialog_showEvent(XWidget* self, XEvent* event);
/* keyPress 收口槽（[B23 base-keys 连带]）：侧栏 Return/Enter 消费，
 * class_init 无条件注册虚表槽。 */
static void VXFileDialog_keyPressEvent(XWidget* self, XEvent* event);

/* 不透明借用登记（delegate/proxy，定义在文件尾）：xff_buildInto 装配
 * 体（文件中部）需要回读登记值接入视图（P3-46），前置声明。 */
static void xfiledialog_setOpaqueRecord(XFileDialog* self,
                                        const char* keyUtf8, void* value);
static void* xfiledialog_opaqueRecord(const XFileDialog* self,
                                      const char* keyUtf8);

/* ==================== 目录/选中文件路径口径（Qt 6.8 对齐） ==========
 * 参考 qfiledialog.cpp:1058-1098（selectFile：相对名以当前目录补全为
 * 绝对路径、清空旧选择、空串忽略；绝对名同时把视图目录切到其父目录）
 * 与 :1291-1306（selectedFiles：无选择且 fileMode 不是
 * ExistingFile/ExistingFiles 时返回当前目录路径）。本机 Qt 6.8.0 /
 * 6.8.3 探针 F0/F5/F7 实测：
 *   - 空对话框 selectedFiles()==[当前工作目录]（AnyFile）；
 *   - selectFile("a.txt") 后 [cwd/a.txt]；再 selectFile("b.txt") 后
 *     仍是**一条** [cwd/b.txt]（替换不是累积）；
 *   - ExistingFile 模式无选择时 selectedFiles() 为空。 */

/** @brief Qt 缺省名称过滤器串（QFileDialogOptions::defaultNameFilterString
 *  → translate("QFileDialog", "All Files (*)")，qplatformdialoghelper.cpp:
 *  600-603；无翻译目录时即此英文原文）。 */
#define XFF_DEFAULT_NAME_FILTER "All Files (*)"

/** @brief 当前有效目录：显式 directory() 优先，否则 Qt 口径为进程当前
 *  工作目录（QDir::currentPath，qfiledialog.cpp:1291-1306 的 rootPath）。
 *  @return 新建 XString，调用方拥有；失败返回 NULL。 */
static XString* xff_effectiveDirectory(const XFileDialog* self)
{
    const char* dirUtf8;
    if (self && self->m_directory) {
        dirUtf8 = XString_toUtf8(self->m_directory);
        if (dirUtf8 && dirUtf8[0])
            return XString_create_copy(self->m_directory);
    }
#if XFILE_ON && XDIR_ON
    return XDir_currentPath();
#else
    return XString_create();
#endif
}

/** @brief 以目录补全文件名（QDir::filePath 语义：绝对名原样返回）。
 *  定义在真实弹窗组装区（文件后部，目录/名称拼接的既有单一实现）；
 *  此处前置声明供 selectFile 复用，避免两套拼接口径。 */
static XString* xff_joinPath(const XString* dir, const char* name);

/** @brief 绝对路径的父目录（QFileInfo::path；qfiledialog.cpp:1086-1092
 *  `QFileInfo(filename).absoluteDir().path()` + setDirectory）。
 *  @return 新建 XString，调用方拥有；失败返回 NULL。 */
static XString* xff_absoluteParentDir(const XString* filename)
{
    if (!filename) return NULL;
#if XFILE_ON && XDIR_ON && XFILEINFO_ON
    {
        XFileInfo* info = XFileInfo_create_2(filename);
        XString* out;
        if (!info) return NULL;
        out = XFileInfo_path(info);
        XClassDelete((XClass*)info);
        return out;
    }
#else
    /* 裁剪构建（XFILEINFO_ON=0）：不承担父目录改写，选择仍按绝对路径
     * 原样记录。 */
    return XString_create();
#endif
}

/** @brief 字符串信号参数释放回调：释放列表内拷贝的 XString。 */
static void xfiledialog_stringSignal_del(XVarList* list)
{
    XVarList_args_1(list, XString*, text);
    if (text)
        XClassDelete((XClass*)text);
}

/** @brief 列表信号参数释放回调：释放列表内拷贝的 XStringList。 */
static void xfiledialog_listSignal_del(XVarList* list)
{
    XVarList_args_1(list, XStringList*, files);
    if (files)
        XClassDelete((XClass*)files);
}

/** @brief 发射携带 XString* 深拷贝的信号；无接收者时释放参数列表。 */
static void xfiledialog_emitString(XFileDialog* self, size_t signal,
                                   const XString* text)
{
    XString* copy;
    XVarList* args;
    /* XSignal() 以 NULL 单参调用信号函数：self 为空时不得读取载荷。 */
    if (!self) return;
    copy = xfiledialog_dupString(text);
    if (!copy) return;
    args = XVarList_Create(XVar(XString*, copy));
    if (!args) {
        XClassDelete((XClass*)copy);
        return;
    }
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args,
                           xfiledialog_stringSignal_del, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_setArgsDel(args, xfiledialog_stringSignal_del);
        XVarList_delete(args);
    }
}

/** @brief 发射携带 XStringList* 深拷贝的信号；无接收者时释放参数列表。 */
static void xfiledialog_emitList(XFileDialog* self, size_t signal,
                                 const XStringList* files)
{
    XStringList* copy;
    XVarList* args;
    /* XSignal() 以 NULL 单参调用信号函数：self 为空时不得读取载荷。 */
    if (!self) return;
    if (!files) copy = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    else copy = XStringList_create_copy(files);
    if (!copy) return;
    args = XVarList_Create(XVar(XStringList*, copy));
    if (!args) {
        XClassDelete((XClass*)copy);
        return;
    }
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args,
                           xfiledialog_listSignal_del, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_setArgsDel(args, xfiledialog_listSignal_del);
        XVarList_delete(args);
    }
}

#if XFILE_ON && XDIR_ON
/* ==================== 布局句柄集与排空后回收登记 ====================
 * （取消崩溃根修 2026-10-21：静态便捷路径的收尾不得在取消/确定槽
 * 尚未返回、输入派发仍以本对话框子树为靶的栈窗口内同步删除任何
 * 子树对象——ASan 实抓：取消钮在 xff_teardown 同步删除后，控制权
 * 带着事件循环回到派发层，下一记落在对话框区域的鼠标事件派发到
 * 已释放的取消钮，XWidget_accumulateOffset 读已释放内存 UAF；
 * Windows MSVC 消息时序必现，Linux 视鼠标落点侥幸。回收一律延迟：
 *  - 对话框子树（含确定/取消钮）走 XObject_deleteLater（DeferredDelete
 *    事件的 loopLevel 语义对齐 Qt deleteLater，析构发生在控制权返回
 *    事件循环后的独立派发帧，与 XDialog_exec DeleteOnClose 同机制）；
 *  - 布局句柄与导航模型不随对话框子树级联（addLayout 语义归调用方
 *    删除，见 XFFLayouts 注记），经下方登记表挂到对话框析构帧兑现：
 *    VXFileDialog_deinit 是析构级联第一个子类帧（先于基类与子控件
 *    级联），此刻对话框与全部子控件仍存活，删除序安全——根布局
 *    先行（其 releaseItems 清子行 m_parentLayout 反指针
 *    XLayout.c:352-353、VXLayout_deinit 清对话框 m_layout 反指针
 *    XLayout.c:367-368）→ 子行布局 → 导航模型（导航窗格视图析构
 *    不解引用借用模型，VXAbstractItemView_deinit 无 m_model 触碰）。
 * 串行不变量：静态便捷路径同一时刻至多一个模态对话框（xff_execActive
 * 护栏），登记表单槽即可；owner 指针校验保证非本对话框的析构（嵌套
 * 早退 teardown 判空路径/显式实例用户直删）不误回收他人句柄。 */

/** @brief 布局句柄集：顶层布局 + 子行布局均由调用方删除（addLayout
 *  子布局不归父布局所有，对标 QLayout 所有权语义）。收尾改为随对话框
 *  析构帧延迟回收（登记于下方 s_xffPendingDlg，不再于 teardown 现场
 *  删除）。 */
typedef struct XFFLayouts
{
    XBoxLayout* root;     /**< 顶层垂直布局。 */
    XBoxLayout* navRow;   /**< 地址行（后退 + 上级按钮 + 标签 + 目录下拉 + 搜索框）。 */
    XBoxLayout* bodyRow;  /**< 主体行（导航窗格 + 文件列表树）。 */
    XBoxLayout* filterRow;/**< 过滤器行（标签 + 下拉）。 */
    XBoxLayout* nameRow;  /**< 文件名行（标签 + 编辑）。 */
    XBoxLayout* bar;      /**< 按钮行。 */
    XAbstractItemModel* navModel; /**< 导航窗格模型（视图不拥有，须自删）。
                                       文件列表树（XTreeWidget）用内建
                                       桥模型，无外部 model 需回收。 */
} XFFLayouts;

/* P3-37 前置声明：控件树装配体（定义在装配区；实例路径 showEvent 与
 * 静态便捷路径共用同一份装配体与回收纪律）。 */
static bool xff_buildInto(XFileDialog* dlg, const char* prefillName,
                          XFFLayouts* ls);

/** @brief 排空后回收登记表（owner 校验，见上方块注）。
 *  [P3-37 多槽化 2026-11-12] 原单槽的前提是「静态便捷路径同一时刻
 *  至多一个模态对话框」；实例路径（showEvent 首显装配）打破该不变量
 *  ——实例对话框可与静态便捷对话框并存。改固定多槽（8），按 owner
 *  登记/兑现：析构帧逐槽核对 owner 回收；同 owner 重复登记覆写本槽。
 *  槽满时的让位回收仅针对 fromTeardown 且当前不可见的登记（静态路径
 *  已收口、DeferredDelete 在册未析构的旧登记，2026-10-21 单槽覆写
 *  补丁的等价延续）；实例路径登记（fromTeardown=false）永不就地回收
 *  ——其对话框可能仍可见或稍后复显，就地回收导航模型即 UAF。 */
#define XFF_PENDING_SLOTS 8
typedef struct XFFPendingSlot
{
    XFileDialog* dlg;              /**< 登记 owner（NULL=空槽）。 */
    XBoxLayout* layouts[6];        /**< [0]=root，[1..5]=子行。 */
    XAbstractItemModel* navModel;  /**< 导航窗格模型。 */
    bool fromTeardown;             /**< true=静态便捷 teardown 登记
                                        （对话框已收口待析构）；false=
                                        实例路径 showEvent 装配登记
                                        （对话框存活可复显）。 */
} XFFPendingSlot;
static XFFPendingSlot s_xffPending[XFF_PENDING_SLOTS];

/** @brief 回收单个登记槽的句柄并清槽（owner 已核对）。删除序与反
 *  指针清理依据见上方块注：根布局先行（清子行 m_parentLayout 与
 *  对话框 m_layout 反指针）→ 子行布局 → 导航模型。 */
static void xff_pendingReclaimSlot(XFFPendingSlot* slot)
{
    int i;
    if (!slot || !slot->dlg) return;
    if (slot->layouts[0])
        XClassDelete((XLayout*)slot->layouts[0]);
    for (i = 1; i < 6; ++i) {
        if (slot->layouts[i])
            XClassDelete((XLayout*)slot->layouts[i]);
    }
    if (slot->navModel)
        XClassDelete((XClass*)slot->navModel);
    slot->dlg = NULL;
    for (i = 0; i < 6; ++i) slot->layouts[i] = NULL;
    slot->navModel = NULL;
    slot->fromTeardown = false;
}

/** @brief 对话框析构帧兑现登记：回收布局句柄与导航模型。逐槽核对
 *  owner，仅兑现登记 owner 即本次析构对话框的槽（VXFileDialog_deinit
 *  调用；删除序与反指针清理依据见上方块注）。 */
static void xff_backStackReleaseIfIdle(void);
static void xff_backStackDrainEntries(void);

static void xff_pendingReclaim(XFileDialog* dying)
{
    int i;
    if (!dying) return;
    for (i = 0; i < XFF_PENDING_SLOTS; ++i) {
        if (s_xffPending[i].dlg == dying)
            xff_pendingReclaimSlot(&s_xffPending[i]);
    }
}

/** @brief 登记：布局句柄与导航模型移交登记表，随对话框析构帧回收
 *  （时序与安全性见上方块注）。静态便捷路径（teardown）与实例路径
 *  （showEvent 装配）共用本入口——P3-37 纪律：两条装配路径不得各造
 *  一套回收机件（否则重演取消崩溃根修的 UAF）。 */
static void xff_pendingRegister(XFileDialog* dlg, const XFFLayouts* ls,
                                bool fromTeardown)
{
    int i;
    int slot = -1;
    if (!dlg || !ls) return;
    /* 同 owner 重复登记：覆写本槽（析构帧 owner 核对兜底）。 */
    for (i = 0; i < XFF_PENDING_SLOTS && slot < 0; ++i) {
        if (s_xffPending[i].dlg == dlg) slot = i;
    }
    /* 空槽优先。 */
    for (i = 0; i < XFF_PENDING_SLOTS && slot < 0; ++i) {
        if (!s_xffPending[i].dlg) slot = i;
    }
    /* 槽满：仅让位回收 fromTeardown 且当前不可见的登记（其对话框已
     * 收口、DeferredDelete 在册——2026-10-21 补丁同一安全论证：布局
     * 删除仅清反指针、导航模型为视图借用方）。可见中的实例登记与
     * 实例路径登记一律不动（就地回收即 UAF）。 */
    for (i = 0; i < XFF_PENDING_SLOTS && slot < 0; ++i) {
        if (s_xffPending[i].dlg && s_xffPending[i].fromTeardown &&
            !XWidget_isVisible((XWidget*)s_xffPending[i].dlg)) {
            xff_pendingReclaimSlot(&s_xffPending[i]);
            slot = i;
        }
    }
    /* 仍无槽（理论不达：8 槽 + 上述让位）：放弃登记。句柄随后随
     * 调用方 XFFLayouts 栈帧不可达——该路径无句柄级泄漏兜底，仅
     * 在 8 个对话框并存时可达，记为已知限界。 */
    if (slot < 0) return;
    s_xffPending[slot].dlg = dlg;
    s_xffPending[slot].layouts[0] = ls->root;
    s_xffPending[slot].layouts[1] = ls->navRow;
    s_xffPending[slot].layouts[2] = ls->bodyRow;
    s_xffPending[slot].layouts[3] = ls->filterRow;
    s_xffPending[slot].layouts[4] = ls->nameRow;
    s_xffPending[slot].layouts[5] = ls->bar;
    s_xffPending[slot].navModel = ls->navModel;
    s_xffPending[slot].fromTeardown = fromTeardown;
}

#endif /* XFILE_ON && XDIR_ON */

/* ==================== 类与实例生命周期 ==================== */

/** @brief 显示事件（[P3-37]）：首次 SHOW 装配控件树后转发基类。
 *  @details 装配体受 XFILE/XDIR 门控（xff_showEnsureBuilt），门关闭时
 *  仅转发基类——Qt 非原生 QFileDialog 的 createWidgets 同样依赖文件
 *  系统模型（无模型则无控件树）。槽无条件注册进虚表（class_init）。 */
static void VXFileDialog_showEvent(XWidget* self, XEvent* event)
{
    if (self && event && XEvent_type(event) == XEVENT_TYPE_SHOW) {
#if XFILE_ON && XDIR_ON
        xff_showEnsureBuilt((XFileDialog*)self);
#endif
    }
    XClass_Parent(XDialog, EXWidget_ShowEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 对话框级键收口：侧栏导航列表内的 Return/Enter 在此消费。
 *  @details [B23 base-keys 连带，用户已授权对齐 Qt] 视图基类 Return/Enter
 *           已改 Qt 非 macOS 口径「发 activated + event->ignore()」
 *           （qabstractitemview.cpp:2544-2554，原「accept 消费」口径废止）
 *           ⇒ 键沿父链上抛（XWidget.c:3422-3437 父链传播）。裸 XListView
 *           承载的侧栏（XFF_NAME_NAV，无专属 keyPress 覆写）里的回车
 *           会落进 XDialog 的默认按钮分支（XDialog.c Return→default
 *           button）⇒ 「侧栏跳转 + 默认按钮点击」双动作。
 *           Qt 的文件对话框两视图 keyPressEvent 一律 `e->accept()` 收口
 *           （QFileDialogListView/QFileDialogTreeView，qfiledialog.cpp
 *           :4106-4118/:4137-4149——防键到对话框默认按钮）。文件列表
 *           XTreeWidget 已在自身 keyPress 内 accept（XTreeWidget B22
 *           收口），侧栏在此补齐同一口径：焦点在侧栏列表（含其子控件）
 *           内时接受 Return/Enter，其余键交 XDialog 缺省分支（Esc
 *           reject / Tab 遍历 / 默认按钮点击）。 */
static void VXFileDialog_keyPressEvent(XWidget* self, XEvent* event)
{
    XFileDialog* dlg = (XFileDialog*)self;
    if (dlg && event && XEvent_type(event) == XEVENT_TYPE_KEY_PRESS &&
        (XKeyEvent_key((XKeyEvent*)event) == XKey_Return ||
         XKeyEvent_key((XKeyEvent*)event) == XKey_Enter)) {
        XWidget* nav = xff_childByName(&dlg->m_base, XFF_NAME_NAV);
        XWidget* focus = XWidget_focusWidget(self);
        while (focus) {
            if (focus == nav) {
                XEvent_accept(event);
                return;
            }
            if (focus == (XWidget*)dlg) break;
            focus = XWidget_parentWidget(focus);
        }
    }
    XClass_Parent(XDialog, EXWidget_KeyPressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 释放对话框自有拥有字段，再委托父类。 */
static void VXFileDialog_deinit(XFileDialog* self)
{
    int i;
    if (!self) return;
    xfiledialog_freeString(&self->m_directory);
    xfiledialog_freeString(&self->m_selectedNameFilter);
    xfiledialog_freeString(&self->m_defaultSuffix);
    for (i = 0; i < 5; ++i)
        xfiledialog_freeString(&self->m_labelTexts[i]);
    if (self->m_nameFilters) {
        XClassDelete((XClass*)self->m_nameFilters);
        self->m_nameFilters = NULL;
    }
    if (self->m_selectedFiles) {
        XClassDelete((XClass*)self->m_selectedFiles);
        self->m_selectedFiles = NULL;
    }
    xfiledialog_freeString(&self->m_selectedMimeTypeFilter);
    if (self->m_mimeTypeFilters) {
        XClassDelete((XClass*)self->m_mimeTypeFilters);
        self->m_mimeTypeFilters = NULL;
    }
    if (self->m_history) {
        XClassDelete((XClass*)self->m_history);
        self->m_history = NULL;
    }
    if (self->m_sidebarUrls) {
        XClassDelete((XClass*)self->m_sidebarUrls);
        self->m_sidebarUrls = NULL;
    }
    if (self->m_supportedSchemes) {
        XClassDelete((XClass*)self->m_supportedSchemes);
        self->m_supportedSchemes = NULL;
    }
#if XFILE_ON && XDIR_ON
    /* 树实例虚表接管属主核对卸载：本对话框持有排序钩子（xff_sortView
       == 本对话框的树）时先还原再析构——须在树实例析构前（此刻子控件
       仍存活，见上方块注）；他人接管（xff_sortView 指向别的对话框）
       时不越权回收。若缺此步，实例路径对话框析构后，后续静态路径
       teardown 的 xff_sortViewUninstall 将触碰悬垂指针。 */
    {
        XTreeWidget* view = (XTreeWidget*)xff_childByName(&self->m_base,
                                                          XFF_NAME_VIEW);
        if (view && view == xff_sortView)
            xff_sortViewUninstall();
    }
    /* 排空后回收：静态便捷路径收尾与实例路径 showEvent 装配登记的
     * 布局句柄与导航模型随本对话框析构帧兑现（取消崩溃根修；登记/
     * 删除序与 owner 校验见 s_xffPending 块注）。owner 非本对话框
     * （无登记/他人登记）时空转。 */
    xff_pendingReclaim(self);
    /* [泄漏门 2026-11-12] 后退栈条目随「最后一份对话框」消亡清空。
     * 实例路径的导航换目录（xff_navClicked → xff_cdEx pushHist）会把
     * 上一目录压入文件级静态后退栈 xff_backStack——该容器按设计进程期
     * 常驻（不随对话框析构），但静态路径每次 build/teardown 都有
     * xff_browsingStateReset 清条目，实例路径为不误清护栏（xff_execActive）
     * 与并存对话框会话而从不清理 ⇒ 条目跨对话框残留并随导航逐条增长。
     * 此处只在「无并存实例登记（本对话框的槽已在上面兑现）且静态模态
     * 不在册」时清**条目**（容器保留，语义同 xff_browsingStateReset 的
     * clear；不触碰护栏/搜索/排序等其余会话标量——静态路径生命周期
     * 不变）。时序：无在册对话框时清零条目对任何存活者零影响。 */
    xff_backStackReleaseIfIdle();
#endif
    {
        /* [B3 filedlg] 析构帧的两笔资源，次序各有硬约束：
         * ① List 视图模型**晚于子树**释放（视图按借用持有模型，子树析构
         *    帧不触碰该指针）——先摘出、交基类帧销毁子树、最后删模型；
         * ② 两枚条目装饰图**必须活到子树之后**：装饰经
         *    XAbstractItemView_setItemDecoration 以**借用指针**存进视图
         *    role 表，视图析构时不释放它 ⇒ 图在子树析构后再删。
         * [iconProvider] provider 生成的逐行装饰图同一约束（m_entryIcons
         * 向量里的每个 XImage 也被视图借用）⇒ 与两枚固定图同批、在子树
         * 析构后释放。
         * 字段先摘出并清零，防重入二次释放。 */
        XAbstractItemModel* listModel =
            (XAbstractItemModel*)self->m_listModel;
        XImage* dirIcon = (XImage*)self->m_listIconDir;
        XImage* fileIcon = (XImage*)self->m_listIconFile;
        XVector* entryIcons = (XVector*)self->m_entryIcons;
        self->m_listModel = NULL;
        self->m_listIconDir = NULL;
        self->m_listIconFile = NULL;
        self->m_entryIcons = NULL;
        XClass_Deinit_Parent(XDialog, (XDialog*)self);
        if (listModel) XClassDelete((XClass*)listModel);
        if (dirIcon) XClassDelete((XClass*)dirIcon);
        if (fileIcon) XClassDelete((XClass*)fileIcon);
        if (entryIcons) {
            int64_t i, n = (int64_t)XContainer_size_base(
                (const XContainer*)entryIcons);
            for (i = 0; i < n; ++i) {
                XImage** slot = (XImage**)XVector_at_base(entryIcons, i);
                if (slot && *slot) XClassDelete((XClass*)*slot);
            }
            XClassDelete((XClass*)entryIcons);
        }
    }
}

XVtable* XFileDialog_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XFileDialog)
    XVTABLE_INHERIT_XCLASS(XDialog);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ShowEvent, VXFileDialog_showEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXFileDialog_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXFileDialog_deinit);
    return XVTABLE_DEFAULT;
}

void XFileDialog_init(XFileDialog* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XDialog_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XFileDialog);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    /* 对标 Qt 6.8.3 QFileDialogPrivate::init（qfiledialog.cpp:2921
     * `q->setFileMode(QFileDialog::AnyFile)`）与 fileMode 属性文档
     * （qfiledialog.cpp:1678 "By default, this property is set to
     * AnyFile"）：默认 AnyFile。 */
    self->m_fileMode = XFileDialog_AnyFile;
    self->m_acceptMode = XFileDialog_AcceptOpen;
    self->m_viewMode = XFileDialogViewMode_Detail;
    self->m_options = 0;
    /* Qt QFileDialogArgs 构造即把空 URL 落为 lastVisited 或
     * QDir::currentPath（qfiledialog.cpp:2628-2642）⇒ 构造后 directory()/
     * history() 至少是 cwd，不是空。本仓无 lastVisited 持久化 ⇒ 取 cwd
     * （2026-11-27 T 批复核；旧实现到首显 xff_buildInto 才补）。 */
    {
        XDir* cwd = XDir_create_1();
        self->m_directory = cwd ? XDir_absolutePath(cwd) : NULL;
        if (cwd) XClassDelete((XClass*)cwd);
    }
    /* 缺省名称过滤器 = "All Files (*)"（qplatformdialoghelper.cpp:
     * 587-591 nameFilters() 在 useDefaultNameFilters 时返回该串；
     * qfiledialog.cpp:653 retranslateStrings 调 setNameFilter(缺省)）。
     * 本机 Qt 6.8 探针 F0：构造后 nameFilters()==["All Files (*)"]、
     * selectedNameFilter()=="All Files (*)"。setNameFilters 显式调用后
     * 整体替换（空列表即清空，探针 F1/F4）。 */
    self->m_nameFilters = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (self->m_nameFilters)
        XStringList_push_back_utf8(self->m_nameFilters,
                                   XFF_DEFAULT_NAME_FILTER);
    self->m_selectedNameFilter =
        XString_create_utf8(XFF_DEFAULT_NAME_FILTER);
    self->m_selectedFiles = NULL;
    self->m_defaultSuffix = NULL;
    /* 目录枚举过滤位集缺省 = Qt 值 AllEntries|NoDotAndDotDot|AllDirs
     * （P3-43：qfiledialog.cpp:166 缺省 filter 口径；真实接进
     * xff_listDir 枚举，见其头注）。 */
    self->m_dirFilters = (int)(XDir_AllEntries | XDir_AllDirs |
                               XDir_NoDotAndDotDot);
    {
        int i;
        for (i = 0; i < 5; ++i) self->m_labelTexts[i] = NULL;
    }
    /* [B3 filedlg] 双视图外部资源显式清零（XMemset 已清零，此处按
     * 「结构体新增字段 init 显式清零」纪律点名，MSVC /RTC1 下不留
     * 依赖 memset 的隐性假设）：List 模型与两枚装饰图由装配体创建、
     * 析构帧回收，未装配时恒 NULL。 */
    self->m_listModel = NULL;
    self->m_listIconDir = NULL;
    self->m_listIconFile = NULL;
    /* [iconProvider/proxyModel] 追加字段同纪律显式清零：provider 装饰图
     * 缓存与代理登记未使用时不持有任何资源。 */
    self->m_iconProvider = NULL;
    self->m_entryIcons = NULL;
    self->m_proxyModel = NULL;
}

XFileDialog* XFileDialog_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags)
{
    XFileDialog* self = (XFileDialog*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XFileDialog_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

void XFileDialog_init_2(XFileDialog* self, XWidget* parent, XWidgetFlags flags,
                        const char* caption, const char* directory,
                        const char* filter)
{
    if (!self) return;
    /* 对标 Qt 6.8 QFileDialog(parent, caption, directory, filter)
     * （qfiledialog.cpp:345-356）：构造即应用三项。次序照
     * QFileDialogPrivate::init（qfiledialog.cpp:2911-2924）：
     * 标题(:2911-2915) → 过滤器(:2922-2923) → 目录(:2924)。
     * 空串口径也照 Qt：
     *  - caption 空 ⇒ `if (!args.caption.isEmpty())` 跳过，保留缺省标题；
     *  - filter 空 ⇒ `if (!args.filter.isEmpty())` 跳过，保留缺省
     *    "All Files (*)"（本 init 已装该缺省）；
     *  - directory 空 ⇒ QUrl::fromLocalFile("") 为无效 URL，
     *    setDirectoryUrl 在 `if (!directory.isValid()) return;`
     *    （qfiledialog.cpp:991-994）早退 ⇒ 保持本库缺省当前目录口径。 */
    XFileDialog_init(self, parent, flags);
    if (caption && caption[0])
        XWidget_setWindowTitle_2((XWidget*)self, caption);
    if (filter && filter[0]) {
        XString* f = XString_create_utf8(filter);
        if (f) {
            XFileDialog_setNameFilter(self, f);
            XClassDelete((XClass*)f);
        }
    }
    if (directory && directory[0]) {
        XString* d = XString_create_utf8(directory);
        if (d) {
            XFileDialog_setDirectory(self, d);
            XClassDelete((XClass*)d);
        }
    }
}

XFileDialog* XFileDialog_create_ex_2(XMemoryType memory, XWidget* parent,
                                     XWidgetFlags flags, const char* caption,
                                     const char* directory,
                                     const char* filter)
{
    XFileDialog* self = (XFileDialog*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XFileDialog_init_2(self, parent, flags, caption, directory, filter);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 实例属性 ==================== */

void XFileDialog_setFileMode(XFileDialog* self, XFileDialogFileMode mode)
{
    if (!self || self->m_fileMode == mode) return;
    self->m_fileMode = mode;
#if XFILE_ON && XDIR_ON
    /* P0-31：视图已装配时选择模式随动（对标 Qt setFileMode 的选择模式
     * 分支，qfiledialog.cpp:1694-1702；Qt 原文对 listView/treeView 双
     * 视图同设——本库收拢为单一 XTreeWidget 文件列表视图）。未装配
     * （实例路径 create→setFileMode→首显）时由装配体 xff_buildInto
     * 收尾统一应用（xff_applySelectionMode），不落「设了不兑现」。 */
    if (self->m_ffBuilt) {
        xff_applySelectionMode(self);
        /* [实例路径属性兑现] 模式相关文案/只读态随动（Qt setFileMode →
         * 选择模式(:1696-1702) + 标签/按钮文案(:1711-1712)，
         * qfiledialog.cpp:1686-1714）。 */
        xff_applyModeUi(self);
    }
#endif
}

XFileDialogFileMode XFileDialog_fileMode(const XFileDialog* self)
{ return self ? self->m_fileMode : XFileDialog_AnyFile; }

void XFileDialog_setAcceptMode(XFileDialog* self, XFileDialogAcceptMode mode)
{ if (self) self->m_acceptMode = mode; }

XFileDialogAcceptMode XFileDialog_acceptMode(const XFileDialog* self)
{ return self ? self->m_acceptMode : XFileDialog_AcceptOpen; }

void XFileDialog_setViewMode(XFileDialog* self, XFileDialogViewMode mode)
{
    if (!self) return;
    if (mode != XFileDialogViewMode_List &&
        mode != XFileDialogViewMode_Detail)
        return;
    /* 对标 Qt 6.8 QFileDialog::setViewMode（qfiledialog.cpp:1651-1661）：
     * 先记选项（`d->options->setViewMode(...)`），widgets 路径随即
     * showListView()/showDetailsView() 切页。未装配（实例路径
     * create→setViewMode→首显）只记值，由 xff_buildInto 收尾按当前页
     * 兑现——与 Qt options 先记、createWidgets 后应用的时序一致。
     * 切页不重列目录、不丢选择（xff_applyViewMode 内按条目路径同步
     * 两视图的选中集合/当前行）。 */
    self->m_viewMode = (uint8_t)mode;
#if XFILE_ON && XDIR_ON
    if (self->m_ffBuilt)
        xff_applyViewMode(self);
#endif
}

XFileDialogViewMode XFileDialog_viewMode(const XFileDialog* self)
{
    if (!self) return XFileDialogViewMode_Detail;
#if XFILE_ON && XDIR_ON
    /* 对标 Qt 6.8 QFileDialog::viewMode（qfiledialog.cpp:1663-1669）：
     * widgets 路径由当前页派生（Qt 判 `stackedWidget->currentWidget() ==
     * listView->parent()`；本库两视图直接是容器页 ⇒ 页序 0=List、
     * 1=Detail，同 qfiledialog.ui page/page_2）。未装配回读选项值。 */
    {
        const XStackedWidget* stack = xff_stackOf(self);
        if (stack && XStackedWidget_count(stack) == 2) {
            return (XStackedWidget_currentIndex(stack) == 0)
                       ? XFileDialogViewMode_List
                       : XFileDialogViewMode_Detail;
        }
    }
#endif
    return (XFileDialogViewMode)self->m_viewMode;
}

void XFileDialog_setNameFilter(XFileDialog* self, const XString* filter)
{
    const char* utf8;
    if (!self) return;
    xfiledialog_freeString(&self->m_selectedNameFilter);
    if (self->m_nameFilters) {
        XStringList_clear_base((XContainer*)self->m_nameFilters);
    } else {
        self->m_nameFilters =
            XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    }
    /* 对标 Qt 6.8 qfiledialog.cpp setNameFilter = setNameFilters(
     * qt_make_filter_list(filter))：入串按 ";;" 拆分为多条过滤器，
     * 串内无 ";;" 而含 '\n' 时按 '\n' 拆分（qt_make_filter_list 同款
     * 回退），空段跳过；首条成为当前选中（Qt useNameFilter(0) 语义）。
     * 此前整串原样登记为单条，"A;;B" 在过滤器下拉原样显示一条
     * （复扫-5 #31附3），文件通配解析也误混两段的括号模式。 */
    utf8 = filter ? XString_toUtf8(filter) : NULL;
    if (utf8 && utf8[0] && self->m_nameFilters) {
        const char* sep = XStrstr(utf8, ";;") ? ";;" : "\n";
        size_t sepLen = (sep[1] == '\0') ? 1u : 2u;
        const char* p = utf8;
        for (;;) {
            const char* hit = XStrstr(p, sep);
            size_t len = hit ? (size_t)(hit - p) : XStrlen(p);
            if (len > 0) {
                char* part =
                    (char*)XMemory_malloc(len + 1u,
                                          XCLASS_DEFAULT_MEMORY_TYPE);
                if (part) {
                    XString* item;
                    XString* simplified;
                    XMemcpy(part, p, len);
                    part[len] = '\0';
                    item = XString_create_utf8(part);
                    XFree_System(part);
                    /* Qt setNameFilter 经 setNameFilters 漏斗逐条
                     * `simplified()`（qfiledialog.cpp:1369-1372 →
                     * :1418-1422），拆分出的每段同口径规范化。 */
                    if (item) {
                        simplified = XString_simplified(item);
                        XClassDelete((XClass*)item);
                        item = simplified;
                    }
                    if (item) {
                        XStringList_push_back_move_base(self->m_nameFilters,
                                                        item);
                        XClassDelete((XClass*)item);
                    }
                }
            }
            if (!hit) break;
            p = hit + sepLen;
        }
    }
    /* 首条过滤器即当前选中（Qt useNameFilter(0)；无有效段保持空）。 */
    if (self->m_nameFilters &&
        XStringList_size_base((const XContainer*)self->m_nameFilters) > 0) {
        const XString* first = (const XString*)(const void*)
            XStringList_at_base((const XVector*)self->m_nameFilters, 0);
        if (first)
            self->m_selectedNameFilter = xfiledialog_dupString(first);
    }
#if XFILE_ON && XDIR_ON
    /* 已装配：过滤器下拉重建 + 列表重列（Qt setNameFilter →
     * setNameFilters → fileTypeCombo 重建 + useNameFilter(0)，
     * qfiledialog.cpp:1415-1438（useNameFilter(0) 在 :1437））。
     * 未装配由 xff_buildInto 首装配兑现。 */
    if (self->m_ffBuilt)
        xff_refreshFilterUi(self, true);
#endif
}

void XFileDialog_setNameFilters(XFileDialog* self, const XStringList* filters)
{
    int64_t i, n;
    if (!self) return;
    if (self->m_nameFilters) {
        XStringList_clear_base((XContainer*)self->m_nameFilters);
    } else {
        self->m_nameFilters =
            XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    }
    if (!self->m_nameFilters) return;
    n = filters ? XStringList_size_base((const XContainer*)filters) : 0;
    for (i = 0; i < n; ++i) {
        XString* item = (XString*)XStringList_at_base(filters, i);
        /* 对标 Qt 6.8 qfiledialog.cpp:1418-1422：逐条 `filter.simplified()`
         * 后再存入选项列表（去首尾空白、内部连续空白折叠为单空格）——
         * nameFilters() 回读与 selectNameFilter 命中因此使用同一规范化
         * 串。NULL 条目按空串处理（Qt 侧 QStringList 不含 null 元素，
         * 本仓列表允许 NULL，保持既有空串语义）。 */
        XString* copy = item ? XString_simplified(item) : XString_create();
        if (copy) {
            XStringList_push_back_move_base(self->m_nameFilters, copy);
            XClassDelete((XClass*)copy);
            copy = NULL;
        }
    }
    /* 对标 QFileDialog::setNameFilters（qfiledialog.cpp:1415-1438）：
     * 逐条 `simplified()` 已在上方拷贝循环兑现（:1418-1422）；列表整体
     * 替换后无条件 `d->useNameFilter(0)`（:1437）——当前选中过滤器取
     * 首条；列表为空则选中清空（本机 Qt 6.8 实测：setNameFilters 后
     * selectedNameFilter()==首条，空列表后为 ""）。 */
    xfiledialog_freeString(&self->m_selectedNameFilter);
    if (XStringList_size_base((const XContainer*)self->m_nameFilters) > 0) {
        const XString* first = (const XString*)(const void*)
            XStringList_at_base((const XVector*)self->m_nameFilters, 0);
        if (first)
            self->m_selectedNameFilter = xfiledialog_dupString(first);
    }
#if XFILE_ON && XDIR_ON
    /* 已装配：过滤器下拉重建 + 列表重列（同 setNameFilter 的
     * useNameFilter(0) 效果，qfiledialog.cpp:1415-1438）。 */
    if (self->m_ffBuilt)
        xff_refreshFilterUi(self, true);
#endif
}

XStringList* XFileDialog_nameFilters(const XFileDialog* self)
{
    XStringList* out;
    int64_t i, n;
    if (!self) return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    /* 未设置过列表时返回空列表。 */
    if (!self->m_nameFilters) return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    out = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!out) return NULL;
    n = XStringList_size_base((const XContainer*)self->m_nameFilters);
    for (i = 0; i < n; ++i) {
        XString* item = (XString*)XStringList_at_base(self->m_nameFilters, i);
        if (!item) continue;
        {
            XString* copy = XString_create_copy(item);
            if (copy) {
                XStringList_push_back_move_base(out, copy);
                XClassDelete((XClass*)copy);
                copy = NULL;
            }
        }
    }
    return out;
}

void XFileDialog_selectNameFilter(XFileDialog* self, const XString* filter)
{
    int64_t i, n;
    if (!self) return;
    /* 对标 QFileDialog::selectNameFilter（qfiledialog.cpp:1455-1475）：
     * 只有过滤器**在列表内**（findText 命中）才切换当前选中；不在列表
     * 的字符串不改变状态（本机 Qt 6.8 实测：selectNameFilter("Nope
     * (*.zzz)") 后 selectedNameFilter 仍为首条）。 */
    if (!filter || !self->m_nameFilters) return;
    n = XStringList_size_base((const XContainer*)self->m_nameFilters);
    for (i = 0; i < n; ++i) {
        const XString* f = (const XString*)(const void*)
            XStringList_at_base((const XVector*)self->m_nameFilters, i);
        if (f && XString_compare(f, filter) == 0) {
            xfiledialog_freeString(&self->m_selectedNameFilter);
            self->m_selectedNameFilter = xfiledialog_dupString(filter);
#if XFILE_ON && XDIR_ON
            /* 已装配：下拉选中跟随 + 列表重列（Qt selectNameFilter →
             * combo 选中(:1472) + useNameFilter(:1473)，
             * qfiledialog.cpp:1455-1475）。 */
            if (self->m_ffBuilt)
                xff_refreshFilterUi(self, false);
#endif
            return;
        }
    }
}

XString* XFileDialog_selectedNameFilter(const XFileDialog* self)
{
    return self ? xfiledialog_dupString(self->m_selectedNameFilter)
                : XString_create();
}

void XFileDialog_setDirectory(XFileDialog* self, const XString* directory)
{
    if (!self) return;
    xfiledialog_freeString(&self->m_directory);
    self->m_directory = xfiledialog_dupString(directory);
#if XFILE_ON && XDIR_ON
    /* 控件树已装配：视图随动重列（Qt setDirectory 即改模型根、视图跟随）。
     * cdEx 换目录路径本就会再刷一次（幂等，仅多一次枚举）；此处保证
     * 用户显式 setDirectory 不落成「改了不兑现」。 */
    if (self->m_ffBuilt) {
        XTreeWidget* view = xff_viewOf(self);
        if (view) {
            /* 地址下拉同步当前目录（Qt lookInCombo 与视图根联动，
             * qfiledialog.cpp:923-958）。 */
            xff_syncDirCombo(self);
            xff_refresh(self);
        }
    }
#endif
}

XString* XFileDialog_directory(const XFileDialog* self)
{
    return self ? xfiledialog_dupString(self->m_directory) : XString_create();
}

void XFileDialog_selectFile(XFileDialog* self, const XString* filename)
{
    const char* nameUtf8;
    bool absolute;
    XString* chosen = NULL;
    if (!self || !filename) return;
    nameUtf8 = XString_toUtf8(filename);
    if (!nameUtf8 || !nameUtf8[0]) return; /* Qt：空串忽略（qfiledialog.cpp:1067-1068）。 */
#if XFILE_ON && XDIR_ON
    absolute = XDir_isAbsolutePath(filename);
#else
    absolute = nameUtf8[0] == '/';
#endif
    if (absolute) {
        /* 绝对名：目录切到其父目录（qfiledialog.cpp:1086-1092
         * `if (d->model->rootPath() != filenamePath) setDirectory`）。 */
        XString* parent = xff_absoluteParentDir(filename);
        if (parent) {
            const char* p = XString_toUtf8(parent);
            if (p && p[0])
                XFileDialog_setDirectory(self, parent);
            XClassDelete((XClass*)parent);
        }
        chosen = XString_create_copy(filename);
    } else {
        XString* dir = xff_effectiveDirectory(self);
        if (dir) {
            chosen = xff_joinPath(dir, nameUtf8);
            XClassDelete((XClass*)dir);
        }
    }
    if (!chosen) return;
    /* Qt 用行编辑承载单选文件名：每次 selectFile 替换选择而不是累积
     * （qfiledialog.cpp:1095 `selectionModel()->clear()` + :1097 setText；
     * 探针 F7：两次 selectFile 后 selectedFiles()==1 条）。 */
    if (!self->m_selectedFiles)
        self->m_selectedFiles =
            XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self->m_selectedFiles) {
        XClassDelete((XClass*)chosen);
        return;
    }
    XStringList_clear_base((XContainer*)self->m_selectedFiles);
    XStringList_push_back_move_base(self->m_selectedFiles, chosen);
    XClassDelete((XClass*)chosen);
#if XFILE_ON && XDIR_ON
    /* Qt 口径：selectFile 同时回填文件名编辑（qfiledialog.cpp:1094-1097：
     * `if (!isVisible() || !d->lineEdit()->hasFocus())
     *      d->lineEdit()->setText(...)`；视图目录切换在 :1086-1092）
     * ——实例路径下 selectedFile() 与
     * 底部文件名框同源，双击/单击回填与程序化选中不脱节。 */
    if (self->m_ffBuilt) {
        XLineEdit* edit = (XLineEdit*)xff_childByName(&self->m_base,
                                                      XFF_NAME_NAMEEDIT);
        const XString* first = (const XString*)(const void*)
            XStringList_at_base((const XVector*)self->m_selectedFiles, 0);
        if (edit && first &&
            (!XWidget_isVisible((XWidget*)self) ||
             !XWidget_hasFocus((XWidget*)edit)))
            XLineEdit_setText(edit, XString_toUtf8(first));
    }
#endif
}

XStringList* XFileDialog_selectedFiles(const XFileDialog* self)
{
    XStringList* out;
    int64_t i, n;
    if (!self) return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    out = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!out) return NULL;
    if (self->m_selectedFiles) {
        n = XStringList_size_base((const XContainer*)self->m_selectedFiles);
        for (i = 0; i < n; ++i) {
            XString* item =
                (XString*)XStringList_at_base(self->m_selectedFiles, i);
            if (!item) continue;
            {
                XString* copy = XString_create_copy(item);
                if (copy) {
                    XStringList_push_back_move_base(out, copy);
                    XClassDelete((XClass*)copy);
                    copy = NULL;
                }
            }
        }
    }
    /* 无选择且 mode 不是 ExistingFile/ExistingFiles 时回落当前目录
     * （qfiledialog.cpp:1291-1306；探针 F0/F5：AnyFile+directory("/tmp")
     * → ["/tmp"]，ExistingFile → 空列表）。 */
    if (XStringList_size_base((const XContainer*)out) == 0 &&
        self->m_fileMode != XFileDialog_ExistingFile &&
        self->m_fileMode != XFileDialog_ExistingFiles) {
        XString* dir = xff_effectiveDirectory(self);
        if (dir) {
            const char* d = XString_toUtf8(dir);
            if (d && d[0])
                XStringList_push_back_utf8(out, d);
            XClassDelete((XClass*)dir);
        }
    }
    return out;
}

XString* XFileDialog_selectedFile(const XFileDialog* self)
{
    /* 本库便捷 getter = selectedFiles() 首项（Qt 只有 selectedFiles；
     * 头文件注释同口径）。回落当前目录语义与 selectedFiles 一致。 */
    XStringList* files = XFileDialog_selectedFiles(self);
    XString* out;
    const XString* first;
    if (!files) return XString_create();
    first = (const XString*)(const void*)XStringList_at_base(
        (const XVector*)files, 0);
    out = xfiledialog_dupString(first);
    XClassDelete((XClass*)files);
    return out;
}

void XFileDialog_setDefaultSuffix(XFileDialog* self, const XString* suffix)
{
    if (!self) return;
    xfiledialog_freeString(&self->m_defaultSuffix);
    self->m_defaultSuffix = xfiledialog_dupString(suffix);
}

XString* XFileDialog_defaultSuffix(const XFileDialog* self)
{
    return self ? xfiledialog_dupString(self->m_defaultSuffix)
                : XString_create();
}

void XFileDialog_setOption(XFileDialog* self, XFileDialogOption option, bool on)
{
    XFileDialogOptions next;
    if (!self) return;
    /* [Options 消费 2026-11-26] 与 Qt setOption 同构（qfiledialog.cpp:
     * 731-737）：单选项写入经 setOptions 统一走「变更位 → 已装配控件树
     * 即时兑现」漏斗，避免 setOption 绕过 ReadOnly 等消费点。 */
    next = self->m_options;
    if (on) next |= (XFileDialogOptions)option;
    else next &= (XFileDialogOptions)~option;
    XFileDialog_setOptions(self, next);
}

bool XFileDialog_testOption(const XFileDialog* self, XFileDialogOption option)
{
    return self ? (self->m_options & (XFileDialogOptions)option) != 0 : false;
}

void XFileDialog_setOptions(XFileDialog* self, XFileDialogOptions options)
{
    if (!self) return;
    self->m_options = options;
#if XFILE_ON && XDIR_ON
    /* [Options 消费 2026-11-26] 对标 Qt QFileDialog::setOptions 的
     * `if (d->usingWidgets())` 分支（qfiledialog.cpp:768-805）：选项在
     * 控件树已装配时立即兑现。本仓可落地面见 xff_applyOptionsUi
     * （ReadOnly 只禁 model/newFolder/rename/delete，**不**设文件名框
     * 只读；HideNameFilterDetails 重刷过滤器下拉）。未装配时纯状态写入，
     * 由 xff_buildInto 首装配兑现（Directory 模式的文件夹回显只读）。
     * [ReadOnly 终审修正] 此前 ReadOnly 被错误映射为「文件名输入只读」，
     * 与 Qt qfiledialog.cpp:786-792 相反——见 xff_applyOptionsUi 注记。 */
    if (self->m_ffBuilt)
        xff_applyOptionsUi(self);
#endif
}

XFileDialogOptions XFileDialog_options(const XFileDialog* self)
{ return self ? self->m_options : 0; }

void XFileDialog_setLabelText(XFileDialog* self, XFileDialogDialogLabel label,
                              const XString* text)
{
    if (!self || label < XFileDialogDialogLabel_LookIn ||
        label > XFileDialogDialogLabel_Reject)
        return;
    xfiledialog_freeString(&self->m_labelTexts[(int)label]);
    self->m_labelTexts[(int)label] = xfiledialog_dupString(text);
#if XFILE_ON && XDIR_ON
    /* 已装配：即时落到对应控件（Qt setLabelText(:2001-2006) →
     * setLabelTextControl(:1967-1995)）。未装配由 xff_buildInto
     * 首装配兑现。 */
    if (self->m_ffBuilt)
        xff_applyLabelTextUi(self, label);
#endif
}

XString* XFileDialog_labelText(const XFileDialog* self,
                               XFileDialogDialogLabel label)
{
    if (!self || label < XFileDialogDialogLabel_LookIn ||
        label > XFileDialogDialogLabel_Reject)
        return XString_create();
    return xfiledialog_dupString(self->m_labelTexts[(int)label]);
}

/* ==================== 文件图标提供者（对标 QAbstractFileIconProvider） ====================
 * Qt 6.8.3 qtbase/src/gui/image/qabstractfileiconprovider.h:16-40 与
 * qabstractfileiconprovider.cpp：
 *   - 四个虚函数：icon(IconType) / icon(const QFileInfo&) /
 *     setOptions(Options) / options()；options 缺省 0（cpp:198-215 文档
 *     "By default, all options are disabled"）。
 *   - 缺省 icon(IconType) 取平台主题标准图标（cpp:36-108），缺省
 *     icon(QFileInfo) 同源（cpp:115-126：root→Drive / dir→Folder /
 *     其余按 MIME 主题名）。
 *   - QFileDialog::setIconProvider 交给 QFileSystemModel
 *     （qfiledialog.cpp:1946-1956），条目 DecorationRole 即 provider 产物。
 * 本库映射：
 *   - 无平台主题单例 ⇒ 缺省取图标虚槽**留空**（out 由调用方 XIcon_init），
 *     消费端（xff_providerEntryIcon）在空图标时回落 XStyle 标准位图 ⇒
 *     缺省 provider 净效果与 Qt 一致；
 *   - 虚槽出参 XIcon*（本库所有权风格，避免跨 ABI 返回值）。
 * 同文件内 XFileDialog 的条目装饰是唯一消费点（xff_fillListView），
 * 见那里的 provider 优先/回落注释。 */

/** @brief 缺省 icon(IconType)：无平台主题 ⇒ 留空（消费端回落 XStyle）。 */
static void VXAbstractFileIconProvider_defaultIcon(
    XAbstractFileIconProvider* self, int iconType, XIcon* out)
{
    (void)self;
    (void)iconType;
    (void)out;
}

/** @brief 缺省 icon(const XFileInfo&)：按 Qt 缺省分类转 icon(IconType)
 *  （root→Drive / dir→Folder / 其余→File，qabstractfileiconprovider.cpp:
 *  118-127 的同一分类）。 */
static void VXAbstractFileIconProvider_defaultIconInfo(
    XAbstractFileIconProvider* self, const XFileInfo* info, XIcon* out)
{
    int type = XAbstractFileIconProvider_File;
#if XFILE_ON && XFILEINFO_ON
    if (info) {
        if (XFileInfo_isRoot(info))
            type = XAbstractFileIconProvider_Drive;
        else if (XFileInfo_isDir(info))
            type = XAbstractFileIconProvider_Folder;
    }
#else
    /* 文件信息系统裁剪（XFILEINFO_ON=0）：XFileInfo 只剩前向声明 ⇒ 不能
     * 取字段，按普通文件分类（与 Qt "其余→File" 兜底同向）。 */
    (void)info;
#endif
    XAbstractFileIconProvider_icon_base(self, type, out);
}

/** @brief 缺省 setOptions：写入 m_options（对标 QAbstractFileIconProvider::
 *  setOptions 的 `d->options = options`，cpp:198-203）。 */
static void VXAbstractFileIconProvider_defaultSetOptions(
    XAbstractFileIconProvider* self, XAbstractFileIconProviderOptions options)
{
    if (self) self->m_options = (uint32_t)options;
}

/** @brief 缺省 options：回读 m_options（对标 cpp:210-215）。 */
static XAbstractFileIconProviderOptions VXAbstractFileIconProvider_defaultOptions(
    XAbstractFileIconProvider* self)
{
    return self ? (XAbstractFileIconProviderOptions)self->m_options : 0;
}

XVtable* XAbstractFileIconProvider_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAbstractFileIconProvider)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractFileIconProvider_Icon,
                             VXAbstractFileIconProvider_defaultIcon);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractFileIconProvider_IconInfo,
                             VXAbstractFileIconProvider_defaultIconInfo);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractFileIconProvider_SetOptions,
                             VXAbstractFileIconProvider_defaultSetOptions);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractFileIconProvider_Options,
                             VXAbstractFileIconProvider_defaultOptions);
    return XVTABLE_DEFAULT;
}

void XAbstractFileIconProvider_init(XAbstractFileIconProvider* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XAbstractFileIconProvider);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    /* 对标 Qt options 缺省 0（qabstractfileiconprovider.cpp:210-215）。 */
    self->m_options = 0;
}

XAbstractFileIconProvider* XAbstractFileIconProvider_create_ex(
    XMemoryType memory)
{
    XAbstractFileIconProvider* self =
        (XAbstractFileIconProvider*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XAbstractFileIconProvider_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

void XAbstractFileIconProvider_icon_base(XAbstractFileIconProvider* self,
                                         int iconType, XIcon* out)
{
    if (!self || !out) return;
    XClassGetVirtualFunc(self, EXAbstractFileIconProvider_Icon,
                         XAbstractFileIconProvider_IconFunc)(
        self, iconType, out);
}

void XAbstractFileIconProvider_iconInfo_base(XAbstractFileIconProvider* self,
                                             const XFileInfo* info, XIcon* out)
{
    if (!self || !out) return;
    XClassGetVirtualFunc(self, EXAbstractFileIconProvider_IconInfo,
                         XAbstractFileIconProvider_IconInfoFunc)(self, info,
                                                                 out);
}

void XAbstractFileIconProvider_setOptions_base(
    XAbstractFileIconProvider* self, XAbstractFileIconProviderOptions options)
{
    if (!self) return;
    XClassGetVirtualFunc(self, EXAbstractFileIconProvider_SetOptions,
                         XAbstractFileIconProvider_SetOptionsFunc)(self,
                                                                   options);
}

XAbstractFileIconProviderOptions XAbstractFileIconProvider_options_base(
    XAbstractFileIconProvider* self)
{
    if (!self) return 0;
    return XClassGetVirtualFunc(self, EXAbstractFileIconProvider_Options,
                                XAbstractFileIconProvider_OptionsFunc)(self);
}

/* ==================== 静态便捷函数（真实弹窗） ====================
 * 对标 Qt QFileDialog::getOpenFileName/getSaveFileName/getExistingDirectory
 * 静态便捷函数：构造 XDialog + 后退/上级按钮 + 目录下拉 + 右端搜索框 +
 * 左侧导航窗格（桌面/文档/下载/图片/音乐/此电脑，单击跳转）+
 * XTreeWidget 文件列表树（名称/大小/类型 三列详情 + 表头；双击进目录、
 * 名称过滤、搜索前缀过滤）+ 文件名编辑 + 确定/取消，经 XDialog_exec
 * 阻塞式模态循环（应用模态、Escape→reject）；无交互式 GUI 会话
 * （未建 XGuiApplication，如无头/自动化测试宿主只有 XCoreApplication）
 * 保持桩约定：返回默认值、*selectedFilterIndex=0（判据见
 * xff_guiReady 注）。目录列举依赖 XFILE_ON && XDIR_ON（XDir
 * 模块）；目录不可枚举时回退用户家目录（xff_homeDir：HOME→USERPROFILE 链）。 */

/** @brief GUI 环境探测：只有**真正建了 XGuiApplication 的交互式会话**
 *  才执行真实模态循环。
 *  @details 旧口径只判 `XCoreApplication_instance()!=NULL`：对齐测试宿主
 *  （xq_align_run.c:302）与控制台入口（main.c:459）都创建了纯
 *  XCoreApplication，但**没有 XGuiApplication**（窗口注册表/主屏/平台
 *  输入接入都由后者承接，XGuiApplication.h:8-12）。此时静态便捷函数
 *  一旦进 XDialog_exec 的 WaitForMoreEvents 模态循环就没有任何输入源
 *  会调 done()，进程永久挂起（实测 qt-align 的
 *  XFileDialog.openFileUrlsForwardsToNames 挂在 poll()，
 *  15 分钟超时）。而 HSF 客户端 / XGuiDemo 等真 GUI 应用经
 *  XGuiApplication_create_ex 建单例 ⇒ 真实弹窗照常交互。
 *  用 XGuiApplication_instance() 判定正好把「无头自动化宿主」与
 *  「有交互能力的 GUI 应用」分开，兑现头注「无 GUI 环境保持桩约定」
 *  （返回空列表 / 默认值）的既有契约。XGuiApplication_instance 在
 *  仅有 XCoreApplication 时返回 NULL（XGuiApplication.c:452-458）。 */
static bool xff_guiReady(void)
{
    return XCoreApplication_instance() != NULL &&
           XGuiApplication_instance() != NULL;
}

/** @brief 以 UTF-8 设置对象 objectName（对标 QObject::setObjectName）。 */
static void xff_setName(XObject* obj, const char* name)
{
    XString tmp;
    if (!obj) return;
    XString_init(&tmp);
    XString_assign_utf8(&tmp, name);
    XObject_setObjectName(obj, &tmp);
    XClassDeinit((XClass*)&tmp);
}

/* 子控件 objectName 常量（对标 Qt 对话框私有子对象命名；槽内经
 * findChild 取回）。 */
#define XFF_NAME_DIRCOMBO "qt_file_dialog_dir_combo"
#define XFF_NAME_VIEW     "qt_file_dialog_view"
#define XFF_NAME_NAMEEDIT "qt_file_dialog_name_edit"
#define XFF_NAME_FILTERCOMBO "qt_file_dialog_filter_combo"
#define XFF_NAME_OK       "qt_file_dialog_ok"
#define XFF_NAME_CANCEL   "qt_file_dialog_cancel"
#define XFF_NAME_NAV      "qt_file_dialog_sidebar"
#define XFF_NAME_UPBTN    "qt_file_dialog_up_button"
#define XFF_NAME_BACKBTN  "qt_file_dialog_back_button"
#define XFF_NAME_SEARCH   "qt_file_dialog_search_box"
#define XFF_NAME_NAMELABEL "qt_file_dialog_name_label"
#define XFF_NAME_TYPELABEL "qt_file_dialog_type_label"
/* [B3 filedlg] 双视图容器与 List 视图（对标 Qt qFileDialogUi->stackedWidget
 * / listView 的子对象命名；两视图均在容器内 ⇒ 取回入口递归查找）。 */
#define XFF_NAME_VIEWSTACK "qt_file_dialog_view_stack"
#define XFF_NAME_LISTVIEW  "qt_file_dialog_list_view"

/* Win10 视觉保真口径（对照 Windows 10 文件对话框实测观感）：
 * - 标题栏行高 28：与 XDialog 标题栏带（XDLG_TB_HEIGHT，#F9F9F9 底 +
 *   右端 [×]）严格相等——布局顶边距按此让位，地址行不再叠上标题栏
 *   遮挡标题字（活体实证：顶边距 12 时「上级」钮顶边 y=o.y+12 压过
 *   标题字形带）。
 * - 面板/输入白底 #FFFFFF：Win10 对话框主体与地址栏/搜索框/文件名框
 *   均为白底（主题默认面板 #EFEFEF、行编辑 Base #FFFFE0 偏黄，均按
 *   控件级 palette 覆写，不外溢全局主题）。
 * - 底部两行左对齐口径：「文件名(N):」「文件类型(T):」标签等宽
 *   （96px ≥ 两串字形宽），编辑框/下拉左缘对齐成列（Win10 底部两行
 *   口径）。宽度依据：默认标签字体 XPainter_textWidth 实测
 *   「文件类型(T):」=88px（5 汉字 + "(T):" ASCII）、「文件名(N):」
 *   =74px——旧值 84px 时最长串尾部冒号被裁 4px（「文件名(N):」冒号
 *   完整，行为分裂；r1 猎捕 defect#12 放大目检估 ~92px，实测 88px）；
 *   取 96px 向 8px 栅格取整留余量，两行等宽且不再裁字。 */
#define XFF_TB_CONTENT_TOP   28 /**< 有标题时内容让位（=标题栏行高） */
#define XFF_LABEL_COL_WIDTH  96 /**< 底部标签列等宽（两行左对齐） */
#define XFF_WIN10_WHITE      0xFFFFFFFFu /**< Win10 白底 */

/** @brief 按 objectName 查找对话框子控件（对标 QObject::findChild 缺省
 *  递归语义，qobject.h findChild 的 `Qt::FindChildrenRecursively` 缺省）。
 *  @details [B3 filedlg] 改用递归：两件文件视图自本批起挂在双视图容器
 *  `XStackedWidget` 内（对标 Qt qFileDialogUi->stackedWidget 的 page/
 *  page_2 父子层级，qfiledialog.ui:180-236），不再是对话框的直接子控件；
 *  其余子控件（导航窗格/按钮/下拉/编辑框）仍为直接子控件，名字全局唯一
 *  ⇒ 递归查找不改变它们的命中结果（前序扫描，首个命中即返回）。 */
static XWidget* xff_childByName(XDialog* dlg, const char* name)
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

/** @brief 按控件级 palette 覆写单角色颜色（不外溢全局主题）。
 *  @details Win10 观感落地手段：面板 Window=白、输入类 Base=白。
 *  XWidget_palette 返回副本、XWidget_setPalette 只影响该控件（子控件
 *  各自回落应用主题），故仅覆写传入控件自身。 */
static void xff_setRoleColor(XWidget* w, XPaletteColorRole role,
                             uint32_t rgba)
{
    XPalette pal;
    if (!w) return;
    pal = XWidget_palette(w);
    XPalette_setColor(&pal, XPaletteColorGroup_Active, role,
                      XColor_create_rgba(rgba));
    XWidget_setPalette(w, &pal);
}

/* ---------- 表头段点击排序的实例级虚表接管（W10 接线） ----------
 * XTreeWidget 表头为控件内自绘带（非 XHeaderView 实例，无
 * sectionClicked 信号源）：其 mousePress 只认分隔线 ±3px 拖宽热区，
 * 段内点击静默吞没（XTreeWidget.c 表头带分支）。框架指针事件经
 * XWidget_sendEvent 直投控件事件槽（XWidget.c XWidget_sendEvent→
 * XWidget_event_base，绕过 notify/事件过滤器链），事件过滤器对
 * 鼠标不可达——故以「实例级虚表克隆 + 按压槽替换」承载：对象不
 * 拥有虚表、派发恒经实例 m_vtable（XClass.h 注记 +
 * XWIDGET_VT_DISPATCH 的 XClassGetVirtualFunc 路径），克隆该树实例
 * 虚表并把 EXWidget_MousePressEvent 槽换成对话框侧钩子，即只对此
 * 树实例生效；钩子内段点击走排序翻转，其余原样转调原始槽（行带
 * 按压/展开/勾选/分隔线拖宽手势零回退）。段几何与命中按库侧自绘
 * 表头同一算法在对话框侧镜像（xtw_drawHeader/xtw_columnSpan/
 * xtw_headerHandleAt 均库内 static，契约头不扩）。 */

#define XFF_TREE_HEADER_H   20 /**< 表头带高（=XTreeWidget XTW_HEADER_H）。 */

/* [2026-10-26 竖屏适配] 构建期屏向缓存（true=竖屏）：布局定宽常量的
 * 柔性化分支依据，xff_buildDialog 开头统一取样一次。 */
static bool g_ffPortrait = false;
#define XFF_TREE_HANDLE_HIT  3 /**< 分隔线拖宽热区半径（=XTW_HANDLE_HIT）。 */

#if XFILE_ON && XDIR_ON

/** @brief 已接管会话的对话框（钩子内 xff_headerClicked 的目标；
 *  静态便捷函数路径同一时刻至多一个模态对话框）。 */
static XFileDialog* xff_sortDialog = NULL;

/** @brief 已接管按压槽的树实例（借用；随对话框析构）。 */
static XTreeWidget* xff_sortView = NULL;

/** @brief 实例克隆虚表（本侧拥有；XVTABLEAt 写槽用）。 */
static XVtable* xff_sortViewVtable = NULL;

/** @brief 树实例原始按压槽（VXTreeWidget_mousePressEvent；钩子转调）。 */
static void (*xff_treePressOrig)(XWidget*, XEvent*) = NULL;

/** @brief 按压槽钩子：表头带内、非分隔线热区的左键按压 → 段点击
 *  排序（吞事件，对标 Qt 表头点击不移焦——树按压路径的 setFocus
 *  不再执行）；其余按压原样转调原始槽（零回退）。 */
static void xff_treePressHook(XWidget* self, XEvent* event)
{
    if (event && XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        XMouseEvent* me = (XMouseEvent*)event;
        XTreeWidget* view = (XTreeWidget*)self;
        if (XMouseEvent_button(me) == XMouseButton_LeftButton &&
            !XTreeView_isHeaderHidden(&view->m_base)) {
            XPoint pos = XMouseEvent_position(me);
            if (pos.y >= 0 && pos.y < XFF_TREE_HEADER_H) {
                int section = xff_treeSectionAt(view, pos.x);
                if (section >= 0) {
                    xff_headerClicked(xff_sortDialog, section);
                    XEvent_accept(event);
                    return;
                }
            }
        }
    }
    if (xff_treePressOrig) xff_treePressOrig(self, event);
}

/** @brief 接管树实例按压槽：克隆实例虚表 → 记录原始槽 → 换入钩子 →
 *  实例指回克隆表。失败返回 false（排序不可用，弹窗其余功能不受
 *  影响）。对象不拥有虚表（XClass.h 注记），克隆表归本侧
 *  （xff_sortViewUninstall 回收）。 */
static bool xff_sortViewInstall(XFileDialog* dlg, XTreeWidget* view)
{
    XVtable* src;
    XVtable* clone;
    size_t bytes;
    void* orig;
    if (!dlg || !view) return false;
    /* [P3-37] 实例路径使「同一时刻至多一个对话框」不再成立：接管已被
     * 另一对话框的视图占用时先还原旧接管再换手（否则新对话框的表头
     * 点击会被路由到旧对话框＝xff_sortDialog 误投，且旧视图虚表指针
     * 悬垂）。同一视图重复装配为幂等同值。 */
    if (xff_sortViewVtable) {
        if (xff_sortView == view) return true;
        xff_sortViewUninstall();
    }
    src = XClassGetVtable(view);
    if (!src || !src->m_data || src->m_capacity == 0) return false;
    clone = (XVtable*)XMemory_malloc(sizeof(XVtable),
                                     XCLASS_DEFAULT_MEMORY_TYPE);
    if (!clone) return false;
    *clone = *src; /* 拷贝 m_size/m_capacity/m_name 标志，m_data 换堆拷贝。 */
    bytes = sizeof(void*) * (size_t)src->m_capacity;
    clone->m_data = (void**)XMemory_malloc(bytes, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!clone->m_data) {
        XFree_System(clone);
        return false;
    }
    XMemcpy(clone->m_data, src->m_data, bytes);
    clone->m_isStack = 0; /* m_data 为本侧堆拷贝（语义对齐堆模式虚表）。 */
    orig = XVtable_at(clone, (size_t)EXWidget_MousePressEvent);
    if (!orig) {
        XFree_System(clone->m_data);
        XFree_System(clone);
        return false;
    }
    xff_treePressOrig = (void (*)(XWidget*, XEvent*))orig;
    XVtable_At(clone, (size_t)EXWidget_MousePressEvent) =
        (void*)xff_treePressHook;
    XClassGetVtable(view) = clone;
    xff_sortViewVtable = clone;
    xff_sortView = view;
    xff_sortDialog = dlg;
    return true;
}

/** @brief 回收接管：还原实例虚表指向 + 释放克隆表与钩子态
 *  （须在树实例析构前调用——xff_teardown 删对话框前）。 */
static void xff_sortViewUninstall(void)
{
    if (xff_sortView && xff_sortViewVtable)
        XClassGetVtable(xff_sortView) = XTreeWidget_class_init();
    if (xff_sortViewVtable) {
        if (xff_sortViewVtable->m_data) XFree_System(xff_sortViewVtable->m_data);
        XFree_System(xff_sortViewVtable);
    }
    xff_sortView = NULL;
    xff_sortViewVtable = NULL;
    xff_treePressOrig = NULL;
    xff_sortDialog = NULL;
}

#endif /* XFILE_ON && XDIR_ON */

/** @brief 弹窗主屏居中（对标 Qt 静态便捷函数把对话框定位于屏幕中央）。 */
static void xff_centerOnScreen(XWidget* w)
{
    /* 窗口形态对话框（XDialog init 对无类型位叠加 Dialog 类型）几何
     * 为全局屏幕坐标：居中于父级顶层窗口（对标 QDialogPrivate::
     * adjustPosition）；子控件形态（历史/改型）几何为父系坐标，居
     * 中于父控件。无父时回退屏幕居中。 */
    XWidget* parent = w ? XWidget_parentWidget(w) : NULL;
    if (parent && w->m_isWindow) {
        XWidget* ptop = XWidget_topLevelWidget(parent);
        if (ptop && ptop != w) {
            XPoint po;
            int dw = XWidget_width(w);
            int dh = XWidget_height(w);
            int tw = XWidget_width(ptop);
            int th = XWidget_height(ptop);
            /* [弹窗随转·逻辑全局 2026-10-22] mapToGlobal 返回设备全局
               （旋转正变换后），对话框顶层窗 XWidget_move 需逻辑全局——
               90/270 下对话框错位（同 XComboBox xcombo_popupReposition
               根修）。父顶层的逻辑全局原点即其 m_windowRect 原点，
               rot==0 与 mapToGlobal(ptop,0) 逐位一致。 */
            po.x = ptop->m_windowRect.x;
            po.y = ptop->m_windowRect.y;
            XWidget_move(w, tw > dw ? po.x + (tw - dw) / 2 : po.x,
                            th > dh ? po.y + (th - dh) / 2 : po.y);
            return;
        }
    }
    if (parent) {
        int pw = XWidget_width(parent);
        int ph = XWidget_height(parent);
        int dw = XWidget_width(w);
        int dh = XWidget_height(w);
        XWidget_move(w, pw > dw ? (pw - dw) / 2 : 0,
                        ph > dh ? (ph - dh) / 2 : 0);
        return;
    }
    {
        XScreen* screen;
        XRect g;
        if (!w) return;
        screen = XGuiApplication_primaryScreen();
        if (!screen) return;
        g = XScreen_geometry(screen);
        if (g.width <= 0 || g.height <= 0) return;
        XWidget_move(w, g.x + (g.width - XWidget_width(w)) / 2,
                        g.y + (g.height - XWidget_height(w)) / 2);
    }
}

/** @brief 当前选中过滤器在其列表中的下标（未命中返回 0）。
 *  @note 纯状态计算（只读 m_nameFilters/m_selectedNameFilter），不受
 *  XFILE/XDIR 裁剪影响：静态便捷入口在无 GUI 桩路径也要回填下标
 *  （_3 的初始选中过滤器），故定义在目录枚举门控之外。 */
static int xff_selectedFilterIndex(const XFileDialog* dlg)
{
    int64_t i, n;
    if (!dlg || !dlg->m_selectedNameFilter || !dlg->m_nameFilters) return 0;
    n = XStringList_size_base((const XContainer*)dlg->m_nameFilters);
    for (i = 0; i < n; ++i) {
        const XString* f = (const XString*)(const void*)
            XStringList_at_base((const XVector*)dlg->m_nameFilters, i);
        if (f && XString_compare(f, dlg->m_selectedNameFilter) == 0)
            return (int)i;
    }
    return 0;
}

#if XFILE_ON && XDIR_ON

/* ---------- 目录浏览基础设施 ---------- */

/* ---------- 浏览会话状态（W10b-1 返回栈 / W10b-4 搜索前缀） ----------
 * 静态便捷函数路径同一时刻至多一个模态对话框（xff_runDialog 组装→
 * exec→回收严格串行），故承载为文件级静态：构建时与回收时清空
 * （xff_browsingStateReset），避免跨对话框残留。返回栈容器进程期
 * 常驻（可达静态存储，非泄漏口径），内容随清空释放。 */

/** @brief 后退历史栈（压入曾访问目录；对标 QFileDialog backStack）。 */
static XStringList* xff_backStack = NULL;

/** @brief 搜索前缀（W10b-4；空串=不过滤，ASCII 大小写不敏感）。 */
static char xff_searchPrefix[64] = "";

/** @brief 当前排序列（W10 表头段点击排序；0=名称 1=大小 2=类型，
 *  -1=未排序缺省序）。静态便捷函数同一时刻至多一个模态对话框，与
 *  后退栈/搜索前缀同一会话承载生命周期（xff_browsingStateReset 于
 *  构建前/回收后清防跨对话框残留；会话内换目录/切过滤器保持排序态，
 *  对标 QFileDialog 排序跨导航持久）。 */
static int xff_sortColumn = -1;

/** @brief 当前排序方向（0=升序，1=降序；对标 Qt AscendingOrder/
 *  DescendingOrder）。 */
static int xff_sortOrder = 0;

/** @brief 返回栈容器引用（惰性创建；失败返回 NULL，调用方降级）。 */
static XStringList* xff_backStackRef(void)
{
    if (!xff_backStack)
        xff_backStack =
            XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    return xff_backStack;
}

/* ---------- 激活手势去伪（单击不导航/双击不重复） ----------
 * 框架条目视图的按压路径会把"单击按下"也翻译成 activated
 * （XAbstractItemView 按压路径先发 clicked 后发 activated；树双击
 * 处理又会在 itemDoubleClicked 之后补发一次 itemActivated，与基类
 * activated 汇入同槽）。文件对话框语义（对标 QFileDialog）要求：
 * 单击只选中/回填，双击/Return 才激活。这里以两次同栈发射的落点
 * 时间差配对去伪：
 *  - activated 紧跟在单击回填（xff_viewClicked，同一次按压栈内先后
 *    发射）→ 按压伪激活，忽略；
 *  - activated 紧跟在已处理的一次激活（xff_viewRowActivated）之后
 *    → 双击的补发重复，忽略；
 *  - 键盘 Return 的 activated 无按压配对、距上次激活远超窗口 →
 *    真激活，放行。
 * 窗口取 50ms：同栈两次发射间隔为微秒级，远小于窗口；而双击两次
 * 按压间隔（人类 ~200ms 起）远大于窗口，真双击不受误伤。 */
#define XFF_ACTIVATE_PAIR_MS 50 /**< 同栈配对窗口（毫秒）。 */


/* ---------- 双击链守卫（交互猎获②：一次点击跨布局二次处理） ----------
 * 平台层（XPlatformNativeWindow_posix.c:3237-3256）的双击识别把"双击
 * 窗口（400ms，XPWN_DOUBLE_CLICK_INTERVAL_MS）内、4px（同源
 * XPWN_DOUBLE_CLICK_DISTANCE）邻域内"的每一记按压都替换为双击事件，
 * 且每次按压都刷新锚点——对标 Qt 只对成对的第二击发 doubleClicked、
 * 第三击回落普通按压（QGuiApplication 双击后先派 press）。后果：
 * 快速连点流被逐击翻译成"双击激活"，而文件对话框的双击激活会换
 * 目录（进子目录/回上级）——布局一换，同一点位命中的是【新布局
 * 的另一行】，下一记连点又在新布局上激活……一次点击流被多个布局
 * 各处理一次（实测 12 连点从仓库根一路下钻 Library/sqlite 三级；
 * Test 视图同 y 行=双击上级目录回落根视图后，新布局同 y 恰是 Test
 * 行被再次选中回显，即猎获②截图链）。
 * 守卫：导航提交目录记落点（xff_layoutMs，xff_cdEx 咽点）；激活槽
 * 发现本次激活落在上一导航的双击链窗口内，判为连点机器针残留——
 * 吞掉并滑动窗口（整段连点流至多放行流首的一次真双击）。人类
 * 双击间隔（≥150ms 成对）不受误伤：双击后的第三击在 Qt 语义本就
 * 不激活，此处行为对齐。 */
#define XFF_DBL_CHAIN_MS 400 /**< 平台双击链窗口（毫秒，与平台层同源）。 */

/** @brief 单调毫秒时钟（去伪配对用）。经 XDateTime 统一时间源：
 *  XDateTime_currentMSecsSinceEpoch 已切换为 CLOCK_MONOTONIC 单调
 *  实现（约束文档「外部依赖约束」时间源规则：Src 禁直呼
 *  clock/clock_gettime），语义与本助手原实现一致。 */
static int64_t xff_nowMs(void)
{
    return XDateTime_currentMSecsSinceEpoch();
}

/** @brief 最近一次单击回填落点（按压伪激活配对锚点；-1=尚无）。 */
static int64_t xff_lastClickMs = -1;

/** @brief 最近一次已处理激活落点（双击补发去重锚点；-1=尚无）。 */
static int64_t xff_lastActivateMs = -1;

/** @brief 最近一次导航换布局落点（双击链守卫锚点；-1=尚无）。
 *  见 XFF_DBL_CHAIN_MS 处注记：双击链窗口内的后续激活是快速连点
 *  流在新布局上的机器针残留，一律吞掉。 */
static int64_t xff_layoutMs = -1;

/* ---------- 模态重入护栏（交互猎获①：单击偶发"空选中"关闭） ----------
 * 子控件形态对话框与宿主页面同住一个原生顶层窗，模态门
 * （XWidget.c:1939 isWindowBlocked）对同顶层输入不设防——exec 阻塞
 * 期间宿主页面的「文件对话框」等触发按钮仍可点击，点击槽重入再次
 * 调用便捷函数即嵌套 exec：同位叠开第二个一模一样的对话框（实测
 * 风暴 40 击开出 5 层）。此后每次 取消/Esc/确定 只关掉最上层一个，
 * 状态栏被最后一层的结果覆盖；多层叠开后再点行/取消，最上层立即
 * 收场而屏幕上"对话框还在"，与测试员对哪一层在交互完全无关——
 * 外观即"单击行 → 对话框以选中=\"\" 立即关闭"（等效误确认；另
 * 实例无叠层故同操作正常=非必现）。护栏：模态在册期间拒绝再次
 * 进入便捷弹窗（对齐 Qt 真模态下按钮不可达的有效行为），嵌套调用
 * 按取消语义立即返回空，不再产生叠层。 */
static bool xff_execActive = false;

/** @brief 后退栈条目随「最后一份对话框」消亡清空（泄漏门 2026-11-12）。
 *  @details 实例路径导航（xff_navClicked → xff_cdEx pushHist）把上一目录
 *           压入进程期常驻的静态后退栈 xff_backStack；静态路径每次
 *           build/teardown 都经 xff_browsingStateReset 清条目，实例路径为
 *           不误清护栏与并存对话框会话而从不清理 ⇒ 条目跨对话框残留并随
 *           导航逐条增长（QtAlign 泄漏门实抓 +2088 且复核遍仍增长）。
 *           此处仅在无并存实例登记（调用方已先兑现自己的槽）且静态模态
 *           不在册（xff_execActive）时清**条目**：容器保留（进程期语义
 *           不变），不触碰护栏/搜索前缀/排序等其余会话标量（静态路径
 *           生命周期不变）。无在册对话框时清零条目对任何存活者零影响。 */
/** @brief 逐条释放后退栈条目（容器保留，进程期语义不变）。
 *  @details [泄漏门 2026-11-12] `XStringList_clear_base`（即
 *           XVector_clear_base）只清数组记数、**不析构元素**——微探针实测
 *           push 10 条 +2488B、clear 仅回落 −560B（数组块）、条目要等
 *           XClassDelete 容器才补清（−2016B）。后退栈容器按设计进程期
 *           常驻、永不析构 ⇒ 每次「clear_base 式清空」都把条目整批滞留
 *           （实例导航换目录逐条压栈，QtAlign 泄漏门实抓每导航 ~+72B 且
 *           复核遍仍增长）。静态路径的 xff_browsingStateReset 同一问题
 *           （清空即滞留），两处统一走本函数：先逐条 XClassDelete 元素
 *           再 clear_base 落数组记数。 */
static void xff_backStackDrainEntries(void)
{
    int64_t n;
    int64_t i;
    if (!xff_backStack) return;
    n = XStringList_size_base((const XContainer*)xff_backStack);
    for (i = 0; i < n; ++i) {
        XString* item = (XString*)(void*)XStringList_at_base(
            (const XVector*)xff_backStack, i);
        if (item) XClassDelete((XClass*)item);
    }
    XStringList_clear_base((XContainer*)xff_backStack);
}

static void xff_backStackReleaseIfIdle(void)
{
    int i;
    for (i = 0; i < XFF_PENDING_SLOTS; ++i) {
        if (s_xffPending[i].dlg) return;
    }
    if (xff_execActive) return;
    xff_backStackDrainEntries();
}

/** @brief 清空浏览会话状态（对话框构建前/回收后调用防跨实例残留）。 */
static void xff_browsingStateReset(void)
{
    xff_backStackDrainEntries();
    xff_searchPrefix[0] = '\0';
    xff_sortColumn = -1;
    xff_sortOrder = 0;
    xff_lastClickMs = -1;
    xff_lastActivateMs = -1;
    xff_layoutMs = -1;
    xff_execActive = false;
}
/** @brief 后退可用（栈非空）。 */
static bool xff_backCanGo(void)
{
    return xff_backStack &&
        XStringList_size_base((const XContainer*)xff_backStack) > 0;
}

/** @brief 同步后退按钮启用态：栈空禁用灰化（对标 Qt 回退钮）。 */
static void xff_updateBackButton(XFileDialog* dlg)
{
    XPushButton* back;
    if (!dlg) return;
    back = (XPushButton*)xff_childByName(&dlg->m_base, XFF_NAME_BACKBTN);
    if (back)
        XWidget_setEnabled((XWidget*)back, xff_backCanGo());
}

/** @brief ASCII 大小写折叠（本地化无关，搜索匹配用）。 */
static char xff_asciiLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

/** @brief ASCII 大小写不敏感名称比较（W10 名称列排序键）。
 *  逐字节折叠后比较；非 ASCII（UTF-8 多字节序列）字节原样参与——
 *  UTF-8 字节序即码点序，与 XStrcmp/XString_compare 既有承载一致。
 *  全库无本地化整序器（XDir_LocaleAware 在 XDir 比较器中未消费、
 *  XTreeWidget_sortItems 键为字节敏感 XStrcmp），名称列「大小写
 *  不敏感本地化比较」以此近似承载（搜索匹配 xff_asciiLower 同款
 *  折叠口径）。 */
static int xff_nameCaseCmp(const char* a, const char* b)
{
    const unsigned char* p = (const unsigned char*)(a ? a : "");
    const unsigned char* q = (const unsigned char*)(b ? b : "");
    while (*p && *q) {
        unsigned char ca = (unsigned char)xff_asciiLower((char)*p);
        unsigned char cb = (unsigned char)xff_asciiLower((char)*q);
        if (ca != cb) return ca < cb ? -1 : 1;
        ++p;
        ++q;
    }
    if (*p) return 1;
    if (*q) return -1;
    return 0;
}

/** @brief 文本键显示序映射（W10 表头排序：名称列键=条目名称、类型列
 *  键=类型列文本）：order[k]=源下标（相对 offset 基准），稳定插入序
 *  （键=xff_nameCaseCmp ASCII 大小写折叠比较，相等不换位保持源序——
 *  对标 Qt 稳定排序等键保位）。返回堆数组（调用方 XFree_System 回收）；
 *  list 为空/分配失败返回 NULL（调用方按恒等序降级）。 */
static int64_t* xff_textOrderMap(const XStringList* list, int64_t offset,
                                 int64_t n, bool descending)
{
    int64_t* order;
    int64_t i;
    if (!list || n <= 0) return NULL;
    order = (int64_t*)XMemory_malloc(sizeof(int64_t) * (size_t)n,
                                     XCLASS_DEFAULT_MEMORY_TYPE);
    if (!order) return NULL;
    for (i = 0; i < n; ++i) order[i] = i;
    for (i = 1; i < n; ++i) {
        int64_t key = order[i];
        int64_t j = i - 1;
        const XString* ks = (const XString*)(const void*)
            XStringList_at_base(list, offset + key);
        const char* keyText = ks ? XString_toUtf8(ks) : NULL;
        while (j >= 0) {
            const XString* js = (const XString*)(const void*)
                XStringList_at_base(list, offset + order[j]);
            const char* jText = js ? XString_toUtf8(js) : NULL;
            int cmp = xff_nameCaseCmp(jText, keyText);
            bool shift = descending ? (cmp < 0) : (cmp > 0);
            if (!shift) break;
            order[j + 1] = order[j];
            --j;
        }
        order[j + 1] = key;
    }
    return order;
}

/** @brief 大小列当前排序态下的显示序映射（order[k]=源下标；键=原始
 *  字节值数值比较、稳定等值保序）。返回堆数组（调用方 XFree_System
 *  回收）；sizes 为空/分配失败返回 NULL（调用方按恒等序降级）。
 *  @note 库侧 XDir_entryList_2 枚举不 stat（XDir.c info.size 恒 0）、
 *  XDir_Size 比较器恒等值退化 readdir 序——原始字节值由 xff_listDir
 *  在装载三列文本时同源采集（XFileInfo_size），数值序在此承载。 */
static int64_t* xff_sizeOrderMap(const int64_t* sizes, int64_t n,
                                 bool descending)
{
    int64_t* order;
    int64_t i;
    if (!sizes || n <= 0) return NULL;
    order = (int64_t*)XMemory_malloc(sizeof(int64_t) * (size_t)n,
                                     XCLASS_DEFAULT_MEMORY_TYPE);
    if (!order) return NULL;
    for (i = 0; i < n; ++i) order[i] = i;
    for (i = 1; i < n; ++i) {
        int64_t key = order[i];
        int64_t j = i - 1;
        while (j >= 0) {
            int64_t a = sizes[order[j]];
            int64_t b = sizes[key];
            bool shift = descending ? (a < b) : (a > b);
            if (!shift) break;
            order[j + 1] = order[j];
            --j;
        }
        order[j + 1] = key;
    }
    return order;
}


/** @brief 搜索过滤判定：名称是否以当前搜索前缀开头（大小写不敏感；
 *  空前缀恒通过=全列显示）。 */
static bool xff_searchAccept(const char* name)
{
    size_t i;
    if (!xff_searchPrefix[0]) return true;
    if (!name) return false;
    for (i = 0; xff_searchPrefix[i]; ++i) {
        if (xff_asciiLower(name[i]) !=
            xff_asciiLower(xff_searchPrefix[i]))
            return false;
    }
    return true;
}


/** @brief 解析 Qt 风格过滤器串中的通配模式（对标 nameFilters 的括号
 *  截取）："Images (*.png *.jpg)" → ["*.png","*.jpg"]。
 * @note  XDir_nameFiltersFromString 不剥说明文字，这里自行解析；无括号
 *        时整串按模式表处理（空表=不过滤，对标 Qt 空过滤器语义）。 */
static XStringList* xff_filterPatterns(const XString* filter)
{
    XStringList* out = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    const char* s;
    const char* lparen;
    const char* rparen;
    char* dup;
    char* token;
    char* savePtr = NULL;
    if (!out || !filter) return out;
    s = XString_toUtf8(filter);
    if (!s) return out;
    lparen = XStrchr(s, '(');
    rparen = lparen ? XStrchr(lparen, ')') : NULL;
    if (lparen && rparen && rparen > lparen) {
        dup = XStrdup(lparen + 1);
        if (dup && rparen > lparen + 1)
            dup[rparen - lparen - 1] = '\0';
    } else {
        dup = XStrdup(s);
    }
    if (!dup) return out;
    savePtr = NULL;
    token = XStrtokReentrant(dup, " ;,", &savePtr);
    while (token) {
        if (XStrchr(token, '*') || XStrchr(token, '?'))
            XStringList_push_back_utf8(out, token);
        token = XStrtokReentrant(NULL, " ;,", &savePtr);
    }
    XFree_System(dup);
    return out;
}

/** @brief 探测目录路径可用（存在性；栈上探测不拥有对象，与
 *  getSaveFileName 内 XDir_init_2+exists_1 探测同款模式）。 */
static bool xff_dirUsable(const XString* dirStr)
{
    XDir probe;
    bool ok;
    if (!dirStr) return false;
    XDir_init_2(&probe, dirStr);
    ok = XDir_exists_1(&probe);
    XClassDeinit((XClass*)&probe);
    return ok;
}

/** @brief 用户家目录回退路径（HOME → USERPROFILE 链式解析，XDir 探测
 *  存在才返回；无可用回退返回 NULL。返回值调用方拥有）。
 *  @note Windows 上 HOME 通常未设置，USERPROFILE（C:\Users\<用户>）是
 *  惯例来源；两者都缺失时导航窗格仅剩「此电脑」。 */
static XString* xff_homeDir(void)
{
    const char* candidates[2];
    int i;
    candidates[0] = XSystem_environment("HOME");        /* POSIX 惯例 */
    candidates[1] = XSystem_environment("USERPROFILE"); /* Windows 惯例 */
    for (i = 0; i < (int)(sizeof(candidates) / sizeof(candidates[0])); ++i) {
        XString* hs;
        if (!candidates[i] || !candidates[i][0]) continue;
        hs = XString_create_utf8(candidates[i]);
        if (!hs) continue;
        if (xff_dirUsable(hs)) return hs;
        XClassDelete((XClass*)hs);
    }
    return NULL;
}

/** @brief 文件大小人性化文本（B/KB/MB/GB，对标 Win10 大小列）。 */
static void xff_formatSize(char* buf, size_t cap, int64_t bytes)
{
    if (!buf || cap == 0) return;
    if (bytes < 1024)
        XSnprintf(buf, cap, "%lld B", (long long)bytes);
    else if (bytes < 1024 * 1024)
        XSnprintf(buf, cap, "%.1f KB", (double)bytes / 1024.0);
    else if (bytes < 1024LL * 1024 * 1024)
        XSnprintf(buf, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else
        XSnprintf(buf, cap, "%.1f GB",
                 (double)bytes / (1024.0 * 1024.0 * 1024.0));
}

/** @brief 条目类型列文本：目录「文件夹」；有扩展名「<大写SUF> 文件」；
 *  无扩展名「文件」（对标 Win10 类型列）。返回堆串（调用方拥有）。 */
static XString* xff_typeTextOf(XFileInfo* info)
{
    char upper[96];
    XString* suffix;
    const char* s;
    size_t i;
    if (!info) return XString_create_utf8("文件");
    if (XFileInfo_isDir(info)) return XString_create_utf8("文件夹");
    suffix = XFileInfo_completeSuffix(info);
    s = suffix ? XString_toUtf8(suffix) : NULL;
    if (!s || !s[0]) {
        if (suffix) XClassDelete((XClass*)suffix);
        return XString_create_utf8("文件");
    }
    for (i = 0; s[i] && i + 1 < sizeof(upper); ++i)
        upper[i] = (s[i] >= 'a' && s[i] <= 'z')
            ? (char)(s[i] - 'a' + 'A') : s[i];
    upper[i] = '\0';
    XClassDelete((XClass*)suffix);
    return XString_create_fmt_utf8("%s 文件", upper);
}

/** @brief 从 XFileInfo 提取一行三列文本追加进平行表（names/sizes/
 *  types 同步追加保持行序一致；对应表为 NULL 则跳过该列）。 */
static void xff_appendInfoRow(XStringList* names, XStringList* sizes,
                              XStringList* types, XFileInfo* info)
{
    char sbuf[32];
    XString* nm;
    XString* tp;
    if (!names || !info) return;
    nm = XFileInfo_fileName(info);
    if (nm) {
        XStringList_push_back_utf8(names, XString_toUtf8(nm));
        XClassDelete((XClass*)nm);
    }
    if (sizes) {
        if (XFileInfo_isDir(info))
            /* 目录行大小列留空（对标 Qt/Win10：大小列仅对文件有义，
             * 目录一律空、类型列「文件夹」；行 0 ".." 既有口径一致，
             * 消除「..」空 vs 普通目录「文件夹」的两制并存——交互
             * 猎获⑤）。 */
            XStringList_push_back_utf8(sizes, "");
        else {
            xff_formatSize(sbuf, sizeof(sbuf), XFileInfo_size(info));
            XStringList_push_back_utf8(sizes, sbuf);
        }
    }
    if (types) {
        tp = xff_typeTextOf(info);
        if (tp) {
            XStringList_push_back_utf8(types, XString_toUtf8(tp));
            XClassDelete((XClass*)tp);
        }
    }
}

/** @brief 列出目录内容（名称过滤只作用于文件，目录恒列出，对标
 *  QFileDialog 过滤语义）。行序约定：目录表在前、文件表在后。
 *  sizes/types 为平行输出表（与 dirs+files 拼接序一致：前 dirs 段
 *  后 files 段；目录行大小列留空（Qt/Win10 口径，见 xff_appendInfoRow）；
 *  可为 NULL 不取）——名称与
 *  大小/类型同源于一次 entryInfoList 枚举，行映射不脱节。
 *  outOrderDirs/outOrderFiles 输出当前表头排序态的显示序映射
 *  （order[k]=各自表内源下标；NULL=恒等序，调用方 XFree_System 回收）：
 *  名称列=名称 ASCII 折叠稳定序（xff_textOrderMap）；大小列=原始字节
 *  值数值稳定序（xff_sizeOrderMap，原始值在此与三列文本同源采集——
 *  库侧 XDir_entryList_2 枚举不 stat、XDir_Size 比较器恒等值退化
 *  readdir 序，见 xff_sizeOrderMap 注记）；类型列=类型列文本折叠
 *  稳定序（xff_textOrderMap，键取 types 平行表文件段——库侧 XDir_Type
 *  比较器实测乱序，活体探针核实）。目录组恒名称序（目录行大小/
 *  类型键恒等，名称序即确定序，对标 Qt 稳定序等键保位）。
 *  [P3-43 接线 2026-11-12] dlg->m_dirFilters（XDirFilter 位集，与
 *  QDir::Filters 逐位同域）真实参与合并：可见性/权限位
 *  （Hidden/System/NoSymLinks/Readable/Writable/Executable/Modified/
 *  CaseSensitive）并入两路枚举的 filters；Dirs/Files 类型位门控两路
 *  枚举是否进行（缺省 AllEntries|AllDirs|NoDotAndDotDot 全开；零位
 *  视为无限制；NoFilter(-1) 哨兵必须挡在合并式外——按位与会把全部
 *  位拉齐）。dirsOnly（ShowDirsOnly 选项）仍独立门控文件枚举。
 *  @note XDir_Hidden 语义已对齐 Qt（2026-11-15）：「**额外包含**隐藏条目」
 *  ——不含该位时隐藏条目被排除，含则照列（QDir::Hidden 文档口径
 *  「List hidden files」，qdir.cpp:1219；QDirListing::IteratorFlag::
 *  IncludeHidden 同义）。位值原样透传（约定「位值同域直接按位用」），
 *  XDir.c 过滤分支同步收口（台账批 9 登记的差异），无残留。 */
static void xff_listDir(const XFileDialog* dlg, const XString* dirStr,
                        const XStringList* patterns,
                        bool dirsOnly, XStringList** outDirs,
                        XStringList** outFiles, XStringList** outSizes,
                        XStringList** outTypes, int64_t** outOrderDirs,
                        int64_t** outOrderFiles)
{
    XDir* dir;
    XFileInfoList* di = NULL;
    XFileInfoList* fi = NULL;
    int64_t* rawSizes = NULL; /* 大小列数值序键（nd+nf 平行；可 NULL）。 */
    int64_t rawN = 0;
    size_t i, n;
    int userFilters = dlg ? dlg->m_dirFilters : 0;
    /* 可见性/权限位合并（NoFilter(-1) 哨兵与零位挡在合并式外）。 */
    int filterExtra = (userFilters > 0)
        ? (userFilters & (int)(XDir_Hidden | XDir_System | XDir_NoSymLinks |
                               XDir_Readable | XDir_Writable |
                               XDir_Executable | XDir_Modified |
                               XDir_CaseSensitive))
        : 0;
    /* 类型位门控：Dirs/AllDirs 位缺省（含零位/哨兵）全开，显式收窄
     * 才关闭对应枚举（导航恒需目录行）。 */
    bool wantDirs = (userFilters <= 0) ||
                    ((userFilters & (int)(XDir_Dirs | XDir_AllDirs)) != 0);
    bool wantFiles = (userFilters <= 0) ||
                     ((userFilters & (int)XDir_Files) != 0);
    if (outOrderDirs) *outOrderDirs = NULL;
    if (outOrderFiles) *outOrderFiles = NULL;
    *outDirs = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    *outFiles = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (outSizes)
        *outSizes = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (outTypes)
        *outTypes = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!*outDirs || !*outFiles) return;
    dir = dirStr ? XDir_create_2(dirStr) : NULL;
    if (dir && !XDir_exists_1(dir)) {
        XClassDelete((XClass*)dir);
        dir = NULL;
    }
    if (!dir) {
        /* 目录枚举失败（XDir_create_2/exists 失败，含 dirStr 为空）
         * 不再静默空列表：回退用户家目录重试（夜间实证：CWD 无子
         * 目录且无匹配文件时列表只剩 ".." 行，家目录回退是解药；
         * 家目录也不可用则维持空列表原语义）。 */
        XString* home = xff_homeDir();
        if (home) {
            dir = XDir_create_2(home);
            XClassDelete((XClass*)home);
            if (dir && !XDir_exists_1(dir)) {
                XClassDelete((XClass*)dir);
                dir = NULL;
            }
        }
        if (!dir) return;
    }
    /* 名称与大小/类型同源：条目信息表一次枚举同时产出三列。
     * 源枚举恒按 XDir_Name|XDir_DirsFirst 基序（三列统一）：表头排序
     * 的方向与键序全部由显示序映射承载（见函数头注记）——库侧
     * XDir_Size 键缺 stat（恒 0）、XDir_Type 比较器实测乱序（活体
     * 探针核实），除名称外的源旗标不可依赖；基序取名称序还使等键
     * 条目按名称保位，与 Qt 稳定序等键保位一致。目录表恒按名称
     * （目录行大小/类型排序键恒等——大小列空串、类型列「文件夹」，
     * 名称序即确定序）；目录恒在
     * 文件前由目录/文件两表分段装载结构性保证，XDir_DirsFirst 分组
     * 比较器双保险。 */
    if (wantDirs) {
        di = XDir_entryInfoList_2(
            dir, NULL,
            (XDirFilters)(XDir_Dirs | XDir_AllDirs | XDir_NoDotAndDotDot |
                          (XDirFilters)filterExtra),
            (XDirSortFlags)(XDir_Name | XDir_DirsFirst));
    }
    if (!dirsOnly && wantFiles) {
        if (!patterns ||
            XStringList_size_base((const XContainer*)patterns) == 0)
            fi = XDir_entryInfoList_2(
                dir, NULL,
                (XDirFilters)(XDir_Files | XDir_NoDotAndDotDot |
                              (XDirFilters)filterExtra),
                (XDirSortFlags)(XDir_Name | XDir_DirsFirst));
        else
            fi = XDir_entryInfoList_2(
                dir, patterns,
                (XDirFilters)(XDir_Files | XDir_NoDotAndDotDot |
                              (XDirFilters)filterExtra),
                (XDirSortFlags)(XDir_Name | XDir_DirsFirst));
    }
    /* 大小列数值键同源采集：容量=两表行数和，装载循环内逐行填充
     * （XFileInfo_size 与大小列文本同一来源，行映射不脱节）。 */
    n = (di ? XVector_size_base(di) : 0) + (fi ? XVector_size_base(fi) : 0);
    if (xff_sortColumn == 1 && n > 0) {
        rawSizes = (int64_t*)XMemory_malloc(sizeof(int64_t) * (size_t)n,
                                            XCLASS_DEFAULT_MEMORY_TYPE);
    }
    if (di) {
        n = XVector_size_base(di);
        for (i = 0; i < n; ++i) {
            XFileInfo* info = (XFileInfo*)XVector_at_base(di, (int64_t)i);
            xff_appendInfoRow(*outDirs, outSizes ? *outSizes : NULL,
                              outTypes ? *outTypes : NULL, info);
            if (rawSizes) rawSizes[rawN++] = XFileInfo_size(info);
        }
        XClassDelete(di);
    }
    if (fi) {
        n = XVector_size_base(fi);
        for (i = 0; i < n; ++i) {
            XFileInfo* info = (XFileInfo*)XVector_at_base(fi, (int64_t)i);
            xff_appendInfoRow(*outFiles, outSizes ? *outSizes : NULL,
                              outTypes ? *outTypes : NULL, info);
            if (rawSizes) rawSizes[rawN++] = XFileInfo_size(info);
        }
        XClassDelete(fi);
    }
    /* 显示序映射按当前排序态产出（NULL=恒等序）；nd/nf 取两表行数。 */
    {
        bool desc = (xff_sortOrder == 1);
        int64_t ndAll = XStringList_size_base((const XContainer*)*outDirs);
        int64_t nfAll = XStringList_size_base((const XContainer*)*outFiles);
        if (xff_sortColumn == 0) {
            /* 名称列：键=名称（ASCII 折叠）。 */
            if (outOrderDirs)
                *outOrderDirs = xff_textOrderMap(*outDirs, 0, ndAll, desc);
            if (outOrderFiles)
                *outOrderFiles = xff_textOrderMap(*outFiles, 0, nfAll, desc);
        } else if (xff_sortColumn == 1) {
            /* 大小列：键=原始字节值（数值）。 */
            if (outOrderFiles)
                *outOrderFiles = xff_sizeOrderMap(
                    rawSizes ? rawSizes + ndAll : NULL, nfAll, desc);
        } else if (xff_sortColumn == 2 && outTypes && *outTypes) {
            /* 类型列：键=类型列文本（「TXT 文件」等，即大写扩展名）；
             * types 平行表含目录段（前 ndAll 行），文件段自 ndAll 起。 */
            if (outOrderFiles)
                *outOrderFiles = xff_textOrderMap(*outTypes, ndAll, nfAll,
                                                  desc);
        }
    }
    if (rawSizes) XFree_System(rawSizes);
    XClassDelete((XClass*)dir);
}

/** @brief 拼接目录与名称为路径（'/' 分隔；对标 QDir::filePath 简化）。
 *  目录以 '/' 结尾（根目录 "/" 或导航窗格「此电脑」目标）时不再追加
 *  分隔符，防产 "//sub" 双斜杠路径（目录模式确认/双击进子目录共用）。 */
static XString* xff_joinPath(const XString* dir, const char* name)
{
    const char* d = (dir && XString_toUtf8(dir)) ? XString_toUtf8(dir) : ".";
    size_t n = XStrlen(d);
    if (n > 0 && d[n - 1] == '/')
        return XString_create_fmt_utf8("%s%s", d, name ? name : "");
    return XString_create_fmt_utf8("%s/%s", d, name ? name : "");
}

/** @brief 路径分隔符判定：POSIX '/' 与 Windows '\' 同等对待。 */
static bool xff_isSep(char c)
{
    return c == '/' || c == '\\';
}

/** @brief 推导父目录（平台中立版，对标 QFileDialog 双击 ".." 回上级）。
 *  @details 相对路径（demo 便捷路径传起始目录 "."）解析为进程 CWD 下的
 *  条目：parent(".")=parent(CWD)、parent("foo")=CWD。
 *  平台差异根修（Windows「上级」点击即崩的根因）：旧实现只认 '/'，
 *  Windows CWD 形如 "C:\Users\x"（无正斜杠）→ 无分隔符分支 →
 *  递归取 CWD 永不终止 → 栈溢出崩溃。现版：
 *  ① '/' 与 '\' 同等对待；② 识别 Windows 盘符根（C:、C:\、C:/，
 *  自身即顶）；③ 递归深度守卫（≤1 层 CWD 解析，杜绝无限递归）；
 *  ④ UNC 路径按最后一段常规回落。 */
static XString* xff_parentOfDepth(const XString* dir, int depth)
{
    const char* s;
    size_t len, end, cut;
    if (!dir || !(s = XString_toUtf8(dir)) || !s[0])
        return XString_create_utf8("/");
    len = XStrlen(s);

    /* Windows 盘符根："C:"、"C:\"、"C:/" —— 自身即顶，无法再上。 */
    if (len >= 2 && s[1] == ':') {
        if (len == 2)
            return XString_create_fmt_utf8("%c:\\", s[0]);
        if (len == 3 && xff_isSep(s[2]))
            return XString_create_fmt_utf8("%.*s", (int)len, s);
    }

    /* 剥离末尾分隔符；全串皆分隔符按 POSIX 根处理。 */
    end = len;
    while (end > 0 && xff_isSep(s[end - 1])) end--;
    if (end == 0)
        return XString_create_utf8("/");

    /* 找末段之前的最后一个分隔符。 */
    cut = end;
    while (cut > 0 && !xff_isSep(s[cut - 1])) cut--;

    if (cut == 0) {
        /* 无分隔符：盘符名 → 盘根；相对名 → CWD 语义（深度限一层）。 */
        if (len == 2 && s[1] == ':')
            return XString_create_fmt_utf8("%c:\\", s[0]);
        if (depth < 1) {
            XString* cwd = XDir_currentPath();
            XString* joined;
            XString* parent;
            if (!cwd) return XString_create_utf8("/");
            joined = XString_create_fmt_utf8("%s/%.*s",
                                             XString_toUtf8(cwd),
                                             (int)end, s);
            parent = xff_parentOfDepth(joined, depth + 1);
            XClassDelete((XClass*)joined);
            XClassDelete((XClass*)cwd);
            return parent;
        }
        return XString_create_utf8("/");
    }

    /* 父 = [0..cut)：cut-1 为分隔符下标，父段不含分隔符本身；
       父本身为根形态时返回根。 */
    if (cut == 1)
        return XString_create_utf8("/");                        /* "/x" → "/" */
    if (cut == 3 && s[1] == ':' && xff_isSep(s[2]))
        return XString_create_fmt_utf8("%.*s", (int)cut, s);    /* "C:\x" → "C:\" */
    if (cut == 2 && s[1] == ':')
        return XString_create_fmt_utf8("%c:\\", s[0]);          /* "C:x" → "C:\" */
    return XString_create_fmt_utf8("%.*s", (int)(cut - 1), s);
}

static XString* xff_parentOf(const XString* dir)
{
    return xff_parentOfDepth(dir, 0);
}

/** @brief 导航窗格条目（对标 Qt QFileDialog 侧栏 QUrlModel：用户可读
 *  名 + 实际路径两平行表，行序一一对应）。
 *  [P3-44 参数化 2026-11-12] dlg->m_sidebarUrls 非空时条目整体改由该
 *  列表产出（条目名取路径末段，根路径取全串），替换固定内置表；空
 *  列表回落内置表。装配（xff_buildInto）与点击解析（xff_navClicked）、
 *  高亮同步（xff_syncNavSelection）共用本函数——行→路径映射由同一
 *  条目源产出，点第 i 行不会跳到别的目录。
 *  内置表口径：「此电脑」恒为根 "/"；家目录下
 *  Desktop/Documents/Downloads/Pictures/Music 经 XDir 探测存在才显示。
 *  条目行序确定（环境不变则重建同序），故点击槽按需重建后按下标
 *  解析路径，无需跨槽持有状态。 */
static void xff_navEntries(const XFileDialog* dlg,
                           XStringList** outNames, XStringList** outPaths)
{
    static const char* const kNames[] = {
        "桌面", "文档", "下载", "图片", "音乐"
    };
    static const char* const kSubs[] = {
        "Desktop", "Documents", "Downloads", "Pictures", "Music"
    };
    const char* home;
    XString* homeStr;
    int i;
    *outNames = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    *outPaths = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!*outNames || !*outPaths) {
        if (*outNames) XClassDelete((XClass*)*outNames);
        if (*outPaths) XClassDelete((XClass*)*outPaths);
        *outNames = NULL;
        *outPaths = NULL;
        return;
    }
    /* 自定义侧栏（setSidebarUrls 非空）：条目整体来自该列表（对标
     * QFileDialog::setSidebarUrls 非原生路径更新 sidebar，
     * qfiledialog.cpp:401-406）。条目名取路径末段（Qt 侧栏显示用户
     * 可读名，路径串承载无独立名称 → basename 约定）；根/无末段取
     * 全串。 */
    if (dlg && dlg->m_sidebarUrls &&
        XStringList_size_base((const XContainer*)dlg->m_sidebarUrls) > 0) {
        int64_t k, sn = XStringList_size_base(
            (const XContainer*)dlg->m_sidebarUrls);
        for (k = 0; k < sn; ++k) {
            XString* url = (XString*)(void*)XStringList_at_base(
                (const XVector*)dlg->m_sidebarUrls, k);
            const char* u = url ? XString_toUtf8(url) : NULL;
            const char* base;
            if (!u || !u[0]) continue;
            base = u + XStrlen(u);
            while (base > u && (base[-1] == '/' || base[-1] == '\\'))
                --base; /* 剥尾分隔符。 */
            if (base == u) {
                base = u; /* 全分隔符（根路径 "/"/"C:\"）：取全串。 */
            } else {
                const char* seg = base;
                while (seg > u && seg[-1] != '/' && seg[-1] != '\\') --seg;
                base = seg;
            }
            XStringList_push_back_utf8(*outNames, base);
            XStringList_push_back_utf8(*outPaths, u);
        }
        return;
    }
    /* 「此电脑」= 当前所在盘根（POSIX "/"、Windows 取 CWD 盘根如
       "C:\"；恒显示，对标 Win10 侧栏此电脑入口）。 */
    {
        XString* cwd = XDir_currentPath();
        XString* pcRoot = NULL;
        if (cwd) {
            const char* cs = XString_toUtf8(cwd);
            if (cs && cs[0] && cs[1] == ':')
                pcRoot = XString_create_fmt_utf8("%c:\\", cs[0]);
        }
        XStringList_push_back_utf8(*outNames, "此电脑");
        XStringList_push_back_utf8(*outPaths, pcRoot ? XString_toUtf8(pcRoot) : "/");
        if (pcRoot) XClassDelete((XClass*)pcRoot);
        if (cwd) XClassDelete((XClass*)cwd);
    }
    homeStr = xff_homeDir();
    home = homeStr ? XString_toUtf8(homeStr) : NULL;
    if (!home) return;
    for (i = 0; i < (int)(sizeof(kNames) / sizeof(kNames[0])); ++i) {
        XString* cand = XString_create_fmt_utf8("%s/%s", home, kSubs[i]);
        if (!cand) continue;
        /* 对标 Qt QFileDialog 侧栏 QUrlModel：标准位置条目恒显示
         * （QStandardPaths 不做存在性过滤）。桌面 Windows/Linux 上这些
         * 目录天然存在；嵌入式/新系统家目录下缺失时按需幂等创建——
         * 否则侧栏只剩「此电脑」一条（真机 TPC1071Gi 实测），与桌面
         * 体验不一致。创建失败（只读盘等）再退化为隐藏该条目。 */
        if (!xff_dirUsable(cand)) {
            XDir mk;
            XString* candCopy = XString_create_copy(cand);
            if (candCopy) {
                XDir_init_2(&mk, candCopy);
                if (XDir_mkpath(&mk, candCopy)) {
                    /* 创建成功：保持显示。 */
                }
                XClassDeinit((XClass*)&mk);
                XClassDelete((XClass*)candCopy);
            }
        }
        if (xff_dirUsable(cand)) {
            XStringList_push_back_utf8(*outNames, kNames[i]);
            XStringList_push_back_utf8(*outPaths, XString_toUtf8(cand));
        }
        XClassDelete((XClass*)cand);
    }
    XClassDelete((XClass*)homeStr);
}

/* ---------- 导航窗格高亮同步（交互猎获③） ----------
 * 点击窗格条目→xff_cdEx 换目录，但窗格选中行从不随动：高亮滞留
 * 旧条目 10s+，后续其它导航时才滞后迁移。凡换目录都经 xff_cdEx
 * 中央咽点——在此按新目录反查窗格路径表并同步选中行（含尾分隔符
 * 归一："C:\" 对 "C:"、"/" 对根；无匹配目录（如深浏览态）清高亮，
 * 对标 Qt QFileDialog 侧栏 QUrlModel 随 currentChanged 联动）。 */

/** @brief 路径尾分隔符归一比较（ASCII 精确；两侧先剥尽尾部 '/'
 *  与 '\' 再比较——根 "/" 归一为空串与窗格「此电脑」路径 "/" 同串，
 *  Windows 盘根 "C:\" 与 "C:" 同串）。 */
static bool xff_pathSameTailTrim(const char* a, const char* b)
{
    size_t la, lb, i;
    if (!a || !b) return false;
    la = XStrlen(a);
    lb = XStrlen(b);
    while (la > 0 && (a[la - 1] == '/' || a[la - 1] == '\\')) --la;
    while (lb > 0 && (b[lb - 1] == '/' || b[lb - 1] == '\\')) --lb;
    if (la != lb) return false;
    /* 分隔符/大小写归一逐字符比较：导航条目路径与当前目录可能混用
     * 正反斜杠（home 拼接 vs XDir 绝对化），Windows 盘符大小写亦异——
     * 逐字节 XMemcmp 会因分隔符风格误判不同路径（导航高亮不随动）。 */
    for (i = 0; i < la; ++i) {
        char ca = (a[i] == '/') ? '\\' : a[i];
        char cb = (b[i] == '/') ? '\\' : b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

/** @brief 按当前目录同步导航窗格选中行（xff_cdEx 换目录后调用；
 *  行序=xff_navEntries 确定性生成，与组装时一致；越界/无匹配清
 *  高亮。setCurrentIndex(ClearAndSelect) 承载高亮迁移，-1 只清
 *  当前项、选择集另经 clearSelection 兜底（基类口径：无效索引
 *  不动选择集合）。 */
static void xff_syncNavSelection(XFileDialog* dlg)
{
    XListView* nav;
    XStringList* names = NULL;
    XStringList* paths = NULL;
    const char* dirUtf8;
    int64_t i, n;
    int match = -1;
    if (!dlg || !dlg->m_directory) return;
    nav = (XListView*)xff_childByName(&dlg->m_base, XFF_NAME_NAV);
    if (!nav) return;
    dirUtf8 = XString_toUtf8(dlg->m_directory);
    if (!dirUtf8) return;
    xff_navEntries(dlg, &names, &paths);
    if (!names || !paths) {
        if (names) XClassDelete((XClass*)names);
        if (paths) XClassDelete((XClass*)paths);
        return;
    }
    n = XStringList_size_base((const XContainer*)paths);
    for (i = 0; i < n; ++i) {
        const XString* item = (const XString*)(const void*)
            XStringList_at_base((const XVector*)paths, i);
        if (item && xff_pathSameTailTrim(XString_toUtf8(item), dirUtf8)) {
            match = (int)i;
            break;
        }
    }
    XClassDelete((XClass*)names);
    XClassDelete((XClass*)paths);
    if (match >= 0) {
        XAbstractItemView_setCurrentIndex((XAbstractItemView*)nav,
                                          match, 0);
    } else {
        XAbstractItemView_setCurrentIndex((XAbstractItemView*)nav, -1, -1);
        XAbstractItemView_clearSelection((XAbstractItemView*)nav);
    }
    XWidget_update((XWidget*)nav);
}

/* ---------- 槽与视图刷新 ---------- */

static void xff_acceptSlot(XObject* receiver, XVarList* args);
static void xff_rejectSlot(XObject* receiver, XVarList* args);

/** @brief 行 0 上级目录行文本（xff_refresh 装载与 ExistingFiles 多选
 *  确认的跳过判定共用同一常量，防文案漂移两处脱节）。 */
#define XFF_UPDIR_ROW_TEXT ".. (上级目录)"

/** @brief 文件列表追加一行三列（条目所有权转移给树；装载失败自删）。
 *  列序：0 名称 / 1 大小 / 2 类型（Win10 详情视图）。 */
static void xff_addTreeRow(XTreeWidget* view, const char* name,
                           const char* size, const char* type)
{
    XTreeWidgetItem* item;
    if (!view || !name) return;
    item = XTreeWidgetItem_create_2(name, NULL);
    if (!item) return;
    XTreeWidgetItem_setTextAt_2(item, 1, size ? size : "");
    XTreeWidgetItem_setTextAt_2(item, 2, type ? type : "");
    if (!XTreeWidget_addTopLevelItem(view, item))
        XTreeWidgetItem_delete(item);
}

/** @brief 通过搜索过滤的条目个数（与 xff_nthAccepted 同一次序口径）。 */
static int64_t xff_countAccepted(const XStringList* names)
{
    int64_t i, n, seen = 0;
    if (!names) return 0;
    n = XStringList_size_base((const XContainer*)names);
    for (i = 0; i < n; ++i) {
        const XString* item = (const XString*)(const void*)
            XStringList_at_base(names, i);
        if (item && xff_searchAccept(XString_toUtf8(item))) ++seen;
    }
    return seen;
}

/** @brief 第 nth 个通过搜索过滤的条目副本（无则 NULL）。双击槽与
 *  xff_refresh 装载共用「已接受条目序」映射，搜索过滤下行号不脱节。
 *  order 为显示序映射（xff_listDir 产出；NULL=按源序走，
 *  大小/类型列序由 XDir 源旗标承载、源序即显示序）——激活命中与
 *  排序后的显示行严格一致。 */
static XString* xff_nthAccepted(const XStringList* names, int64_t nth,
                                const int64_t* order, int64_t orderN)
{
    int64_t i, n, seen = 0;
    if (!names || nth < 0) return NULL;
    n = XStringList_size_base((const XContainer*)names);
    for (i = 0; i < n; ++i) {
        int64_t src = (order && i < orderN) ? order[i] : i;
        XString* item = (XString*)(void*)XStringList_at_base(names, src);
        if (!item) continue;
        if (!xff_searchAccept(XString_toUtf8(item))) continue;
        if (seen == nth) return XString_create_copy(item);
        ++seen;
    }
    return NULL;
}

/** @brief 按当前目录/过滤器/搜索前缀/表头排序态重填文件列表树（W10b-3
 *  多列详情视图：行 0 固定 ".. (上级目录)"——修复裸 ".." 歧义，随后
 *  目录行、文件行，各带 大小/类型 列；双击命中按同一确定性次序解析，
 *  行号不依赖文案；搜索前缀过滤只作用于目录/文件行（行 0 恒显示））。
 *  排序（W10 表头段点击）：装载序由 xff_listDir 输出的显示序映射承载
 *  （名称列=ASCII 大小写折叠稳定序、大小列=原始字节值数值稳定序、
 *  类型列=XDir_Type 源旗标序恒等）——装载遍历按映射取源下标，大小/
 *  类型平行表同下标随动，行映射不脱节。目录恒在文件前（两表分段
 *  装载）。 */
/* ---------- 列表滚动状态确定性同步（D 路：滚轮即响应+滚动条按需出现） ----------
 * XTreeWidget 的滚动范围与 AsNeeded 可见性历来只在自身 paintEvent 内
 * 经 XAbstractScrollArea_setContentSize 上报（XTreeWidget.c
 * VXTreeWidget_paintEvent「滚动范围维护」段）：目录填充完成到下一帧
 * 绘制之间滚动条 maximum 恒 0——这一窗口内滚轮步进被 setValue 钳位成
 * 零位移，视觉即「任何点位任何次数零响应」；且首帧绘制若被延迟（无
 * 窗口管理器的 Xvfb 裸会话、GPU 呈现背压、遮挡重建等），该窗口可拉
 * 长到秒级，291 项长列表同帧不出现滚动条。对话框侧在每次填充完成后
 * 立即用公共 API 上报内容尺寸，把「可滚/滚动条按需出现」从绘制时机
 * 解耦成填充时机——对标 Qt QFileDialog：QTreeView::updateGeometries
 * 在模型重置后即同步滚动条范围与可见性（qtreeview.cpp:2911 一族），
 * 列表装配完成即可滚，不依赖下一帧 paint。
 * 同时滚动值归零：Qt 模型 reset 后垂直滚动条回顶（layout/reset 口径
 * setValue(0)）。此前换目录继承上一目录滚动偏移，长→短目录时首屏行
 * 错位甚至整屏留白（活体实证：/tmp 滚到中段后进 /tmp/dwroot，首屏
 * 从 f029 起，行 0 ".." 不可见）。 */

/** @brief 填充后同步文件列表滚动状态：内容尺寸上报（驱动 xasa_
 *  updateScrollBars 的 AsNeeded 可见性与范围）+ 滚动值归零（模型重置
 *  回顶）。行高取 XTreeView_rowHeight 公共查询（构造缺省 24，与
 *  xtw_effectiveRowHeight 同源）；表头带高沿用 XFF_TREE_HEADER_H（=
 *  XTreeWidget 自绘表头带 XTW_HEADER_H，paintEvent 同一常量镜像）；
 *  内容宽=控件宽（与 paintEvent 上报口径一致）。 */
static void xff_syncViewScroll(XTreeWidget* view)
{
    XAbstractScrollArea* area;
    XScrollBar* vbar;
    int rows;
    int rowH;
    int contentH;
    if (!view) return;
    area = (XAbstractScrollArea*)&view->m_base.m_base;
    rows = XTreeWidget_topLevelItemCount(view);
    rowH = XTreeView_rowHeight(&view->m_base);
    if (rowH <= 0) rowH = 24;
    contentH = (rows > 0 ? XFF_TREE_HEADER_H : 0) + rows * rowH;
    XAbstractScrollArea_setContentSize(area,
                                       XWidget_width((XWidget*)view),
                                       contentH);
    vbar = XAbstractScrollArea_verticalScrollBar(area);
    if (vbar && XScrollBar_value(vbar) != 0)
        XScrollBar_setValue(vbar, 0);
}

/* ==================== List/Detail 双视图（B3 filedlg） ====================
 * 对标 Qt QFileDialog 的 widgets 双视图结构（qfiledialog.cpp：
 * - qFileDialogUi->stackedWidget 双页（qfiledialog.ui:180-236）：page
 *   184-209 载 QFileDialogListView、page_2 210-235 载 QFileDialogTreeView；
 * - QFileDialogListView::setFileDialogPrivate（:4087-4098：SelectRows +
 *   Wrapping(true) + ResizeMode(Adjust) + ListMode 单列图标+文本）；
 * - QFileDialogTreeView::setFileDialogPrivate（:4120-4135：SelectRows +
 *   rootIsDecorated(false) + 排序 + ElideMiddle 多列）；
 * - showListView/showDetailsView（:3480-3498）：切页即 hide/show +
 *   setCurrentWidget，**不重建模型/不重列目录**；
 * - 选择模型两视图共享（:3075 `treeView->setSelectionModel(
 *   listView->selectionModel())`）。
 * 本库口径：两视图各持自己的选择模型——〔2026-11-27 view-base 权属整改后
 * 原因收窄〕`XAbstractItemView_setSelectionModel` 对入参**只借用、不删**
 * （Qt 口径），共享本身不再被所有权挡住；挡住的仍是**绑定**：一个选择模型
 * 只能绑一个 item model（`XItemSelectionModel_setModel` 换绑即清选区/当前），
 * 而本库树视图与列表视图底部是两份不同的模型（XTreeWidget 条目树 /
 * XListView 平铺模型，与 Qt 两视图共享同一 QFileSystemModel 不同）⇒ 基类
 * 「模型不符拒收」会把同一实例的第二次挂载拒掉。切页时因此按**条目路径**
 * 在源/目标视图间重建选中集合（多选同量），语义等价于 Qt 的共享选择模型
 * 「切页不丢选择」；目录/过滤器刷新由 xff_refresh 一次产出两视图同序同名的
 * 行（同 Qt 两视图共享同一 QFileSystemModel）。 */

/** @brief 双视图容器借用查询（XStackedWidget；未装配返回 NULL）。 */
static XStackedWidget* xff_stackOf(const XFileDialog* dlg)
{
    if (!dlg) return NULL;
    return (XStackedWidget*)xff_childByName(&((XFileDialog*)dlg)->m_base,
                                            XFF_NAME_VIEWSTACK);
}

/** @brief List 视图借用查询（XListView；未装配返回 NULL）。 */
static XListView* xff_listViewOf(const XFileDialog* dlg)
{
    if (!dlg) return NULL;
    return (XListView*)xff_childByName(&((XFileDialog*)dlg)->m_base,
                                       XFF_NAME_LISTVIEW);
}

/** @brief 当前页对应的文件视图（Detail=树 / List=列表；未装配回落树）。
 *  @details 所有「读当前选中/当前行/回填名称」的入口统一经此取视图，
 *  保证两视图行为一致（同 Qt 的 currentView() 口径：qfiledialog.cpp:
 *  3358 附近按 viewMode 取 listView/treeView）。 */
static XAbstractItemView* xff_activeView(const XFileDialog* dlg)
{
    XStackedWidget* stack;
    if (!dlg) return NULL;
    stack = xff_stackOf(dlg);
    if (stack && XStackedWidget_currentIndex(stack) == 0) {
        XListView* list = xff_listViewOf(dlg);
        if (list) return (XAbstractItemView*)list;
    }
    return (XAbstractItemView*)xff_viewOf(dlg);
}

/** @brief 视图行数（树=顶层条目数；列表=模型行数）。 */
static int xff_viewRowCount(const XFileDialog* dlg,
                            const XAbstractItemView* view)
{
    if (!view) return 0;
    if ((const XAbstractItemView*)xff_listViewOf(dlg) == view) {
        const XAbstractItemModel* model = XAbstractItemView_model(
            (XAbstractItemView*)view);
        return model ? XAbstractItemModel_rowCount(model) : 0;
    }
    if ((const XAbstractItemView*)xff_viewOf(dlg) == view)
        return XTreeWidget_topLevelItemCount((const XTreeWidget*)view);
    return 0;
}

/** @brief 视图第 row 行的条目名（列 0；借用指针，越界 NULL）。 */
static const char* xff_viewRowName(const XFileDialog* dlg,
                                   const XAbstractItemView* view, int row)
{
    if (!view || row < 0) return NULL;
    if ((const XAbstractItemView*)xff_listViewOf(dlg) == view) {
        const XAbstractItemModel* model = XAbstractItemView_model(
            (XAbstractItemView*)view);
        return model ? XAbstractItemModel_data_2(model, row, 0) : NULL;
    }
    if ((const XAbstractItemView*)xff_viewOf(dlg) == view) {
        XTreeWidgetItem* item =
            XTreeWidget_topLevelItem((const XTreeWidget*)view, row);
        return item ? XTreeWidgetItem_textAt_2(item, 0) : NULL;
    }
    return NULL;
}

/* 树的选中行收集实现定义在后（激活/结算区），此处前置声明供本函数
 * 与 xff_collectSelectedRowsOf 双向复用（定义见「收集文件列表树的
 * 全部选中行号」段）。 */
static int xff_collectSelectedRows(const XTreeWidget* view, int** outRows);

/** @brief 收集视图全部选中行号（树走 XTreeWidget_selectedItems，列表
 *  按选择模型逐行判定）。输出数组调用方 XFree_System 释放。 */
static int xff_collectSelectedRowsOf(const XFileDialog* dlg,
                                     const XAbstractItemView* view,
                                     int** outRows)
{
    int* buf;
    int n = 0;
    int i;
    int count;
    if (outRows) *outRows = NULL;
    if (!view) return 0;
    if ((const XAbstractItemView*)xff_listViewOf(dlg) == view) {
        XItemSelectionModel* sm = XAbstractItemView_selectionModel(
            (XAbstractItemView*)view);
        count = xff_viewRowCount(dlg, view);
        if (!sm || count <= 0) return 0;
        buf = (int*)XMemory_malloc(sizeof(int) * (size_t)count,
                                   XCLASS_DEFAULT_MEMORY_TYPE);
        if (!buf) return 0;
        for (i = 0; i < count; ++i) {
            if (XItemSelectionModel_isSelected(sm, i, 0))
                buf[n++] = i;
        }
        if (n <= 0 || !outRows) {
            XFree_System(buf);
            return 0;
        }
        *outRows = buf;
        return n;
    }
    return xff_collectSelectedRows((const XTreeWidget*)view, outRows);
}

/** @brief 切页时把源视图的选中集合按**条目名**同步到目标视图（多选同
 *  量；当前行按位置同口径同步但不动选区）。
 *  @details Qt 两视图共享同一 selectionModel（qfiledialog.cpp:3075）⇒
 *  切页选择自然一致；本库选择模型与视图模型一对一（选择模型只能绑一个
 *  item model，第二个视图挂同一实例会被基类「模型不符拒收」拒掉——
 *  〔2026-11-27 view-base〕入参只借用、不删，但绑定仍是一对一），故在切页
 *  瞬间按条目名重建目标视图的选中集合。两视图行序由 xff_refresh 单次产出
 *  保证同名同序，按名匹配不依赖行号巧合；目标视图无同名行（目录刚变）时
 *  该项跳过。 */
static void xff_syncSelectionBetween(XFileDialog* dlg,
                                     XAbstractItemView* from,
                                     XAbstractItemView* to)
{
    XItemSelectionModel* sm;
    int* rows = NULL;
    int* targets = NULL;
    int* cols = NULL;
    int n;
    int nTo;
    int i;
    int j;
    int k = 0;
    int curRow;
    if (!dlg || !to) return;
    n = xff_collectSelectedRowsOf(dlg, from, &rows);
    nTo = xff_viewRowCount(dlg, to);
    sm = XAbstractItemView_selectionModel(to);
    if (!sm) {
        if (rows) XFree_System(rows);
        return;
    }
    if (n > 0 && nTo > 0) {
        targets = (int*)XMemory_malloc(sizeof(int) * (size_t)n,
                                       XCLASS_DEFAULT_MEMORY_TYPE);
        cols = (int*)XMemory_malloc(sizeof(int) * (size_t)n,
                                    XCLASS_DEFAULT_MEMORY_TYPE);
        if (targets && cols) {
            for (i = 0; i < n; ++i) {
                const char* name = xff_viewRowName(dlg, from, rows[i]);
                if (!name) continue;
                for (j = 0; j < nTo; ++j) {
                    const char* tn = xff_viewRowName(dlg, to, j);
                    if (tn && XStrcmp(tn, name) == 0) {
                        targets[k] = j;
                        cols[k] = 0;
                        ++k;
                        break;
                    }
                }
            }
        }
        if (targets && cols && k > 0)
            (void)XItemSelectionModel_rebuildSelection(sm, targets, cols, k);
        else
            (void)XItemSelectionModel_clearSelection(sm);
        if (targets) XFree_System(targets);
        if (cols) XFree_System(cols);
    } else {
        (void)XItemSelectionModel_clearSelection(sm);
    }
    if (rows) XFree_System(rows);
    /* 当前行同口径落位：必须走**视图级**当前行入口（NoUpdate 只设
     * current、不碰刚重建的选区）。键盘 Return 的激活行与方向键起点读
     * 的是视图自身 m_currentRow（XAbstractItemView.c 键盘槽），只调
     * XItemSelectionModel_setCurrentIndex 会让选择模型 current 与视图
     * current 分叉 ⇒ 切页后回车激活错误行/无动作
     * （XAbstractItemView_setCurrentIndex_2 为公开承载，
     * 见 Src/XGui/Widget/XAbstractItemView.h）。源视图无当前行时清除目标
     * 当前行，避免残留旧行。 */
    curRow = from ? XAbstractItemView_currentRow(from) : -1;
    if (curRow >= 0 && nTo > 0) {
        const char* name = xff_viewRowName(dlg, from, curRow);
        int mapped = -1;
        if (name) {
            for (j = 0; j < nTo; ++j) {
                const char* tn = xff_viewRowName(dlg, to, j);
                if (tn && XStrcmp(tn, name) == 0) {
                    mapped = j;
                    break;
                }
            }
        }
        XAbstractItemView_setCurrentIndex_2(
            to, mapped, mapped >= 0 ? 0 : -1,
            XItemSelectionModelSelectionFlag_NoUpdate);
    } else {
        XAbstractItemView_setCurrentIndex_2(
            to, -1, -1, XItemSelectionModelSelectionFlag_NoUpdate);
    }
}

/** @brief 按 m_viewMode 切到对应页（对标 showListView/showDetailsView，
 *  qfiledialog.cpp:3480-3498）：只切页 + 同步选择，不重建目录。
 *  @details 页序同 qfiledialog.ui：0=List、1=Detail。切页前后选中集合
 *  按条目名互相同步（见 xff_syncSelectionBetween）。 */
static void xff_applyViewMode(XFileDialog* dlg)
{
    XStackedWidget* stack;
    int target;
    int old;
    if (!dlg) return;
    stack = xff_stackOf(dlg);
    if (!stack) return;
    /* 两页齐备才切：任一视图创建失败（内存/裁剪）时保持现页，
     * viewMode() 同步回落到选项值（见 XFileDialog_viewMode）。 */
    if (XStackedWidget_count(stack) != 2) return;
    target = (dlg->m_viewMode == XFileDialogViewMode_List) ? 0 : 1;
    old = XStackedWidget_currentIndex(stack);
    if (old == target) return;
    if (old >= 0 && target >= 0) {
        XAbstractItemView* from =
            (old == 0) ? (XAbstractItemView*)xff_listViewOf(dlg)
                       : (XAbstractItemView*)xff_viewOf(dlg);
        XAbstractItemView* to =
            (target == 0) ? (XAbstractItemView*)xff_listViewOf(dlg)
                          : (XAbstractItemView*)xff_viewOf(dlg);
        xff_syncSelectionBetween(dlg, from, to);
    }
    XStackedWidget_setCurrentIndex(stack, target);
}

/* ---- [iconProvider] 条目装饰：provider 优先，空图标回落 XStyle ---- */

/** @brief provider 产物 XIcon → 16x16 装饰 XImage（新堆对象；失败 NULL）。
 *  @details 复用 xff_makeStandardIcon 的「栈临时 + XClassCopy」口径（不把
 *  堆对象喂给 XPixmap_toImage，见其注记）。XIcon_pixmap 按请求尺寸取图
 *  （缩放/取最接近条目，Qt QIcon::pixmap 同款）⇒ 结果尺寸恒 16×16，
 *  内容由 provider 决定。 */
static XImage* xff_imageFromProviderIcon(const XIcon* icon)
{
    XPixmap pixmap;
    XImage tmp;
    XImage* image;
    if (!icon || XIcon_isNull(icon)) return NULL;
    XIcon_pixmap(icon, 16, 16, XIconMode_Normal, XIconState_Off, &pixmap);
    if (XPixmap_isNull(&pixmap)) {
        XClassDeinit((XClass*)&pixmap);
        return NULL;
    }
    XImage_init(&tmp);
    XPixmap_toImage(&pixmap, &tmp);
    XClassDeinit((XClass*)&pixmap);
    if (XImage_isNull(&tmp)) {
        XClassDeinit((XClass*)&tmp);
        return NULL;
    }
    image = XImage_create();
    if (!image) {
        XClassDeinit((XClass*)&tmp);
        return NULL;
    }
    /* 数据按引用计数共享：copy 后 tmp 与 image 各持一份引用（同
     * xff_makeStandardIcon 的所有权口径）。 */
    XClassCopy((XClass*)image, (XClass*)&tmp);
    XClassDeinit((XClass*)&tmp);
    return image;
}

/** @brief 清空 provider 逐行装饰图缓存（释放每张 XImage，容器保留）。
 *  @note 只在 xff_fillListView 重建前调用——视图 role 表按借用持有旧图，
 *        此刻即将逐行覆写，无中间绘制。 */
static void xff_clearEntryIcons(XFileDialog* dlg)
{
    XVector* vec;
    int64_t i, n;
    if (!dlg || !dlg->m_entryIcons) return;
    vec = (XVector*)dlg->m_entryIcons;
    n = (int64_t)XContainer_size_base((const XContainer*)vec);
    for (i = 0; i < n; ++i) {
        XImage** slot = (XImage**)XVector_at_base(vec, i);
        if (slot && *slot) XClassDelete((XClass*)*slot);
    }
    XContainer_clear_base((XContainer*)vec);
}

/** @brief 接管一张 provider 装饰图（成功即归对话框所有；失败调用方释放）。 */
static bool xff_trackEntryIcon(XFileDialog* dlg, XImage* image)
{
    XVector* vec;
    if (!dlg || !image) return false;
    if (!dlg->m_entryIcons) {
        vec = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(XImage*),
                                false);
        if (!vec) return false;
        dlg->m_entryIcons = vec;
    }
    return XVector_push_back_1_base((XVector*)dlg->m_entryIcons, &image);
}

/** @brief 取一行的 provider 图标（空图标/失败返回 NULL，调用方回落
 *  XStyle）。
 *  @details 上行目录行不带文件信息（按 Folder/File 类别取），其余行按
 *  「当前目录 + 条目名」构造 XFileInfo 走 icon(const XFileInfo*)。对标
 *  Qt 的 QFileSystemModel::icon(index)：目录/文件都经 provider 的
 *  QFileInfo 分支取图（qfilesystemmodel.cpp 的 DecorationRole），
 *  缺省实现再按 root→Drive / dir→Folder / 其余→File 分类
 *  （QAbstractFileIconProvider 缺省实现）。
 *  @param name 条目显示名（上行目录行按类别取）。
 *  @param isDir 该行是否目录行。 */
static XImage* xff_providerEntryIcon(XFileDialog* dlg, const char* name,
                                     bool isDir)
{
    XIcon icon;
    XImage* image;
    if (!dlg || !dlg->m_iconProvider) return NULL;
    XIcon_init(&icon);
    if (!name || !name[0] || XStrcmp(name, XFF_UPDIR_ROW_TEXT) == 0) {
        XAbstractFileIconProvider_icon_base(
            dlg->m_iconProvider,
            isDir ? XAbstractFileIconProvider_Folder
                  : XAbstractFileIconProvider_File,
            &icon);
    } else {
        XFileInfo* info = NULL;
        XString* path = xff_joinPath(dlg->m_directory, name);
        if (path) {
            info = XFileInfo_create_2(path);
            XClassDelete((XClass*)path);
        }
        if (info) {
            XAbstractFileIconProvider_iconInfo_base(dlg->m_iconProvider, info,
                                                   &icon);
            XClassDelete((XClass*)info);
        } else {
            XAbstractFileIconProvider_icon_base(
                dlg->m_iconProvider,
                isDir ? XAbstractFileIconProvider_Folder
                      : XAbstractFileIconProvider_File,
                &icon);
        }
    }
    image = xff_imageFromProviderIcon(&icon);
    XClassDeinit((XClass*)&icon);
    return image;
}

/** @brief 由样式标准位图派生 16x16 条目装饰图（对标 QCommonStyle::
 *  standardPixmap 的 16x16 口径，qcommonstyle.cpp:5527-5560；provider
 *  为空图标时本函数即条目装饰的**回落**口径，见 xff_providerEntryIcon）。
 *  @details 【2026-11-18 B4 批框架根修后更新】该框架缺陷已根修：
 *  `XImage_init` 现按「虚表身份」判据**保留**已初始化对象的堆标志与内存
 *  方法（对标 `XPixmap_init` 的同款实现，XPixmap.c:252-272），不再整块
 *  清零 ⇒ 直接对堆 XImage 调 XPixmap_toImage 不再漏结构体（回归锁见
 *  Test/QtAlign/XImageConvertAlignTest.c 的
 *  XImageConvert.pixmapToImageRepeatedNoLeak：同一像素图转 100 次第二轮
 *  堆计数 +0）。本函数仍保留「栈临时 + XClassCopy」写法（行为不变、无
 *  额外风险），下述历史实测仅作取证留档——旧实现下：
 *  `XClassDeinit(out); XImage_init(out);` 以
 *  `XMemset(self, 0, sizeof(XImage))` 重建对象，会抹掉 XClass 头的
 *  **堆标志** ⇒ 之后 XClassDelete 只反初始化、不 free 结构体 ⇒ 每次调用
 *  净漏一个 XImage 结构体。实测（链接当时 build 库的独立探针
 *  /tmp/xfd_probe2/probe.c，20 次一圈、systemBytes 口径）：
 *    堆对象 + toImage + delete  = +800 字节（40/次 = sizeof(XImage)=32
 *                                            + 分配器开销）
 *    栈对象 + toImage + deinit  = 0
 *    栈转换 → XClassCopy 进堆对象 = 0
 *    仅堆对象建/删             = 0
 *  故本函数先转到**栈** XImage（临时），再用 XClassCopy 取一份堆所有权
 *  （XImage 数据按引用计数共享），全程不把堆对象喂给 XPixmap_toImage。
 *  同批已在交付 openNotes 登记该框架缺陷（Src/XGui/Graphics/XImage.c，
 *  非本域属主）。
 *  @return 新建堆 XImage（调用方 XClassDelete 释放；失败 NULL）。 */
static XImage* xff_makeStandardIcon(XFileDialog* dlg, int sp)
{
    XStyle* style;
    XPixmap* pixmap;
    XImage tmp;
    XImage* image;
    if (!dlg) return NULL;
    style = XWidget_style((const XWidget*)dlg);
    if (!style) return NULL;
    pixmap = XStyle_standardPixmap_base(style, sp, NULL,
                                        (const XWidget*)dlg);
    if (!pixmap) return NULL;
    XImage_init(&tmp);
    XPixmap_toImage(pixmap, &tmp);
    XClassDelete((XClass*)pixmap);
    if (XImage_isNull(&tmp)) {
        XClassDeinit((XClass*)&tmp);
        return NULL;
    }
    image = XImage_create();
    if (!image) {
        XClassDeinit((XClass*)&tmp);
        return NULL;
    }
    /* 数据按引用计数共享：copy 后 tmp 与 image 各持一份引用，tmp 反初始
     * 化把引用让给 image（不复制像素，无额外分配）。 */
    XClassCopy((XClass*)image, (XClass*)&tmp);
    XClassDeinit((XClass*)&tmp);
    return image;
}

/** @brief 用同一份行名序列重填 List 视图（单列图标+文本；对标
 *  QFileDialogListView 的 ListMode 单列，qfiledialog.ui:202 未定义任何
 *  列；图标经 DecorationRole 承载，与 Qt 的 QFileSystemModel 同位置）。
 *  @param names 显示序行名（与树行严格同序同名，含行 0 上级目录）。
 *  @param ndirRows 前若干行按目录/上级行取目录图标（其余取文件图标）。 */
static void xff_fillListView(XFileDialog* dlg, const XStringList* names,
                             int ndirRows)
{
    XListView* list;
    XAbstractItemModel* model;
    int64_t i;
    int64_t n;
    bool wasBlocked;
    if (!dlg || !names) return;
    list = xff_listViewOf(dlg);
    model = (XAbstractItemModel*)dlg->m_listModel;
    if (!list || !model) return;
    n = XStringList_size_base((const XContainer*)names);
    XAbstractItemModel_setDimension(model, (int)n, 1);
    /* [iconProvider] 上一轮 provider 逐行图先释放（容器保留）：视图 role
     * 表按借用持有旧图，本循环会逐行覆写，无中间绘制。未设 provider 时
     * 全程走两枚固定 XStyle 图（既有零分配口径）；缓存若因 provider 被
     * 撤销而残留，也在此释放（不再等析构帧）。 */
    if (dlg->m_entryIcons) xff_clearEntryIcons(dlg);
    /* [2026-12-06 死点根修] 逐行 setData ⇒ 逐行 dataChanged ⇒ List 视图
     * 每个 dataChanged 都置脏 + 全量重排一趟（xlv_dataChangedSlot 的
     * xlv_invalidateRows 置 m_layoutDirty，同槽基类路径 visualRect 即
     * xlv_ensureLayout 全趟逐行测宽）⇒ 装载成本 O(n²)。万级目录一次刷新
     * 要 ~2 分钟（现场宿主 /tmp 1.16 万条实锤：三条 XFileDialog 用例各
     * 123s，单用例直接撞 120s 门）。对标 Qt：QFileSystemModel 目录装载
     * 按**批**补 dataChanged（qfilesystemmodel.cpp insertFiles 每批一次
     * 区间 dataChanged + rowsInserted），不逐文件发。故装载期阻塞模型
     * 信号，收尾按 0..n-1 补**一次**区间 dataChanged——视图最后一次
     * 全量重排的终态与逐行版完全一致，每轮刷新的重排趟数 n → 1。
     * 注意：blockSignals 是布尔位（XObject.h:323-326），须先记旧值、
     * 收尾原样还原。setDimension 在阻塞**之前**调，结构信号（rowsInserted/
     * rowsRemoved）保持既有通路不变（空目录 n==0 时视图也照旧收到
     * rowsRemoved 置脏，不落「改了不兑现」）。 */
    wasBlocked = XObject_signalsBlocked((XObject*)model);
    XObject_blockSignals((XObject*)model, true);
    for (i = 0; i < n; ++i) {
        const XString* item = (const XString*)(const void*)
            XStringList_at_base((const XVector*)names, i);
        const void* deco;
        if (!item) continue;
        XAbstractItemModel_setData_2(model, (int)i, 0,
                                     XString_toUtf8(item));
        /* 装饰借用到视图 role 表：provider 图归对话框的 m_entryIcons 缓存
         * （逐行，生命周期覆盖视图，见 VXFileDialog_deinit）；
         * 无 provider / provider 返回空图标 ⇒ 回落两枚固定图（归对话框，
         * m_listIconDir/File，同一生命周期口径）。 */
        deco = (i < (int64_t)ndirRows) ? dlg->m_listIconDir
                                       : dlg->m_listIconFile;
        if (dlg->m_iconProvider) {
            XImage* owned = xff_providerEntryIcon(
                dlg, XString_toUtf8(item), i < (int64_t)ndirRows);
            if (owned) {
                if (xff_trackEntryIcon(dlg, owned))
                    deco = owned;
                else
                    XClassDelete((XClass*)owned); /* 接管失败：自行释放。 */
            }
        }
        XAbstractItemView_setItemDecoration((XAbstractItemView*)list,
                                            (int)i, 0, deco);
    }
    XObject_blockSignals((XObject*)model, wasBlocked);
    /* 批式收口：走公共信号入口 XAbstractItemModel_dataChanged_signal
     * （XAbstractItemModel.h:1562 五参数形状，内转 xaim_emitDataChanged
     * 同一发射点）——左上(0,0)~右下(n-1,0)，roles=Display|Edit=0x5 与
     * 逐格 setData 完全同参；视图两侧槽（xlv_dataChangedSlot 置脏 + 基类
     * dataChanged 窄化重绘/全量重排）各跑一趟，逐行语义的终态不变。
     * n==0 无单元格变化，不补发。 */
    if (n > 0)
        XAbstractItemModel_dataChanged_signal(model, 0, 0, (int)n - 1, 0, 0x5);
    XWidget_update((XWidget*)list);
}

/** @brief 按当前目录/过滤/搜索前缀重建文件列表（.." 行恒在；排序映射
 *  装载；完成后立即同步滚动状态，见 xff_syncViewScroll）。
 *  @details [B3 filedlg] 同一遍装载同时产出 List 视图的行（同序同名，
 *  对标 Qt 两视图共享同一 QFileSystemModel）：树列 0 条目名逐行收集到
 *  rowNames，装载结束交 xff_fillListView 一次性写入 List 模型（条目装饰
 *  缺口见 xff_fillListView 注记）；ndirRows = 行 0（上级目录）+ 通过
 *  搜索过滤的目录行数。 */
static void xff_refresh(XFileDialog* dlg)
{
    XTreeWidget* view;
    XStringList* patterns;
    XStringList* dirs = NULL;
    XStringList* files = NULL;
    XStringList* sizes = NULL;
    XStringList* types = NULL;
    XStringList* rowNames = NULL;
    bool dirsOnly;
    XAbstractItemModel* bridge;   /* 树桥模型（视图 model），批式收口用。 */
    bool wasBlockedTree;
    int64_t i, nd, nf;
    int64_t ndAccepted = 0;
    int64_t* orderD = NULL;
    int64_t* orderF = NULL;
    if (!dlg) return;
    view = (XTreeWidget*)xff_childByName(&dlg->m_base, XFF_NAME_VIEW);
    if (!view) return;
    rowNames = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!rowNames) return;
    patterns = dlg->m_selectedNameFilter
        ? xff_filterPatterns(dlg->m_selectedNameFilter) : NULL;
    dirsOnly = (dlg->m_options & (XFileDialogOptions)XFileDialog_ShowDirsOnly)
               ? true : false;
    xff_listDir(dlg, dlg->m_directory, patterns, dirsOnly, &dirs, &files,
                &sizes, &types, &orderD, &orderF);
    XClassDelete((XClass*)patterns);
    if (!dirs || !files || !sizes || !types) {
        XClassDelete((XClass*)rowNames);
        if (dirs) XClassDelete((XClass*)dirs);
        if (files) XClassDelete((XClass*)files);
        if (sizes) XClassDelete((XClass*)sizes);
        if (types) XClassDelete((XClass*)types);
        if (orderD) XFree_System(orderD);
        if (orderF) XFree_System(orderF);
        return;
    }
    nd = XStringList_size_base((const XContainer*)dirs);
    nf = XStringList_size_base((const XContainer*)files);
    XTreeWidget_clear(view);
    /* [2026-12-06 死点根修②] 树侧同源 O(n²)：xtw_bridgeSyncAppendedRow
     * （XTreeWidget.c:222-241）每追加一行对桥模型逐列 setData ⇒ 每行一次
     * dataChanged ⇒ 基类 dataChanged 槽 visualRect 两角 ⇒ xtw_topRowY 从
     * 行 0 走累计高（XTreeWidget.c:1288-1300 线性走）⇒ 追加 N 行仍是
     * O(n²)（/tmp 1.16 万条实测一轮刷新 ~24s）。修法与 List 侧同款：装载
     * 期阻塞**桥模型**（即视图 model，XTreeWidget.c:1689-1692 自建自持）
     * 信号，收尾补一次整表区间 dataChanged——行/列维与单元格由
     * setDimension/setData 照常写入（信号抑制不拦写入），终态与逐行版
     * 一致；写入回查槽 xtw_modelDataChangedSlot（XTreeWidget.c:505）对
     * 区间信号只取首格且同值早退，无回环。 */
    bridge = XAbstractItemView_model((const XAbstractItemView*)view);
    wasBlockedTree = bridge ? XObject_signalsBlocked((XObject*)bridge) : false;
    if (bridge) XObject_blockSignals((XObject*)bridge, true);
    /* 行 0：上级目录（不参与搜索过滤，恒显示；大小列留空）。 */
    xff_addTreeRow(view, XFF_UPDIR_ROW_TEXT, "", "文件夹");
    XStringList_push_back_utf8(rowNames, XFF_UPDIR_ROW_TEXT);
    for (i = 0; i < nd; ++i) {
        int64_t src = orderD ? orderD[i] : i;
        XString* item = (XString*)(void*)XStringList_at_base(dirs, src);
        XString* sz = (XString*)(void*)XStringList_at_base(sizes, src);
        XString* tp = (XString*)(void*)XStringList_at_base(types, src);
        if (!item || !xff_searchAccept(XString_toUtf8(item)))
            continue;
        xff_addTreeRow(view, XString_toUtf8(item),
                       sz ? XString_toUtf8(sz) : "",
                       tp ? XString_toUtf8(tp) : "");
        XStringList_push_back_utf8(rowNames, XString_toUtf8(item));
        ++ndAccepted;
    }
    for (i = 0; i < nf; ++i) {
        int64_t src = orderF ? orderF[i] : i;
        XString* item = (XString*)(void*)XStringList_at_base(files, src);
        XString* sz =
            (XString*)(void*)XStringList_at_base(sizes, nd + src);
        XString* tp =
            (XString*)(void*)XStringList_at_base(types, nd + src);
        if (!item || !xff_searchAccept(XString_toUtf8(item))) continue;
        xff_addTreeRow(view, XString_toUtf8(item),
                       sz ? XString_toUtf8(sz) : "",
                       tp ? XString_toUtf8(tp) : "");
        XStringList_push_back_utf8(rowNames, XString_toUtf8(item));
    }
    if (bridge) XObject_blockSignals((XObject*)bridge, wasBlockedTree);
    if (bridge) {
        int rows = XTreeWidget_topLevelItemCount(view);
        int cols = XTreeWidget_columnCount(view);
        if (rows > 0 && cols > 0)
            XAbstractItemModel_dataChanged_signal(
                bridge, 0, 0, rows - 1, cols - 1, 0x5);
    }
    if (orderD) XFree_System(orderD);
    if (orderF) XFree_System(orderF);
    XClassDelete((XClass*)dirs);
    XClassDelete((XClass*)files);
    XClassDelete((XClass*)sizes);
    XClassDelete((XClass*)types);
    /* List 视图同源重填（同序同名；行 0 上级目录计入目录行）。 */
    xff_fillListView(dlg, rowNames, (int)(ndAccepted + 1));
    XClassDelete((XClass*)rowNames);
    /* 填充完成即同步滚动状态（D 路根修：可滚性与滚动条按需出现不再
     * 依赖下一帧 paint；换目录滚动值回顶见 xff_syncViewScroll）。 */
    xff_syncViewScroll(view);
}

/** @brief 目录显示名（basename；根目录等无 basename 时回退全路径）。
 *  目录模式底部「文件夹:」只读框的回显文本（Win10 选文件夹口径：
 *  底部显示所选/当前文件夹名）。buf 恒以 '\0' 起步，无目录时为空串。 */
static void xff_dirDisplayName(const XString* dir, char* buf, size_t cap)
{
    const char* s;
    const char* base;
    if (!buf || cap == 0) return;
    buf[0] = '\0';
    if (!dir || !(s = XString_toUtf8(dir)) || !s[0]) return;
    base = XStrrchr(s, '/');
    base = base ? base + 1 : s;
    if (!base[0]) base = s; /* 根目录 "/" 无 basename：回退全路径。 */
    XSnprintf(buf, cap, "%s", base);
}

/** @brief 目录模式底部「文件夹:」只读框同步为当前目录显示名。
 *  换目录（双击进入/上级/后退/地址下拉/导航窗格）后回填，消除
 *  「点选残留名」跨目录误选；文件模式不动（文件名框语义不变）。 */
static void xff_syncDirBox(XFileDialog* dlg)
{
    XLineEdit* edit;
    char buf[256];
    if (!dlg || dlg->m_fileMode != XFileDialog_Directory) return;
    edit = (XLineEdit*)xff_childByName(&dlg->m_base, XFF_NAME_NAMEEDIT);
    if (!edit) return;
    xff_dirDisplayName(dlg->m_directory, buf, sizeof(buf));
    if (buf[0]) XLineEdit_setText(edit, buf);
}

/* ---------- [实例路径属性兑现 2026-11-17] 已装配控件树同步助手 ----------
 * 背景（矩阵 XFileDialog 族「实例控件树」旧缺口栏与 setVisible 行——B2 批已在
 * 矩阵就地翻正）：P3-37 起实例首显经
 * xff_buildInto 建树；但 setDirectory/setNameFilter(s)/selectNameFilter/
 * setHistory/setSidebarUrls/setLabelText/setFileMode 此前只在装配时被读取
 * ⇒ 建树后调用这些 setter 是「改了不兑现」（列表/下拉/按钮停在旧态）。
 * Qt 非原生路径的对应实现：setDirectory → model->setRootPath
 * （qfiledialog.cpp:923-958）、setNameFilters → fileTypeCombo 重建 +
 * useNameFilter(0)（:1415-1438，useNameFilter(0) 在 :1437）、
 * selectNameFilter → combo 选中(:1472) + useNameFilter(:1473)
 * （:1455-1475）、setSidebarUrls → sidebar->setUrls（:401-406）、
 * setLabelText → setLabelTextControl（setLabelText :2001-2006，
 * control :1967-1995）、setFileMode → 选择模式(:1696-1702)/标签与按钮
 * 文案(:1711-1712)（:1686-1714）。以下助手为两条装配
 * 路径（静态便捷与实例 show）共用的单一实现；调用方负责判 m_ffBuilt
 * （buildInto 装配期也要用，故助手自身不判）。 */

/** @brief 文件名/文件夹标签文案：显式 FileName 标签优先，否则按模式取
 *  Win10 缺省（qfiledialog.cpp:1696-1702 同款模式分支）。返回借用串。 */
static const char* xff_nameLabelText(const XFileDialog* dlg)
{
    XString* lt;
    const char* utf8;
    if (!dlg) return "文件名(N):";
    lt = dlg->m_labelTexts[XFileDialogDialogLabel_FileName];
    utf8 = lt ? XString_toUtf8(lt) : NULL;
    if (utf8 && utf8[0]) return utf8;
    return (dlg->m_fileMode == XFileDialog_Directory) ? "文件夹:"
                                                      : "文件名(N):";
}

/** @brief 文件类型标签文案：显式 FileType 标签优先，否则缺省。返回借用串。 */
static const char* xff_typeLabelText(const XFileDialog* dlg)
{
    XString* lt;
    const char* utf8;
    if (!dlg) return "文件类型(T):";
    lt = dlg->m_labelTexts[XFileDialogDialogLabel_FileType];
    utf8 = lt ? XString_toUtf8(lt) : NULL;
    if (utf8 && utf8[0]) return utf8;
    return "文件类型(T):";
}

/** @brief 确定按钮文案：显式 Accept 标签优先，否则按模式取 Win10 口径
 *  （目录模式「选择文件夹」，其余「确定」）。返回借用串。 */
static const char* xff_acceptLabelText(const XFileDialog* dlg)
{
    XString* lt;
    const char* utf8;
    if (!dlg) return "确定";
    lt = dlg->m_labelTexts[XFileDialogDialogLabel_Accept];
    utf8 = lt ? XString_toUtf8(lt) : NULL;
    if (utf8 && utf8[0]) return utf8;
    return (dlg->m_fileMode == XFileDialog_Directory) ? "选择文件夹"
                                                      : "确定";
}

/** @brief 取消按钮文案：显式 Reject 标签优先，否则「取消」。返回借用串。 */
static const char* xff_rejectLabelText(const XFileDialog* dlg)
{
    XString* lt;
    const char* utf8;
    if (!dlg) return "取消";
    lt = dlg->m_labelTexts[XFileDialogDialogLabel_Reject];
    utf8 = lt ? XString_toUtf8(lt) : NULL;
    if (utf8 && utf8[0]) return utf8;
    return "取消";
}

/** @brief 过滤器下拉显示文本（[Options 消费 2026-11-26]
 *         HideNameFilterDetails 的显示面兑现）。
 *  @details 对标 Qt `QFileDialog::setNameFilters`/`selectNameFilter` 的
 *           `testOption(HideNameFilterDetails)` 分支（qfiledialog.cpp:
 *           1432/1464-1468）：显示文本经 `qt_strip_filters` 去掉 "(...)"
 *           细节，只留过滤器描述；无括号/描述为空时回落原文（Qt 对无描述
 *           过滤器保留原串）。**存储与回报仍是完整过滤器原文**
 *           （`m_selectedNameFilter`/`m_nameFilters` 不动，同 Qt
 *           selectedNameFilter 在 :1488-1495 返回 options 里的全串）。
 *  @param dlg 目标对话框（选项位读取）。
 *  @param filter 名称过滤器（完整串）。
 *  @param buf 描述文本缓冲（选项命中时使用）。
 *  @param cap 缓冲容量。
 *  @return 显示文本（借用 filter 原文或 buf；filter 无效返回 NULL）。
 */
static const char* xff_filterDisplayText(const XFileDialog* dlg,
                                         const XString* filter, char* buf,
                                         size_t cap)
{
    const char* s;
    const char* lparen;
    size_t n;
    if (!filter) return NULL;
    s = XString_toUtf8(filter);
    if (!s) return NULL;
    if (!dlg ||
        !XFileDialog_testOption(dlg, XFileDialog_HideNameFilterDetails))
        return s;
    lparen = XStrchr(s, '(');
    if (!lparen) return s;
    n = (size_t)(lparen - s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t'))
        --n;
    if (n == 0) return s; /* 无描述（"(*.txt)"）：不产生空条目。 */
    if (cap == 0) return s;
    if (n >= cap) n = cap - 1;
    XSnprintf(buf, cap, "%.*s", (int)n, s);
    return buf;
}

/** @brief 过滤器在 m_nameFilters 中的源下标（无列表/未命中返回 -1）。
 *  @details HideNameFilterDetails 下 combo 显示文本是去细节的描述串，
 *           不能按显示文本反查；此入口按**完整过滤器原文**逐项比较
 *           （对标 Qt `useNameFilter(index)` 直接取
 *           `options->nameFilters().at(index)`，qfiledialog.cpp:3827-3836）。 */
static int xff_filterListIndex(const XFileDialog* dlg, const XString* filter)
{
    int64_t i, n;
    if (!dlg || !dlg->m_nameFilters || !filter) return -1;
    n = XStringList_size_base((const XContainer*)dlg->m_nameFilters);
    for (i = 0; i < n; ++i) {
        const XString* f = (const XString*)(const void*)XStringList_at_base(
            (const XVector*)dlg->m_nameFilters, i);
        if (f && XString_compare(f, filter) == 0)
            return (int)i;
    }
    return -1;
}

/** @brief 重建过滤器下拉条目（不刷新文件列表；buildInto 装配期与
 *  setNameFilter(s) 运行期共用）。选中项按 m_selectedNameFilter 命中，
 *  未命中回落 -1（Qt fileTypeCombo 空列表的 currentIndex 口径）。
 *  [Options 消费 2026-11-26] 条目显示文本经 xff_filterDisplayText 消费
 *  HideNameFilterDetails；选中定位先按**源列表下标**（显示文本被去细节
 *  后 findText 不能反查），再兜底按显示文本 findText。 */
static void xff_rebuildFilterComboItems(XFileDialog* dlg)
{
    XComboBox* combo;
    int64_t i, n;
    if (!dlg) return;
    combo = (XComboBox*)xff_childByName(&dlg->m_base, XFF_NAME_FILTERCOMBO);
    if (!combo) return;
    XComboBox_clear(combo);
    if (dlg->m_nameFilters) {
        n = XStringList_size_base((const XContainer*)dlg->m_nameFilters);
        for (i = 0; i < n; ++i) {
            XString* f = (XString*)(void*)XStringList_at_base(
                (const XVector*)dlg->m_nameFilters, i);
            if (f) {
                char dbuf[256];
                const char* shown =
                    xff_filterDisplayText(dlg, f, dbuf, sizeof(dbuf));
                if (shown) XComboBox_insertItem_2(combo, (int)i, shown);
            }
        }
    }
    if (dlg->m_selectedNameFilter) {
        const char* sel = XString_toUtf8(dlg->m_selectedNameFilter);
        if (sel && sel[0]) {
            int idx = xff_filterListIndex(dlg, dlg->m_selectedNameFilter);
            if (idx < 0) idx = XComboBox_findText_2(combo, sel);
            XComboBox_setCurrentIndex(combo, idx);
            return;
        }
    }
    XComboBox_setCurrentIndex(combo, -1);
}

/** @brief 过滤器 setter 的实例路径兑现：可选重建下拉条目 + 同步选中 +
 *  重列文件（Qt setNameFilters(:1415-1438)/selectNameFilter(:1455-1475)
 *  的 useNameFilter 效果）。过滤器行未装配（装配前列表被清空）时
 *  仅重列文件——列表过滤态仍然生效。 */
static void xff_refreshFilterUi(XFileDialog* dlg, bool rebuildItems)
{
    XComboBox* combo;
    if (!dlg) return;
    combo = (XComboBox*)xff_childByName(&dlg->m_base, XFF_NAME_FILTERCOMBO);
    if (combo) {
        if (rebuildItems) {
            xff_rebuildFilterComboItems(dlg);
        } else if (dlg->m_selectedNameFilter) {
            const char* sel = XString_toUtf8(dlg->m_selectedNameFilter);
            if (sel && sel[0]) {
                /* HideNameFilterDetails 下 combo 显示文本已去细节 ⇒ 先按
                 * 源列表下标定位（xff_filterListIndex），兜底 findText。 */
                int idx = xff_filterListIndex(dlg, dlg->m_selectedNameFilter);
                if (idx < 0) idx = XComboBox_findText_2(combo, sel);
                XComboBox_setCurrentIndex(combo, idx);
            }
        }
    }
    xff_refresh(dlg);
}

/** @brief 重建地址下拉：历史条目（m_history）逐项 + 当前目录置顶选中
 *  （buildInto 首装配与 setHistory 运行期共用）。 */
static void xff_rebuildDirCombo(XFileDialog* dlg)
{
    XComboBox* combo;
    int64_t i, n;
    if (!dlg) return;
    combo = (XComboBox*)xff_childByName(&dlg->m_base, XFF_NAME_DIRCOMBO);
    if (!combo) return;
    XComboBox_clear(combo);
    if (dlg->m_history) {
        n = XStringList_size_base((const XContainer*)dlg->m_history);
        for (i = 0; i < n; ++i) {
            XString* h = (XString*)(void*)XStringList_at_base(
                (const XVector*)dlg->m_history, i);
            const char* hUtf8 = h ? XString_toUtf8(h) : NULL;
            if (hUtf8 && hUtf8[0] &&
                XComboBox_findText_2(combo, hUtf8) < 0)
                XComboBox_insertItem_2(combo, XComboBox_count(combo), hUtf8);
        }
    }
    if (dlg->m_directory) {
        const char* dir = XString_toUtf8(dlg->m_directory);
        if (dir && dir[0]) {
            int idx = XComboBox_findText_2(combo, dir);
            if (idx < 0) {
                XComboBox_insertItem_2(combo, 0, dir);
                idx = 0;
            }
            XComboBox_setCurrentIndex(combo, idx);
            return;
        }
    }
    XComboBox_setCurrentIndex(combo, XComboBox_count(combo) > 0 ? 0 : -1);
}

/** @brief 地址下拉随当前目录（setDirectory 运行期兑现；Qt 侧
 *  lookInCombo 与视图根联动，qfiledialog.cpp:923-958）。 */
static void xff_syncDirCombo(XFileDialog* dlg)
{
    XComboBox* combo;
    const char* dir;
    int idx;
    if (!dlg || !dlg->m_directory) return;
    combo = (XComboBox*)xff_childByName(&dlg->m_base, XFF_NAME_DIRCOMBO);
    if (!combo) return;
    dir = XString_toUtf8(dlg->m_directory);
    if (!dir || !dir[0]) return;
    idx = XComboBox_findText_2(combo, dir);
    if (idx < 0) {
        XComboBox_insertItem_2(combo, XComboBox_count(combo), dir);
        idx = XComboBox_count(combo) - 1;
    }
    XComboBox_setCurrentIndex(combo, idx);
}

/** @brief 按 m_sidebarUrls 重建导航窗格模型（Qt setSidebarUrls →
 *  QFileDialogUi::sidebar->setUrls，qfiledialog.cpp:401-406；运行期与
 *  restoreState 共用）。条目源与点击解析同源（xff_navEntries）。 */
static void xff_rebuildNav(XFileDialog* dlg)
{
    XListView* nav;
    XAbstractItemModel* navModel;
    XStringList* names = NULL;
    XStringList* paths = NULL;
    if (!dlg) return;
    nav = (XListView*)xff_childByName(&dlg->m_base, XFF_NAME_NAV);
    if (!nav) return;
    navModel = XAbstractItemView_model((XAbstractItemView*)nav);
    if (!navModel) return;
    xff_navEntries(dlg, &names, &paths);
    if (names && paths) {
        int64_t i, n = XStringList_size_base((const XContainer*)names);
        XAbstractItemModel_setDimension(navModel, (int)n, 1);
        for (i = 0; i < n; ++i) {
            XString* nm = (XString*)(void*)XStringList_at_base(
                (const XVector*)names, i);
            if (nm)
                XAbstractItemModel_setData_2(navModel, (int)i, 0,
                                             XString_toUtf8(nm));
        }
    }
    if (names) XClassDelete((XClass*)names);
    if (paths) XClassDelete((XClass*)paths);
    xff_syncNavSelection(dlg);
}

/** @brief 按选项位刷新已装配控件树（[Options 消费 2026-11-26]）。
 *  @details 对标 Qt `QFileDialog::setOptions` 的 `usingWidgets()` 分支
 *           （qfiledialog.cpp:768-805）：
 *           - **ReadOnly**（:786-792）：Qt 只做三件事——`d->model->
 *             setReadOnly(ro)`、`newFolderButton->setEnabled(!ro)`、
 *             `renameAction/deleteAction->setEnabled(!ro)`。**文件名输入框
 *             不参与**（Qt 全文无 fileNameEdit 的 setReadOnly/setEnabled，
 *             该框在只读对话框里仍可键入）。本仓三个禁用面均无对应物：
 *             · newFolderButton / renameAction / deleteAction：对话框没有
 *               新建目录/重命名/删除的按钮或动作（无 XAction、无上下文
 *               菜单）；
 *             · 模型只读：文件列表模型条目 flags 恒为
 *               Selectable|Enabled（XAbstractItemModel 缺省；本对话框从不
 *               写 ItemIsEditable），两视图 itemsEditable 也恒为缺省
 *               false ⇒ 模型面**本就只读**，无写回入口可禁。
 *             ⇒ ReadOnly 在本对话框不触碰文件名输入框；唯一保留的只读态
 *             是 Directory 模式的「文件夹回显」（Win10 FOS_PICKFOLDERS
 *             口径，由 xff_applyModeUi 按模式单源下发），与 ReadOnly
 *             选项无关。
 *           - **HideNameFilterDetails**（:802-803）：由过滤器下拉显示文本
 *             消费（xff_filterDisplayText 只显示 "(" 前的描述，等价
 *             qt_strip_filters）；`selectedNameFilter` 仍回报完整过滤器
 *             原文（同 Qt :1488-1495）。
 *           - **DontResolveSymlinks**（:784-785）：**结算漏斗接线
 *             [2026-11-30]，[2026-12-10] Unix 语义订正**——
 *             XFileDialog_accept 对结算名单逐条按平台经
 *             xff_settleResolvePath 选 XDeviceFile_resolvePath 分支：
 *             · Windows：缺省 Canonical（realpath，解析符号链接，
 *               Qt 模型侧缺省 m_resolveSymlinks=true，
 *               qfileinfogatherer_p.h:193），设位 Absolute（只归一化
 *               . / .. 段，Drive/Posix/Device/File/XDeviceFile_posix_api.c:
 *               706-719）；
 *             · POSIX：Qt 恒不解析（qfileinfogatherer.cpp:99-106/
 *               :120-127 的 `#ifdef Q_OS_WIN`），本位无效果，一律
 *               Absolute。Qt 侧该位的解析落点是「取文件名」
 *               （qfilesystemmodel.cpp:1392-1412 canonicalFilePath），
 *               且文档注明「仅 Windows 相关」
 *               （qfilesystemmodel.cpp:1646-1650）。
 *           - **DontUseCustomDirectoryIcons**（:794-799）：已设 provider 时
 *             把该位推进 `provider->setOptions`（xff_syncProviderOptions，
 *             同 Qt 的 providerOptions.setFlag）；未设 provider 时无操作
 *             （Qt 恒有缺省 QFileIconProvider；本库缺省走 XStyle 标准位图
 *             XStyleSP_DirClosedIcon/XStyleSP_FileIcon ⇒ 无位可下发）。
 *           - ShowDirsOnly / DontConfirmOverwrite / DontUseNativeDialog
 *             的既有消费点不在此处：xff_refresh 的 dirsOnly、accept 覆盖
 *             确认分支、本库恒 widget 对话框（无原生对话框面）。
 *  @param dlg 目标对话框；未装配时早退（首装配由 xff_buildInto 兑现）。 */
/** @brief 把对话框的 DontUseCustomDirectoryIcons 选项推给 provider
 *  （对标 Qt setOptions 的 `changed & DontUseCustomDirectoryIcons` 分支，
 *  qfiledialog.cpp:794-799：`providerOptions.setFlag(..., options &
 *  DontUseCustomDirectoryIcons); iconProvider()->setOptions(...)`）。
 *  @note 未设 provider 时无操作（Qt 侧 provider 恒有——缺省
 *        QFileIconProvider；本库无等价单例，缺省走 XStyle 回落 ⇒ 无位可
 *        下发）。provider 自有选项位的其它位原样保留（只改本选项位）。 */
static void xff_syncProviderOptions(XFileDialog* dlg)
{
    XAbstractFileIconProviderOptions options;
    if (!dlg || !dlg->m_iconProvider) return;
    options = XAbstractFileIconProvider_options_base(dlg->m_iconProvider);
    if (dlg->m_options & (XFileDialogOptions)
            XFileDialog_DontUseCustomDirectoryIcons)
        options |= (XAbstractFileIconProviderOptions)
            XAbstractFileIconProvider_DontUseCustomDirectoryIcons;
    else
        options &= (XAbstractFileIconProviderOptions)
            ~XAbstractFileIconProvider_DontUseCustomDirectoryIcons;
    XAbstractFileIconProvider_setOptions_base(dlg->m_iconProvider, options);
}

static void xff_applyOptionsUi(XFileDialog* dlg)
{
    if (!dlg || !dlg->m_ffBuilt) return;
    /* ReadOnly 不设文件名框只读（Qt :786-792 只动 model/newFolder/rename/
     * delete）。Directory 模式的回显只读由 xff_applyModeUi 按模式单源
     * 下发，此处不碰文件名框。 */
    /* HideNameFilterDetails 变更即时重刷过滤器下拉显示（Qt setOptions 的
     * `if (changed & HideNameFilterDetails) setNameFilters(...)` 重建同义，
     * qfiledialog.cpp:802-803）；显示文本由 xff_filterDisplayText 消费，
     * 源过滤器串与选中态不变。 */
    xff_rebuildFilterComboItems(dlg);
    /* [iconProvider] DontUseCustomDirectoryIcons 下发（qfiledialog.cpp:
     * 794-799）。Qt 只在位变更时写；此处幂等写入（同值 setOptions 对
     * 提供者是纯赋值，无副作用）。 */
    xff_syncProviderOptions(dlg);
}

/** @brief 按当前 fileMode 刷新模式相关控件文案/态（Qt setFileMode →
 *  选择模式(:1696-1702) + 标签/按钮文案(:1711-1712)，
 *  qfiledialog.cpp:1686-1714）：名称标签、确定
 *  按钮、文件名框只读态（**仅** Directory 模式 Win10 文件夹回显口径）。 */
static void xff_applyModeUi(XFileDialog* dlg)
{
    XWidget* w;
    if (!dlg) return;
    w = xff_childByName(&dlg->m_base, XFF_NAME_NAMELABEL);
    if (w) XLabel_setText_2((XLabel*)w, xff_nameLabelText(dlg));
    w = xff_childByName(&dlg->m_base, XFF_NAME_OK);
    if (w) XAbstractButton_setText_2((XAbstractButton*)w,
                                     xff_acceptLabelText(dlg));
    /* 文件名框只读态单源 = Directory 模式（文件夹回显）。ReadOnly 选项
     * **不**设只读——Qt qfiledialog.cpp:786-792 只禁 model/newFolder/
     * rename/delete，文件名框仍可编辑。 */
    w = xff_childByName(&dlg->m_base, XFF_NAME_NAMEEDIT);
    if (w)
        XLineEdit_setReadOnly((XLineEdit*)w,
                              dlg->m_fileMode == XFileDialog_Directory);
    xff_applyOptionsUi(dlg);
    /* 进入目录模式：底部框回显当前目录名（buildInto 首装配同口径）。 */
    if (dlg->m_fileMode == XFileDialog_Directory)
        xff_syncDirBox(dlg);
}

/** @brief 按 DialogLabel 角色刷新已装配控件（Qt setLabelText(:2001-2006)
 *  → setLabelTextControl(:1967-1995)；LookIn 无对应控件，
 *  仅存取）。 */
static void xff_applyLabelTextUi(XFileDialog* dlg, XFileDialogDialogLabel label)
{
    XWidget* w;
    if (!dlg) return;
    switch (label) {
    case XFileDialogDialogLabel_FileName:
        w = xff_childByName(&dlg->m_base, XFF_NAME_NAMELABEL);
        if (w) XLabel_setText_2((XLabel*)w, xff_nameLabelText(dlg));
        break;
    case XFileDialogDialogLabel_FileType:
        w = xff_childByName(&dlg->m_base, XFF_NAME_TYPELABEL);
        if (w) XLabel_setText_2((XLabel*)w, xff_typeLabelText(dlg));
        break;
    case XFileDialogDialogLabel_Accept:
        w = xff_childByName(&dlg->m_base, XFF_NAME_OK);
        if (w) XAbstractButton_setText_2((XAbstractButton*)w,
                                         xff_acceptLabelText(dlg));
        break;
    case XFileDialogDialogLabel_Reject:
        w = xff_childByName(&dlg->m_base, XFF_NAME_CANCEL);
        if (w) XAbstractButton_setText_2((XAbstractButton*)w,
                                         xff_rejectLabelText(dlg));
        break;
    default:
        break; /* LookIn：Win10 地址行无「目录:」标签，仅存取。 */
    }
}

/** @brief 相对路径 → 绝对路径（对标 QDir::absolutePath：相对段相对
 *  进程 CWD 解释；不可得/空串返回 NULL，调用方按原路径降级）。
 *  [Options 消费 2026-11-26 / 2026-11-30 订正 / 2026-12-10 Unix 语义订正]
 *  本函数走 `XDir_absolutePath` →
 *  `XDeviceFile_resolvePath(..., XPathStyle_Absolute)`，
 *  只归一化 "."/".." 段、**不做 realpath/canonical**（realpath 只在
 *  XPathStyle_Canonical 分支，见 Drive/Posix/Device/File/
 *  XDeviceFile_posix_api.c:706-718）。符号链接解析按平台在
 *  xff_settleResolvePath 分派：Windows 缺省解析（Qt
 *  qfileinfogatherer_p.h:193 的 `m_resolveSymlinks = true` 在
 *  `#ifdef Q_OS_WIN` 内）、POSIX 恒不解析（qfileinfogatherer.cpp:
 *  120-127，`resolveSymlinks()` 非 Windows 返回 false）。
 *  目录态的绝对化（本函数消费点）仍只归一化——对标 Qt
 *  QFileSystemModel::setRootPath 的 QDir::cleanPath 口径
 *  （qfilesystemmodel.cpp:1504-1512，Windows/POSIX 同走 cleanPath）。
 *  返回值调用方拥有。 */
static XString* xff_absPath(const XString* p)
{
    XDir d;
    XString* abs;
    if (!p) return NULL;
    XDir_init_2(&d, p);
    abs = XDir_absolutePath(&d);
    XClassDeinit((XClass*)&d);
    if (abs && (!XString_toUtf8(abs) || !XString_toUtf8(abs)[0])) {
        XClassDelete((XClass*)abs);
        return NULL;
    }
    return abs;
}

/** @brief 结算路径的符号链接解析（[DontResolveSymlinks 接线 2026-11-30；
 *  [Unix 语义订正 2026-12-10] 按平台分派）。
 *  **Windows**：Qt 模型侧 `m_resolveSymlinks` 缺省 true
 *  （qfileinfogatherer_p.h:193，`#ifdef Q_OS_WIN`），
 *  `d->model->setResolveSymlinks(!(options & DontResolveSymlinks))`
 *  （qfiledialog.cpp:784-785）生效 ⇒ 未设位走 XPathStyle_Canonical
 *  （realpath，XDeviceFile_posix_api.c:713），设 DontResolveSymlinks
 *  走 XPathStyle_Absolute（只归一化 "."/".." 段，:716-719）。
 *  **POSIX（含 Android）**：Qt 侧 `QFileInfoGatherer::setResolveSymlinks`
 *  是 no-op、`resolveSymlinks()` 恒 false（qfileinfogatherer.cpp:99-106 /
 *  :120-127 的 `#ifdef Q_OS_WIN`；属性文档「This is only relevant on
 *  Windows」qfilesystemmodel.cpp:1646-1650）⇒ DontResolveSymlinks 位在
 *  Unix 无效果，返回路径一律只归一化（Absolute），符号链接原样保留。
 *  Qt 的解析落点是「取文件名」：selectedFiles → FilePathRole →
 *  QFileSystemModel::filePath 对符号链接条目换 canonicalFilePath
 *  （qfilesystemmodel.cpp:743-744 / :1392-1412；入口
 *  qfiledialog.cpp:1222-1238 userSelectedFiles；Unix 上该 canonical
 *  分支不可达——resolvedSymLinks 的填充本身也在 `#ifdef Q_OS_WIN` 内，
 *  qfileinfogatherer.cpp:369-377）⇒ 本仓对应物即结算名单
 *  （XFileDialog_accept 漏斗），目录态绝对化不在此列（Qt rootPath 只
 *  cleanPath，qfilesystemmodel.cpp:1504-1512，见 xff_absPath 注）。
 *  Canonical 失败（保存新名等**不存在**路径 realpath 报错）回落
 *  Absolute 归一结果——解析不得把「尚不存在的合法新名」弄丢
 *  （AcceptSave 口径）。返回值调用方拥有；NULL 时调用方保持原条目。 */
static XString* xff_settleResolvePath(const XFileDialog* dlg,
                                      const XString* path)
{
    XString* abs;
    if (!dlg || !path) return NULL;
    abs = xff_absPath(path);
    if (!abs) return NULL;
#if defined(_WIN32)
    {
        XDir d;
        XString* canonical;
        if (dlg->m_options & (XFileDialogOptions)
                XFileDialog_DontResolveSymlinks)
            return abs; /* 设位：仅归一化，符号链接原样。 */
        if (!XString_toUtf8(abs) || !XString_toUtf8(abs)[0]) return abs;
        XDir_init_2(&d, abs);
        canonical = XDir_canonicalPath(&d);
        XClassDeinit((XClass*)&d);
        if (!canonical) return abs; /* realpath 失败：回落归一绝对路径。 */
        if (!XString_toUtf8(canonical) || !XString_toUtf8(canonical)[0]) {
            XClassDelete((XClass*)canonical);
            return abs;
        }
        XClassDelete((XClass*)abs);
        return canonical;
    }
#else
    /* POSIX：Qt 从不解析符号链接（qfileinfogatherer.cpp:120-127），
     * DontResolveSymlinks 选项位无效果。 */
    return abs;
#endif
}

/** @brief 切换当前目录：更新目录下拉历史、发射 directoryEntered、刷新
 *  列表（对标 QFileDialog 进入目录路径）。pushHist=true 时把切换前
 *  目录压入后退栈（W10b-1，对标 QFileDialog backStack：换目录才压，
 *  首载/同目录重入不产生死项）。 */
static void xff_cdEx(XFileDialog* dlg, const XString* path, bool pushHist)
{
    XComboBox* combo;
    XString* effective = NULL;
    XString* prev = NULL;
    XString* prevAbs = NULL;
    XString* abs = NULL;
    if (!dlg || !path) return;
    /* 目标目录不可枚举（已删除/不可读）时回退家目录，保持 m_directory、
     * 地址下拉与列表实际内容一致；无处可回退则维持原目录不动。 */
    if (!xff_dirUsable(path)) {
        effective = xff_homeDir();
        if (!effective) return;
        path = effective;
    }
    /* 目录状态统一绝对路径（demo 便捷路径传 "." 等相对目录：地址栏/
     * 底部回显/确认结算/上级推导均按全路径语义，getExistingDirectory
     * 回传绝对路径对标 Qt）。绝对化失败（理论不达：目录已验证存在）
     * 按原串降级。 */
    abs = xff_absPath(path);
    if (abs) path = abs;
    prev = dlg->m_directory ? xfiledialog_dupString(dlg->m_directory) : NULL;
    prevAbs = xff_absPath(prev);
    XFileDialog_setDirectory(dlg, path);
    combo = (XComboBox*)xff_childByName(&dlg->m_base, XFF_NAME_DIRCOMBO);
    if (combo) {
        int idx = XComboBox_findText_2(combo, XString_toUtf8(path));
        if (idx < 0) {
            XComboBox_insertItem_2(combo, XComboBox_count(combo),
                                   XString_toUtf8(path));
            idx = XComboBox_count(combo) - 1;
        }
        XComboBox_setCurrentIndex(combo, idx);
        /* [P3-45] 换目录时同步维护 m_history（Qt history 为 per-dialog
         * 状态，地址下拉内容即其 UI 承载；history() 回读随导航更新）。
         * 不接文件级静态后退栈 xff_backStack——那是全局会话态，Qt 的
         * history 是 per-dialog。 */
        if (!dlg->m_history)
            dlg->m_history =
                XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (dlg->m_history) {
            int ci, cn = XComboBox_count(combo);
            XStringList_clear_base((XContainer*)dlg->m_history);
            for (ci = 0; ci < cn; ++ci) {
                const char* item = XComboBox_itemText_2(combo, ci);
                if (item && item[0])
                    XStringList_push_back_utf8(dlg->m_history, item);
            }
        }
    }
    /* 双击链守卫锚点：凡提交目录即视为一次换布局（见 XFF_DBL_CHAIN_MS）。
     * 双击激活（进子目录/回上级）也经此处——锚点落在激活处理栈内，
     * 同一连点流的后续残留在激活槽被吞。 */
    xff_layoutMs = xff_nowMs();
    /* 导航窗格高亮随动（交互猎获③：地址/列表已随动而窗格高亮滞留）。
     * 置于列表刷新前：刷新耗时与窗格重绘无依赖，顺序无感。 */
    xff_syncNavSelection(dlg);
    /* 成功换目录（绝对化口径下与原目录不同串）才压栈；后退导航不压
     * （防回退乒乓）。 */
    if (pushHist && prev &&
        XString_compare(prevAbs ? prevAbs : prev,
                        (const XString*)path) != 0) {
        XStringList* st = xff_backStackRef();
        if (st)
            XStringList_push_back_utf8(st, XString_toUtf8(prev));
    }
    if (prev) XClassDelete((XClass*)prev);
    if (prevAbs) XClassDelete((XClass*)prevAbs);
    XFileDialog_directoryEntered_signal(dlg, path);
    /* 目录模式底部「文件夹:」只读框回填新当前目录名（Win10 口径：
     * 换目录后底部随动，点选残留名不跨目录携带）。 */
    xff_syncDirBox(dlg);
    xff_refresh(dlg);
    xff_updateBackButton(dlg);
    xfiledialog_freeString(&effective);
    xfiledialog_freeString(&abs);
}

/** @brief 切换当前目录（默认压入后退历史栈）。 */
static void xff_cd(XFileDialog* dlg, const XString* path)
{
    xff_cdEx(dlg, path, true);
}

/** @brief 「上级」按钮槽：跳转当前目录的父目录（对标 Win10 地址栏
 *  上级导航；xff_parentOf 对根目录自映射 "/"，重复点击无害）。 */
static void xff_upClicked(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    XString* up;
    (void)args;
    if (!dlg) return;
    up = xff_parentOf(dlg->m_directory);
    if (!up) return;
    xff_cd(dlg, up);
    XClassDelete((XClass*)up);
}

/** @brief 「←」后退槽：弹栈回上一目录（W10b-1，对标 Qt QFileDialog
 *  回退按钮；栈顶与当前目录同串的异常残留先丢弃；回退导航不压栈）。
 *  栈空时按钮已被禁用灰化，本槽不触达。 */
static void xff_backClicked(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    XStringList* st;
    int64_t n;
    const XString* top;
    (void)args;
    if (!dlg) return;
    st = xff_backStackRef();
    if (!st) return;
    n = XStringList_size_base((const XContainer*)st);
    while (n > 0) {
        top = (const XString*)(const void*)
            XStringList_at_base(st, n - 1);
        if (dlg->m_directory && top &&
            XString_compare(top, dlg->m_directory) == 0) {
            XStringList_pop_back_base(st);
            --n;
            continue;
        }
        break;
    }
    if (n <= 0) {
        xff_updateBackButton(dlg);
        return;
    }
    top = (const XString*)(const void*)XStringList_at_base(st, n - 1);
    {
        XString* target = top ? XString_create_copy(top) : NULL;
        XStringList_pop_back_base(st);
        if (target) {
            xff_cdEx(dlg, target, false);
            XClassDelete((XClass*)target);
        }
    }
    xff_updateBackButton(dlg);
}

/** @brief 导航窗格单击槽：按下标解析实际路径并跳转（条目行序由
 *  xff_navEntries 确定性生成，与组装时一致；行越界守卫防条目对应
 *  目录在对话框存续期间消失后误跳）。 */
static void xff_navClicked(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    XStringList* names = NULL;
    XStringList* paths = NULL;
    int row;
    if (!dlg || !args) return;
    XVarList_args_2(args, int, r, int, c);
    (void)c;
    row = r;
    if (row < 0) return;
    xff_navEntries(dlg, &names, &paths);
    if (!names || !paths) {
        if (names) XClassDelete((XClass*)names);
        if (paths) XClassDelete((XClass*)paths);
        return;
    }
    if (row < (int)XStringList_size_base((const XContainer*)paths)) {
        XString* item =
            (XString*)(void*)XStringList_at_base((const XVector*)paths, row);
        if (item) xff_cd(dlg, item);
    }
    XClassDelete((XClass*)names);
    XClassDelete((XClass*)paths);
}

/** @brief 文件列表行激活公共体：行 0 回上级；目录行进入；文件行置入
 *  文件名编辑并确认。行号按「行 0 + 已接受（搜索过滤）目录 + 已接受
 *  文件」次序映射回条目，映射序=xff_listDir 输出的当前排序态显示序
 *  （与 xff_refresh 装载同一来源）——搜索过滤与表头排序下激活仍命中
 *  可见行。双击与键盘激活（树 Return 经基类 activated (row,col) 信号，
 *  对标 Qt QAbstractItemView 键盘激活路径）共用。 */
static void xff_viewRowActivated(XFileDialog* dlg, int row)
{
    XStringList* patterns;
    XStringList* dirs = NULL;
    XStringList* files = NULL;
    XStringList* sizes = NULL; /* 类型列映射键载体（不读内容，随取随删）。 */
    XStringList* types = NULL;
    bool dirsOnly;
    int64_t ndAcc;
    int64_t* orderD = NULL;
    int64_t* orderF = NULL;
    if (!dlg || row < 0) return;
    /* 激活手势去伪：紧随单击回填的按压伪激活、紧随已处理激活的
     * 双击补发（见 XFF_ACTIVATE_PAIR_MS 处注记）一律忽略，真双击/
     * Return 激活放行。 */
    {
        int64_t now = xff_nowMs();
        if (xff_lastClickMs >= 0 &&
            now - xff_lastClickMs < XFF_ACTIVATE_PAIR_MS)
            return;
        if (xff_lastActivateMs >= 0 &&
            now - xff_lastActivateMs < XFF_ACTIVATE_PAIR_MS)
            return;
        /* 双击链守卫（交互猎获②）：上一导航的双击链窗口内的激活是
         * 同一连点流在新布局上的残留（平台层把 400ms 内每记按压都
         * 替换为双击），吞掉并滑动窗口——整段连点流至多放行流首的
         * 一次真双击；窗口静默后的双击语义照常放行。 */
        if (xff_layoutMs >= 0 && now - xff_layoutMs < XFF_DBL_CHAIN_MS) {
            xff_layoutMs = now;
            return;
        }
        xff_lastActivateMs = now;
    }
    /* [B3 filedlg] 行号映射与视图无关（按 xff_listDir 显示序重算），
     * 故 Detail 树与 List 列表共用本激活体；只校验「至少一个视图已
     * 装配」（未装配无行可激活）。 */
    if (!xff_viewOf(dlg) && !xff_listViewOf(dlg)) return;
    patterns = dlg->m_selectedNameFilter
        ? xff_filterPatterns(dlg->m_selectedNameFilter) : NULL;
    dirsOnly = (dlg->m_options & (XFileDialogOptions)XFileDialog_ShowDirsOnly)
               ? true : false;
    /* sizes/types 一并请求：类型列显示序映射键取自类型平行表。 */
    xff_listDir(dlg, dlg->m_directory, patterns, dirsOnly, &dirs, &files,
                &sizes, &types, &orderD, &orderF);
    XClassDelete((XClass*)patterns);
    if (!dirs || !files) {
        if (dirs) XClassDelete((XClass*)dirs);
        if (files) XClassDelete((XClass*)files);
        if (sizes) XClassDelete((XClass*)sizes);
        if (types) XClassDelete((XClass*)types);
        if (orderD) XFree_System(orderD);
        if (orderF) XFree_System(orderF);
        return;
    }
    if (row == 0) {
        XString* up = xff_parentOf(dlg->m_directory);
        if (up) {
            xff_cd(dlg, up);
            XClassDelete((XClass*)up);
        }
        /* 回上级分支与 else 分支同持 orderD/orderF 显示序映射，补齐配对释放。 */
        if (orderD) XFree_System(orderD);
        if (orderF) XFree_System(orderF);
    } else {
        /* 激活命中按显示序解析（映射与装载同源产出）——排序态下
         * 行号不脱节；映射为 NULL 的列源序即显示序。 */
        int64_t ndAll = XStringList_size_base((const XContainer*)dirs);
        int64_t nfAll = XStringList_size_base((const XContainer*)files);
        ndAcc = xff_countAccepted(dirs);
        if (row <= ndAcc) {
            XString* item = xff_nthAccepted(dirs, row - 1, orderD, ndAll);
            if (item) {
                XString* sub = xff_joinPath(dlg->m_directory,
                                            XString_toUtf8(item));
                if (sub) {
                    xff_cd(dlg, sub);
                    XClassDelete((XClass*)sub);
                }
                XClassDelete((XClass*)item);
            }
        } else {
            XString* item = xff_nthAccepted(files, row - 1 - ndAcc,
                                            orderF, nfAll);
            if (item) {
                XLineEdit* nameEdit = (XLineEdit*)xff_childByName(
                    &dlg->m_base, XFF_NAME_NAMEEDIT);
                if (nameEdit)
                    XLineEdit_setText(nameEdit, XString_toUtf8(item));
                /* 文件双击即确认（对标 QFileDialog 双击文件 accept）。 */
                xff_acceptSlot((XObject*)dlg, NULL);
                XClassDelete((XClass*)item);
            }
        }
        if (orderD) XFree_System(orderD);
        if (orderF) XFree_System(orderF);
    }
    XClassDelete((XClass*)dirs);
    XClassDelete((XClass*)files);
    if (sizes) XClassDelete((XClass*)sizes);
    if (types) XClassDelete((XClass*)types);
}

/** @brief 基类单击时间戳锚点：基类按压路径在同一栈内先发 clicked
 *  后发 activated（微秒级先后），此槽只落点时间供激活去伪配对，
 *  不做任何动作（选中/回填仍由树 itemClicked 槽承担）。 */
static void xff_viewBaseClicked(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    (void)args;
    if (!dlg) return;
    xff_lastClickMs = xff_nowMs();
}

/** @brief 文件列表双击槽（XTreeWidget itemDoubleClicked 载荷=行号）。 */
static void xff_viewDoubleClicked(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    if (!dlg || !args) return;
    XVarList_args_1(args, int, row);
    /* 双击事件本身即真激活手势：解除按压配对窗，防个别平台把第二击
     * 仍按普通按压发射（itemClicked 刷新配对锚点）误伤真双击。 */
    xff_lastClickMs = -1;
    if (row >= 0) xff_viewRowActivated(dlg, row);
}

/** @brief 文件列表键盘激活槽（XAbstractItemView activated 载荷=
 *  行,列；树 Return 经基类路径发射，此前无监听致键盘中激活静默——
 *  :121 活体 i4 组复现。对标 Qt QFileDialog 的 Return 进目录/选文件）。 */
static void xff_viewActivated(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    if (!dlg || !args) return;
    XVarList_args_2(args, int, r, int, c);
    (void)c;
    if (r >= 0) xff_viewRowActivated(dlg, r);
}

/** @brief 收集文件列表树的全部选中行号（两遍式：按顶层行数预分配缓冲）。
 *  @details `XTreeWidget_selectedItems` 的实现要求 outRows 非 NULL 且
 *  maxCount>0（Src/XGui/Widget/XTreeWidget.c:1532-1533 对
 *  `outRows == NULL || maxCount <= 0` 直接 return 0），而头注
 *  XTreeWidget.h:563-566 写的是「NULL/<=0 只统计」——契约与实现相反
 *  （框架侧接口注释偏差，已在交付 openNotes 单列）。故不能以
 *  `selectedItems(view, NULL, 0)` 取行数：先按
 *  `XTreeWidget_topLevelItemCount` 定容，再一次收集。
 *  @param view 文件列表树（借用）。
 *  @param outRows 输出：新分配的 int 行号数组（调用方 XFree_System
 *         释放）；无选中或分配失败置 NULL。
 *  @return 选中行数；0 表示无选中。 */
static int xff_collectSelectedRows(const XTreeWidget* view, int** outRows)
{
    int cap;
    int n;
    int* buf;
    if (outRows) *outRows = NULL;
    if (!view) return 0;
    cap = XTreeWidget_topLevelItemCount(view);
    if (cap <= 0) return 0;
    buf = (int*)XMemory_malloc(sizeof(int) * (size_t)cap,
                               XCLASS_DEFAULT_MEMORY_TYPE);
    if (!buf) return 0;
    n = XTreeWidget_selectedItems(view, buf, cap);
    if (n <= 0 || !outRows) {
        XFree_System(buf);
        return 0;
    }
    *outRows = buf;
    return n;
}

/** @brief 选择集回写 m_selectedFiles（Qt selectedFiles 由选择模型/行编辑
 *  派生，qfiledialog.cpp:1222-1242 userSelectedFiles + :1297-1313）：
 *  - ExistingFiles：收集**当前视图全部**选中行（多选集合不因最后单击行
 *    收窄；Detail 树与 List 列表同口径，见 xff_collectSelectedRowsOf）；
 *  - 其余：只记被回填的那一行（单选族 selectedFiles 恒为首/唯一项）。
 *  行 0「.. (上级目录)」跳过；目录行同样计入（Qt 选中目录时
 *  selectedFiles() 即该目录路径，accept 分支再转入）。 */
static void xff_recordTreeSelection(XFileDialog* dlg, int row)
{
    XAbstractItemView* view;
    const char* name;
    XString* full;
    if (!dlg) return;
    view = xff_activeView(dlg);
    if (!view || !dlg->m_directory) return;
    if (!dlg->m_selectedFiles)
        dlg->m_selectedFiles =
            XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!dlg->m_selectedFiles) return;
    if (dlg->m_fileMode == XFileDialog_ExistingFiles) {
        int* buf = NULL;
        int n = xff_collectSelectedRowsOf(dlg, view, &buf);
        if (n > 0) {
            int i;
            XStringList_clear_base((XContainer*)dlg->m_selectedFiles);
            for (i = 0; i < n; ++i) {
                const char* nm = xff_viewRowName(dlg, view, buf[i]);
                if (!nm || !nm[0] ||
                    XStrcmp(nm, XFF_UPDIR_ROW_TEXT) == 0)
                    continue;
                full = xff_joinPath(dlg->m_directory, nm);
                if (full) {
                    XStringList_push_back_move_base(
                        (XVector*)dlg->m_selectedFiles, full);
                    XClassDelete((XClass*)full);
                }
            }
            XFree_System(buf);
            return;
        }
    }
    name = xff_viewRowName(dlg, view, row);
    if (!name || !name[0] || XStrcmp(name, XFF_UPDIR_ROW_TEXT) == 0)
        return;
    full = xff_joinPath(dlg->m_directory, name);
    if (!full) return;
    XStringList_clear_base((XContainer*)dlg->m_selectedFiles);
    XStringList_push_back_move_base((XVector*)dlg->m_selectedFiles, full);
    XClassDelete((XClass*)full);
}

/** @brief 视图行名称回填底部编辑/只读框（单击选中与键盘 current 行
 *  变化共用；行 0 ".. (上级目录)" 与越界不回填，同单击口径）。
 *  名称读当前视图（Detail 树 / List 列表）条目列 0 文本——搜索过滤下
 *  与显示行严格一致（两视图行序同源，见 xff_refresh）。 */
static void xff_echoTreeRow(XFileDialog* dlg, int row)
{
    XAbstractItemView* view;
    const char* name;
    if (!dlg || row <= 0) return; /* 行 0 为 ".. (上级目录)" 行，非文件。 */
    view = xff_activeView(dlg);
    if (!view) return;
    name = xff_viewRowName(dlg, view, row);
    if (name && name[0] && dlg->m_directory) {
        XLineEdit* nameEdit = (XLineEdit*)xff_childByName(
            &dlg->m_base, XFF_NAME_NAMEEDIT);
        if (nameEdit) {
            XString* full = xff_joinPath(dlg->m_directory, name);
            if (full) {
                XLineEdit_setText(nameEdit, XString_toUtf8(full));
                XClassDelete((XClass*)full);
            }
        }
        /* 选择即选中（Qt selectedFiles 派生自选择/行编辑，见助手注）：
         * 单击与键盘 current 变化都让 selectedFile()/accept() 跟随。 */
        xff_recordTreeSelection(dlg, row);
    }
}

/** @brief 文件列表 current 行变化槽（交互猎获④：键盘 Down/Up 推进
 *  高亮时文件名框不随动）。树键盘路径经 xtw_setCurrentRow 联动
 *  （XTreeWidget.c:2157），currentItemChanged (current,previous)
 *  随发——在此回填一行；清树（xff_refresh 的 clear 发 (-1,prev)）
 *  与行 0 同口径跳过，换目录后的底部框内容交由
 *  xff_syncDirBox/单击回填承担，不在此覆盖。 */
static void xff_viewCurrentChanged(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    if (!dlg || !args) return;
    XVarList_args_2(args, int, cur, int, prev);
    (void)prev;
    xff_echoTreeRow(dlg, cur);
}

/** @brief 文件列表单击槽：命中文件/目录行时把该条目全路径置入底部
 *  编辑/只读框（目录模式 Win10 FOS_PICKFOLDERS 口径回显所选文件夹
 *  全路径、文件模式回显所选文件全路径，accept 侧按绝对路径直接
 *  结算；行 0 为 ".. (上级目录)" 行不回填）。名称读树行条目列 0
 *  文本——搜索过滤下与显示行严格一致。落点时间供 xff_viewRowActivated
 *  做按压伪激活配对（同一次按压栈内基类 clicked 之后紧跟 activated）。
 * @note  对标 QFileDialog 单击只选中不激活：导航/确认仅由双击与
 *  Return 触发（按压伪激活在激活槽内按时间窗过滤）。 */
static void xff_viewClicked(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    if (!dlg || !args) return;
    xff_lastClickMs = xff_nowMs(); /* 按压伪激活配对锚点（任意行）。 */
    XVarList_args_1(args, int, row); /* itemClicked 载荷首参恒行号。 */
    xff_echoTreeRow(dlg, row);
}

/** @brief 目录下拉激活槽：选中历史目录即进入（对标 QFileDialog 下拉
 *  目录历史；activated 仅用户选择触发，程序填充不回环）。 */
static void xff_dirActivated(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    XComboBox* combo;
    if (!dlg || !args) return;
    XVarList_args_1(args, int, index);
    combo = (XComboBox*)xff_childByName(&dlg->m_base, XFF_NAME_DIRCOMBO);
    if (!combo || index < 0) return;
    {
        const char* path = XComboBox_itemText_2(combo, index);
        if (path && path[0]) {
            XString* p = XString_create_utf8(path);
            if (p) {
                xff_cd(dlg, p);
                XClassDelete((XClass*)p);
            }
        }
    }
}

/** @brief 过滤器下拉激活槽：切换选中过滤器并重列文件（对标
 *  QFileDialog::filterSelected + 视图刷新）。 */
static void xff_filterActivated(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    XComboBox* combo;
    if (!dlg || !args) return;
    XVarList_args_1(args, int, index);
    combo = (XComboBox*)xff_childByName(&dlg->m_base, XFF_NAME_FILTERCOMBO);
    if (!combo || index < 0) return;
    {
        const char* text = XComboBox_itemText_2(combo, index);
        XString* sel = NULL;
        /* [Options 消费 2026-11-26] 选中用**原始过滤器**：HideNameFilter
         * Details 下 combo 显示文本是去细节的描述串，按文本反查
         * m_nameFilters 必不命中（Qt useNameFilter(index) 直接取
         * options->nameFilters().at(index)，qfiledialog.cpp:3827-3836）。
         * filterSelected 信号仍按 Qt 的 textActivated 口径发**显示文本**
         * （qcombo 的信号源即显示串，qfiledialog.cpp:3032-3033）。 */
        if (dlg->m_nameFilters &&
            index < (int)XStringList_size_base(
                        (const XContainer*)dlg->m_nameFilters)) {
            const XString* src = (const XString*)(const void*)
                XStringList_at_base((const XVector*)dlg->m_nameFilters, index);
            if (src) sel = XString_create_copy(src);
        }
        if (!sel && text) sel = XString_create_utf8(text);
        if (sel) {
            XFileDialog_selectNameFilter(dlg, sel);
            XClassDelete((XClass*)sel);
        }
        if (text) {
            XString* f = XString_create_utf8(text);
            if (f) {
                XFileDialog_filterSelected_signal(dlg, f);
                XClassDelete((XClass*)f);
            }
        }
    }
    xff_refresh(dlg);
}

/* ---------- 表头段几何镜像 + 排序接线（W10 表头段点击排序） ---------- */

/** @brief 列带几何：显式列宽（XTreeView_columnWidth >0）优先、其余列
 *  均摊剩余宽——与 XTreeWidget 自绘表头/命中同一算法（xtw_columnSpan
 *  为库内 static，镜像承载；常量口径见 XFF_TREE_HEADER_H 注记）。 */
static void xff_treeColumnSpan(const XTreeWidget* view, int column,
                               int width, int* outX, int* outW)
{
    int c;
    int fixedSum = 0;
    int autoCount = 0;
    int autoShare = 0;
    int x = 0;
    if (outX) *outX = 0;
    if (outW) *outW = 0;
    if (!view || column < 0 || width <= 0) return;
    for (c = 0; c < XTreeWidget_columnCount(view); ++c) {
        int w = XTreeView_columnWidth(&view->m_base, c);
        if (w > 0) fixedSum += w;
        else ++autoCount;
    }
    autoShare = (autoCount > 0 && width > fixedSum)
                    ? (width - fixedSum) / autoCount
                    : 0;
    for (c = 0; c <= column && x < width; ++c) {
        int w = XTreeView_columnWidth(&view->m_base, c);
        if (w <= 0) w = autoShare;
        if (c == column) {
            if (outX) *outX = x;
            if (outW) *outW = w;
            return;
        }
        x += w;
    }
}

/** @brief 表头带内段命中反查：命中段号；分隔线 ±3px 拖宽热区返回 -1
 *  （让位 XTreeWidget 自带拖宽手势——段点击与分隔线拖拽语义互斥，
 *  与库侧 qheaderview 边界同款）。零宽列跳过（与绘制同口径）。 */
static int xff_treeSectionAt(const XTreeWidget* view, int x)
{
    int c;
    int cols;
    int viewW;
    if (!view || x < 0) return -1;
    viewW = XWidget_width((XWidget*)view);
    cols = XTreeWidget_columnCount(view);
    for (c = 0; c < cols; ++c) {
        int colX = 0;
        int colW = 0;
        int sep;
        xff_treeColumnSpan(view, c, viewW, &colX, &colW);
        if (colW <= 0) continue;
        if (x < colX || x >= colX + colW) continue;
        sep = colX + colW - 1;
        if (x >= sep - XFF_TREE_HANDLE_HIT && x <= sep + XFF_TREE_HANDLE_HIT)
            return -1;
        return c;
    }
    return -1;
}

/** @brief 排序指示器落表头标签：当前排序列标签尾随方向符（"^"=升序、
 *  "v"=降序），其余列还原基础标签。内置字体 cmap 仅覆盖 ASCII 与 CJK
 *  整形区，U+25B2/U+25BC 三角形无字形（省略号亦遵守同一字体覆盖约束，
 *  见 XCommonStyle_elideText 的 U+2026 → "..." 回退），故以 ASCII 符号承载方向；
 *  setHeaderLabels 内部 XWidget_update 驱动表头即时重绘。 */
static void xff_applySortIndicator(XTreeWidget* view)
{
    static const char* const kBase[3] = { "名称", "大小", "类型" };
    const char* labels[3];
    XString* bufs[3];
    int c;
    if (!view) return;
    for (c = 0; c < 3; ++c) {
        if (c == xff_sortColumn)
            bufs[c] = XString_create_fmt_utf8("%s %s", kBase[c],
                                              xff_sortOrder == 1 ? "v" : "^");
        else
            bufs[c] = XString_create_fmt_utf8("%s", kBase[c]);
        labels[c] = bufs[c] ? XString_toUtf8(bufs[c]) : kBase[c];
    }
    XTreeWidget_setHeaderLabels(view, labels, 3);
    for (c = 0; c < 3; ++c) {
        if (bufs[c]) XClassDelete((XClass*)bufs[c]);
    }
}

/** @brief 表头段点击槽（经 VXFileDialog_eventFilter 拦截承载）：同段
 *  升降交替、新段先升序（对标 Qt QHeaderView::flipSortIndicator——
 *  指示段相同则翻向、不同则重置升序）；随后更新指示器并按新排序态
 *  重列（xff_listDir 源旗标 + 名称列显示序映射，目录恒在文件前）。
 *  越界段（表头三列外）忽略。 */
static void xff_headerClicked(XFileDialog* dlg, int section)
{
    XTreeWidget* view;
    if (!dlg || section < 0 || section > 2) return;
    if (xff_sortColumn == section)
        xff_sortOrder = (xff_sortOrder == 1) ? 0 : 1;
    else {
        xff_sortColumn = section;
        xff_sortOrder = 0;
    }
    view = (XTreeWidget*)xff_childByName(&dlg->m_base, XFF_NAME_VIEW);
    xff_applySortIndicator(view);
    xff_refresh(dlg);
}

/** @brief 搜索框文本变化槽（W10b-4）：记录搜索前缀并重列——刷新装载
 *  与双击映射共用 xff_searchAccept 判定，过滤后行号保持一致。 */
static void xff_searchChanged(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    if (!dlg || !args) return;
    XVarList_args_1(args, const char*, text);
    if (text && text[0]) {
        size_t i;
        for (i = 0; text[i] && i + 1 < sizeof(xff_searchPrefix); ++i)
            xff_searchPrefix[i] = text[i];
        xff_searchPrefix[i] = '\0';
    } else {
        xff_searchPrefix[0] = '\0'; /* 清空恢复全列。 */
    }
    xff_refresh(dlg);
}

/* ---------- accept 校验与结算（对标 QFileDialog::accept） ---------- */

/** @brief 路径存在性（对标 QFileInfo::exists；XFileInfo 静态查询）。 */
static bool xff_pathExists(const XString* path)
{
    return path ? XFileInfo_exists_static(path) : false;
}

/** @brief 路径是否目录（对标 QFileInfo::isDir）。 */
static bool xff_pathIsDir(const XString* path)
{
    XFileInfo* info;
    bool isDir = false;
    if (!path) return false;
    info = XFileInfo_create_2(path);
    if (info) {
        isDir = XFileInfo_isDir(info);
        XClassDelete((XClass*)info);
    }
    return isDir;
}

/** @brief 取路径末段文件名（弹出文案用；对标 QFileInfo::fileName）。 */
static XString* xff_baseName(const XString* path)
{
    const char* utf8;
    const char* slash;
    if (!path) return XString_create();
    utf8 = XString_toUtf8(path);
    slash = utf8 ? XStrrchr(utf8, '/') : NULL;
    return XString_create_utf8(slash ? slash + 1 : (utf8 ? utf8 : ""));
}

/** @brief 「条目未找到」提示（对标 QFileDialogPrivate::itemNotFound，
 *  qfiledialog.cpp:2694-2708：QMessageBox::warning(q, windowTitle,
 *  "%1\nFile/Directory not found.\nPlease verify the correct ... name
 *  was given.")）。仅**真模态 exec 会话**（m_inExec）弹窗——实例
 *  路径 show 后直调 accept（无头/自动化测试）静默跳过（问询弹窗是
 *  exec 阻塞模态循环，无人应答即挂起）；「不关窗」语义由调用方
 *  return 保证，本函数只承担提示呈现。 */
static void xff_itemNotFound(XFileDialog* dlg, const XString* path,
                             bool dirMode)
{
#ifdef XFF_POPUP_ON
    XString* name;
    XString* msg;
    const XString* title;
    if (!dlg || !dlg->m_base.m_inExec ||
        !xff_childByName(&dlg->m_base, XFF_NAME_NAMEEDIT))
        return;
    name = xff_baseName(path);
    msg = XString_create_fmt_utf8(
        "%s\n%s未找到。\n请核实给出的%s名称是否正确。",
        name ? XString_toUtf8(name) : "",
        dirMode ? "目录" : "文件",
        dirMode ? "目录" : "文件");
    title = XWidget_windowTitle((const XWidget*)dlg);
    XMessageBox_warning((XWidget*)dlg,
                        (title && XString_toUtf8(title)) ?
                            XString_toUtf8(title) : "提示",
                        msg ? XString_toUtf8(msg) : "",
                        (int)XDialogButtonBoxStandard_Ok);
    if (name) XClassDelete((XClass*)name);
    if (msg) XClassDelete((XClass*)msg);
#else
    (void)dlg; (void)path; (void)dirMode;
#endif
}

/** @brief 覆盖确认（对标 QFileDialogPrivate::itemAlreadyExists，
 *  qfiledialog.cpp:2711-2724：QMessageBox::warning Yes|No、默认 No，
 *  返回是否覆盖）。非真模态 exec 会话（实例路径 show 后直调 accept、
 *  无头测试；或弹窗模块裁剪）时按已确认处理放行——Qt 自身无控件
 *  路径（!usingWidgets 的 accept 分支）本就无条件收口，拒绝放行会使
 *  无头 AcceptSave 恒不可用。 */
static bool xff_itemAlreadyExists(XFileDialog* dlg, const XString* path)
{
#ifdef XFF_POPUP_ON
    XString* name;
    XString* msg;
    const XString* title;
    if (dlg && dlg->m_base.m_inExec &&
        xff_childByName(&dlg->m_base, XFF_NAME_NAMEEDIT)) {
        XDialogButtonBoxStandardButton res;
        name = xff_baseName(path);
        msg = XString_create_fmt_utf8(
            "%s 已存在。\n要替换它吗？",
            name ? XString_toUtf8(name) : "");
        title = XWidget_windowTitle((const XWidget*)dlg);
        res = XMessageBox_warning_2(
            (XWidget*)dlg,
            (title && XString_toUtf8(title)) ? XString_toUtf8(title) : "提示",
            msg ? XString_toUtf8(msg) : "",
            (int)XDialogButtonBoxStandard_Yes |
                (int)XDialogButtonBoxStandard_No,
            XDialogButtonBoxStandard_No);
        if (name) XClassDelete((XClass*)name);
        if (msg) XClassDelete((XClass*)msg);
        return res == XDialogButtonBoxStandard_Yes;
    }
#else
    (void)dlg; (void)path;
#endif
    return true;
}

/** @brief 递归隐藏子树（输入侧摘除，先子后父）：框架以「隐藏即
 *  摘除」纪律在 setVisible(false) 现场清理焦点/鼠标抓取/隐式抓取
 *  （qt_button_down 口径按压靶）等指向【本控件】的静态登记
 *  （XWidget.c setVisible 隐藏分支 identity 摘除）；容器隐藏只经
 *  propagateVisibility 翻转子控件生效可见位，不做子控件粒度的登记
 *  摘除。平台 ButtonRelease 的 X11 state 仍携带已松开按键位（core
 *  协议实测 Xvfb state=0x100），派发层的按键全松判定不成立，按压靶
 *  在整次点击后长期滞留——故对话框关闭前先逐控件隐藏（此刻子控件
 *  仍生效可见，隐藏分支真实触发），确保随后延迟回收子树时事件层无
 *  任何输入侧静态登记再指向子树成员。必须在 m_visible 仍为 1 时
 *  调用（父对话框未隐藏）；先子后父保证每个控件的隐藏分支都在其
 *  自身 oldVisible=1 的现场执行。 */
static void xff_detachInputRecursive(XWidget* w)
{
    /* [根修 2026-10-27] 原实现"逐控件 setVisible(false)"会把子控件永久
     * 标记为显式隐藏（WA_WState_Hidden），对话框复用时 showChildren 跳过
     * 它们 → 复开空面板（XMessageBox 二次 open 用例实证）。真正需要的
     * 只是"清事件层指向子树的输入侧登记"，与显隐状态无关——改用框架
     * 新增的 XWidget_deactivateInputRegistrations（与析构路径同一份清单，
     * 对标 Qt QWidget::destroy → deactivateWidgetCleanup）。 */
    XWidget_deactivateInputRegistrations(w);
}

/** @brief 结算收口（对标 QFileDialogPrivate::emitFilesSelected
 *  （qfiledialog.cpp:686-692：恒发 filesSelected(files)、仅当
 *  files.size()==1 补发 fileSelected(first)）+ QDialog::accept）。
 *  全部收口路径（确定钮 clicked→xff_acceptSlot、文件双击
 *  xff_viewDoubleClicked→xff_acceptSlot、Directory 确认）的唯一
 *  漏斗：XDialog_accept 前置子树输入侧登记摘除，与取消收口
 *  （xff_rejectSlot）同纪律——确定槽同样运行在真实按压的发射帧内
 *  （按压靶此刻正指向确定钮/文件树条目），对话框关闭+延迟回收后
 *  事件层不得再有登记指向子树成员（X11 ButtonRelease state 带已松
 *  键位使派发层全松判定不成立，按压靶滞留，见 xff_detachInputRecursive
 *  注）。视觉无感：同一次派发内随即关闭对话框，无中间帧。 */
static void xff_emitAndAccept(XFileDialog* self, XStringList* files)
{
    int64_t cnt = files ? XStringList_size_base((const XContainer*)files) : 0;
    XFileDialog_filesSelected_signal(self, files);
    if (cnt == 1) {
        XString* first =
            (XString*)XStringList_at_base((const XVector*)files, 0);
        XFileDialog_fileSelected_signal(self, first);
    }
    xff_detachInputRecursive(&self->m_base.m_base);
    XDialog_accept(&self->m_base);
}

void XFileDialog_accept(XFileDialog* self)
{
    XStringList* files;
    int64_t n;
    int64_t i;
    if (!self) return;
    files = self->m_selectedFiles;
    n = files ? XStringList_size_base((const XContainer*)files) : 0;
    if (n <= 0) return; /* 对标 Qt：files.isEmpty() → return 不收口。 */
    /* [DontResolveSymlinks 接线 2026-11-30；2026-12-10 Unix 语义订正]
     * 结算名单逐条按平台解析（xff_settleResolvePath）：Windows 缺省
     * Canonical（realpath）、设 DontResolveSymlinks 走 Absolute（只归
     * 一化点段）；POSIX Qt 恒不解析 ⇒ 一律 Absolute、选项位无效果。
     * Canonical 失败（保存新名）回落归一绝对路径（Qt 语义落点见该函数
     * 注）。就地覆写原条目（selectedFiles/filesSelected 载荷与静态入口
     * 回读同源同值）。 */
    for (i = 0; i < n; ++i) {
        XString* entry =
            (XString*)XStringList_at_base((const XVector*)files, i);
        XString* resolved = xff_settleResolvePath(self, entry);
        if (resolved && entry) {
            if (XString_compare(resolved, entry) != 0)
                XString_assign(entry, resolved);
        }
        if (resolved) XClassDelete((XClass*)resolved);
    }
    if (self->m_fileMode == XFileDialog_Directory) {
        XString* fn = (XString*)XStringList_at_base((const XVector*)files, 0);
        /* 对标 Qt Directory 分支（qfiledialog.cpp:2729-2743）：不存在
         * → itemNotFound 并 return；非目录 → return 不收口。 */
        if (!xff_pathExists(fn)) {
            xff_itemNotFound(self, fn, true);
            return;
        }
        if (!xff_pathIsDir(fn)) return;
        xff_emitAndAccept(self, files);
        return;
    }
    if (self->m_fileMode == XFileDialog_AnyFile) {
        XString* fn = (XString*)XStringList_at_base((const XVector*)files, 0);
        XStringList* single;
        if (xff_pathIsDir(fn)) {
            /* 对标 Qt：结算名是目录即转入该目录，return 不收口。 */
            XFileDialog_setDirectory(self, fn);
            return;
        }
        /* Qt 对不存在名另有 per-dir maxNameLength 检查
         * （qfiledialog.cpp:2756-2759）；框架无平台名长查询基础设施，
         * 不做（记录）。 */
        if (!xff_pathExists(fn) ||
            (self->m_options &
                 (XFileDialogOptions)XFileDialog_DontConfirmOverwrite) ||
            self->m_acceptMode == XFileDialog_AcceptOpen) {
            /* 无需覆盖确认：Qt 载荷口径为单元素列表（files.first()）。 */
            single = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            if (single) {
                XString* copy = xfiledialog_dupString(fn);
                if (copy) {
                    XStringList_push_back_move_base((XVector*)single, copy);
                    /* `_move` 只转移内容，源壳仍归调用方（本文件其余
                     * push_back_move 站点同一纪律）；漏删即每次 accept
                     * 漏一个 XString（复核意见实测 +104 字节/轮）。 */
                    XClassDelete((XClass*)copy);
                }
                xff_emitAndAccept(self, single);
                XClassDelete((XClass*)single);
            }
            return;
        }
        /* 已存在且要求确认：过 itemAlreadyExists 询问，Yes 才收口。 */
        if (xff_itemAlreadyExists(self, fn)) {
            single = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            if (single) {
                XString* copy = xfiledialog_dupString(fn);
                if (copy) {
                    XStringList_push_back_move_base((XVector*)single, copy);
                    XClassDelete((XClass*)copy); /* 同上游：_move 后删源壳。 */
                }
                xff_emitAndAccept(self, single);
                XClassDelete((XClass*)single);
            }
        }
        return;
    }
    /* ExistingFile / ExistingFiles（qfiledialog.cpp:2778-2796）：逐个
     * 校验存在性，任一不存在即 itemNotFound 并 return 不关窗；命中
     * 目录则转入并 return。全部通过后 emitFilesSelected(files)（多选
     * 只有 filesSelected，单选补发 fileSelected）。 */
    {
        int64_t i;
        for (i = 0; i < n; ++i) {
            XString* fn =
                (XString*)XStringList_at_base((const XVector*)files, i);
            if (!xff_pathExists(fn)) {
                xff_itemNotFound(self, fn, false);
                return;
            }
            if (xff_pathIsDir(fn)) {
                XFileDialog_setDirectory(self, fn);
                return;
            }
        }
        xff_emitAndAccept(self, files);
    }
}

/** @brief 确定槽：结算文件名（默认后缀补全）→ 选中列表 → 转发
 *  XFileDialog_accept 分模式校验/信号/收口（对标 QFileDialog::accept
 *  结算路径；OK 按钮 clicked 的 Direct 槽）。 */
static void xff_acceptSlot(XObject* receiver, XVarList* args)
{
    XFileDialog* dlg = (XFileDialog*)receiver;
    XLineEdit* nameEdit;
    const char* name;
    (void)args;
    if (!dlg) return;
    /* 目录模式（对标 Win10 FOS_PICKFOLDERS / Qt getExistingDirectory）：
     * 底部「文件夹:」只读框点选了子目录名时确认取该子目录（Qt
     * selectedFiles 首项口径）；显示为当前目录名（未点选）时取当前
     * 目录。子目录已不存在则回落当前目录；Esc/取消回传空语义不变。 */
    if (dlg->m_fileMode == XFileDialog_Directory) {
        XLineEdit* nameEdit = (XLineEdit*)xff_childByName(
            &dlg->m_base, XFF_NAME_NAMEEDIT);
        const char* name = nameEdit ? XLineEdit_text(nameEdit) : NULL;
        char cur[256];
        XString* chosen = NULL;
        xff_dirDisplayName(dlg->m_directory, cur, sizeof(cur));
        if (dlg->m_selectedFiles)
            XStringList_clear_base((XContainer*)dlg->m_selectedFiles);
        /* 底部框两类合法载荷（xff_viewClicked 回显口径）：当前目录
         * 显示名（未点选，= cur）或条目全路径（绝对路径，单击回填）。
         * 绝对路径直接结算（可存在才采纳）；相对名按当前目录拼接
         * （手输/历史行为兼容）。 */
        if (name && name[0] && XStrcmp(name, cur) != 0 && dlg->m_directory) {
            XString* sel = (name[0] == '/')
                ? XString_create_utf8(name)
                : xff_joinPath(dlg->m_directory, name);
            if (sel) {
                if (xff_dirUsable(sel))
                    chosen = sel;
                else
                    XClassDelete((XClass*)sel);
            }
        }
        if (!chosen && dlg->m_directory)
            chosen = xfiledialog_dupString(dlg->m_directory);
        if (chosen) {
            XFileDialog_selectFile(dlg, chosen);
            XClassDelete((XClass*)chosen);
        }
        /* 校验+信号+收口统一走 accept 漏斗（Qt Directory 分支：
         * emitFilesSelected + QDialog::accept）。 */
        XFileDialog_accept(dlg);
        return;
    }
    /* [P3-39] ExistingFiles 多选确认：收集**当前视图**（Detail 树 / List
     * 列表，两视图 ExtendedSelection 同设）的选中行——此前只取名称框、
     * 多选被丢弃，看得见的不兑现；逐行按「当前目录 + 条目名」拼全路径
     * 填入 m_selectedFiles → accept 漏斗（其 ExistingFiles 分支已实现
     * 逐个存在性校验与 filesSelected）。行 0 ".. (上级目录)" 跳过；
     * 无选中（视图未建/纯手输名）回落下方名称框路径（Qt 手输名同样
     * 可确认）。 */
    if (dlg->m_fileMode == XFileDialog_ExistingFiles) {
        XAbstractItemView* view = xff_activeView(dlg);
        int* buf = NULL;
        int n = xff_collectSelectedRowsOf(dlg, view, &buf);
        if (n > 0) {
            int i;
            if (!dlg->m_selectedFiles)
                dlg->m_selectedFiles =
                    XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            if (dlg->m_selectedFiles)
                XStringList_clear_base(
                    (XContainer*)dlg->m_selectedFiles);
            for (i = 0; i < n && dlg->m_selectedFiles; ++i) {
                const char* nm = xff_viewRowName(dlg, view, buf[i]);
                XString* full;
                if (!nm || !nm[0] ||
                    XStrcmp(nm, XFF_UPDIR_ROW_TEXT) == 0)
                    continue;
                full = xff_joinPath(dlg->m_directory, nm);
                if (full) {
                    XStringList_push_back_move_base(
                        (XVector*)dlg->m_selectedFiles, full);
                    XClassDelete((XClass*)full);
                }
            }
            XFree_System(buf);
            /* 选中行已收集：校验+信号+收口统一走 accept 漏斗。 */
            XFileDialog_accept(dlg);
            return;
        }
    }
    nameEdit = (XLineEdit*)xff_childByName(&dlg->m_base, XFF_NAME_NAMEEDIT);
    name = nameEdit ? XLineEdit_text(nameEdit) : NULL;
    if (!name || !name[0]) return; /* 无文件名：忽略确认（对标 OK 无效态）。 */
    {
        XString* path;
        /* 底部框绝对路径（xff_viewClicked 单击回显文件全路径/手输绝
         * 对路径）直接结算；相对名按当前目录拼接。 */
        if (name[0] == '/') {
            path = XString_create_utf8(name);
        } else if (dlg->m_acceptMode == XFileDialog_AcceptSave &&
                   dlg->m_defaultSuffix &&
                   !XStrchr(name, '.')) {
            /* 保存模式默认后缀：名称无 '.' 时补 defaultSuffix（对标
             * QFileDialog defaultSuffix 语义；仅相对名补，绝对路径
             * 不改写）。 */
            XString* withSuffix =
                XString_create_fmt_utf8("%s.%s", name,
                                        XString_toUtf8(dlg->m_defaultSuffix));
            path = xff_joinPath(dlg->m_directory,
                                withSuffix ? XString_toUtf8(withSuffix)
                                           : name);
            if (withSuffix) XClassDelete((XClass*)withSuffix);
        } else {
            path = xff_joinPath(dlg->m_directory, name);
        }
        if (path) {
            if (dlg->m_selectedFiles)
                XStringList_clear_base((XContainer*)dlg->m_selectedFiles);
            XFileDialog_selectFile(dlg, path);
            XClassDelete((XClass*)path);
        }
    }
    XFileDialog_accept(dlg);
}

/* xff_detachInputRecursive 定义上移至 xff_emitAndAccept（确定收口唯一
 * 漏斗）之前：2026-10-21 确定路径输入侧摘除补齐——根修原版只在取消槽
 * 前置摘除，真实鼠标点确定钮/文件双击收口留下同类按压靶悬垂洞
 * （XWidget.c:1926-1930 取悬垂按压靶直送 accumulateOffset），收口
 * 纪律与注释见 xff_emitAndAccept 前的 xff_detachInputRecursive。 */

static void xff_rejectSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    if (receiver) {
        /* 取消收口（对标 QDialog::reject = done(Rejected)）前置子树
         * 输入侧登记摘除：取消槽运行在取消钮 clicked(Direct) 发射帧
         * 内（按压靶此刻正指向取消钮），对话框关闭+延迟回收后事件层
         * 不得再有登记指向子树成员（见 xff_detachInputRecursive 注）。
         * 视觉无感：同一次派发内随即关闭对话框，无中间帧。 */
        xff_detachInputRecursive(&((XFileDialog*)receiver)->m_base.m_base);
        XDialog_reject((XDialog*)receiver);
    }
}

/* ---------- 对话框组装与执行 ---------- */

/* 布局句柄集 XFFLayouts 与排空后回收登记表（s_xffPending 多槽/
 * xff_pendingRegister/xff_pendingReclaim）定义于文件头部
 * 「布局句柄集与排空后回收登记」区（VXFileDialog_deinit 析构帧之前，
 * 取消崩溃根修 2026-10-21；P3-37 多槽化见该区块注）。 */

/** @brief 组装文件对话框（静态便捷路径）：创建实例 + 应用静态参数 +
 *  转发 xff_buildInto 装配控件树。[P3-37 拆分 2026-11-12] 原单函数
 *  拆成「建实例 + 装配体」两段：本函数保留静态路径职责（创建 + 应用
 *  caption/fileMode/acceptMode/options/nameFilter/directory 存储
 *  setter），装配改走 xff_buildInto——实例路径（showEvent 首显）与
 *  静态路径共用同一装配体，两条路径共用同一回收纪律
 *  （xff_pendingRegister + 析构帧兑现），杜绝各造一套机件重演 UAF。
 *  @param prefillName 保存模式下预填文件名（可为 NULL）。
 *  @return 对话框指针（调用方以 xff_teardown 回收）；失败 NULL。 */
static XFileDialog* xff_buildDialog(XWidget* parent, const XString* caption,
                                    const XString* dir, const XString* filter,
                                    XFileDialogOptions options,
                                    XFileDialogFileMode fileMode,
                                    XFileDialogAcceptMode acceptMode,
                                    const char* prefillName,
                                    XFFLayouts* ls)
{
    XFileDialog* dlg;
    if (!ls) return NULL;
    /* 跨对话框浏览状态（后退栈/搜索前缀）先清空再装配。仅静态便捷
     * 路径清空：浏览会话态与模态护栏（xff_execActive）属静态模态
     * 生命周期，实例路径 showEvent 装配不得触碰（否则在册护栏被
     * 误清，重入护栏失效）。 */
    xff_browsingStateReset();
    /* 子控件形态：见 XInputDialog 同款注记（单原生窗口模型下窗口
     * 形态首帧 flush 不可靠）。 */
    dlg = XFileDialog_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, parent, 0);
    if (!dlg) return NULL;
    if (caption)
        XWidget_setWindowTitle((XWidget*)dlg, caption);
    XFileDialog_setFileMode(dlg, fileMode);
    XFileDialog_setAcceptMode(dlg, acceptMode);
    XFileDialog_setOptions(dlg, options);
    XFileDialog_setNameFilter(dlg, filter);
    if (dir)
        XFileDialog_setDirectory(dlg, dir);
    /* 控件树装配 + 起始目录缺省（cwd/家目录回退/绝对化）统一在装配
     * 体 xff_buildInto（实例路径 showEvent 首显同一装配体）。 */
    if (!xff_buildInto(dlg, prefillName, ls)) {
        XClassDelete((XClass*)dlg);
        return NULL;
    }
    return dlg;
}

/** @brief 控件树装配体（[P3-37 拆分 2026-11-12]）：接收**已存在**实例
 *  并按实例自身状态（fileMode/options/nameFilters/directory/
 *  labelTexts/history/sidebarUrls）装配 Win10 风格布局：地址行
 *  （←后退 + 上级 + 目录下拉 + 搜索框）→ 主体行（左导航窗格 +
 *  文件列表树）→ 文件名行 → 过滤器行 → 按钮行。静态便捷路径与实例
 *  路径（VXFileDialog_showEvent 首次 SHOW）共用；成功置 m_ffBuilt
 *  幂等闸（重复 SHOW/静态路径二次装配早退）。装配产出的布局句柄
 *  （ls）由调用方经 xff_pendingRegister 登记排空后回收（与静态
 *  teardown 同一收尾纪律）。
 *  @param prefillName 保存模式下预填文件名（静态路径专用；实例路径
 *  传 NULL）。
 *  @return 装配成功 true；dlg/ls 无效或根布局创建失败 false（静态
 *  路径调用方删除实例；实例路径保留实例、下次 SHOW 重试）。 */
static bool xff_buildInto(XFileDialog* dlg, const char* prefillName,
                          XFFLayouts* ls)
{
    XTreeWidget* view;
    const XString* title;
    const char* titleUtf8;
    if (!dlg || !ls) return false;
    ls->root = ls->navRow = ls->bodyRow = NULL;
    ls->filterRow = ls->nameRow = ls->bar = NULL;
    ls->navModel = NULL;
    /* 起始目录缺省为当前目录（对标 QFileDialog 空目录语义；实例
     * 路径未 setDirectory 时与静态路径同口径）。 */
    if (!dlg->m_directory) {
        XString* cwd = XDir_currentPath();
        if (cwd) {
            XFileDialog_setDirectory(dlg, cwd);
            XClassDelete((XClass*)cwd);
        }
    }
    /* 起始目录不可枚举（不存在/不可读，含 currentPath 失败为空）时
     * 回退家目录：地址下拉、m_directory 与列表实际内容保持一致
     * （与 xff_listDir 的枚举回退同一策略；家目录不可用则维持原状）。 */
    if (!dlg->m_directory || !xff_dirUsable(dlg->m_directory)) {
        XString* home = xff_homeDir();
        if (home) {
            XFileDialog_setDirectory(dlg, home);
            XClassDelete((XClass*)home);
        }
    }
    /* 起始目录同样绝对化（demo 便捷路径 "."：首屏地址栏/底部回显/
     * 单击回填/确认结算全路径语义，与 xff_cdEx 同一口径）。 */
    {
        XString* abs0 = xff_absPath(dlg->m_directory);
        if (abs0) {
            XFileDialog_setDirectory(dlg, abs0);
            XClassDelete((XClass*)abs0);
        }
    }
    /* [2026-10-26 竖屏适配] 竖屏屏（高>宽）上各定宽常量柔性化：
     * 导航窗格 120→92、搜索框 150→100、地址下拉 min 280→120、
     * 文件树 min 宽 360→260、文件名框 min 240→150——否则竖屏宽
     * （480-页边距=456）装不下横屏最小宽和，盒布局溢出钳挤。
     * 构建期即取屏向（exec 定尺前，对话框生命周期内屏向不变）。 */
    {
        XScreen* scr = XGuiApplication_primaryScreen();
        XRect sg;
        XMemset(&sg, 0, sizeof(sg));
        if (scr) sg = XScreen_geometry(scr);
        g_ffPortrait = (sg.height > sg.width && sg.width > 0) ? true : false;
    }
    ls->root = XBoxLayout_create(XBoxLayoutDirection_TopToBottom,
                                 (XWidget*)dlg);
    if (!ls->root) return false;
    /* Win10 观感：面板白底 + 输入白底（控件级 palette 覆写，见
     * xff_setRoleColor；标题栏带仍由 XDialog 按其自有口径绘制）。 */
    xff_setRoleColor((XWidget*)dlg, XPaletteColorRole_Window,
                     XFF_WIN10_WHITE);
    xff_setRoleColor((XWidget*)dlg, XPaletteColorRole_Base,
                     XFF_WIN10_WHITE);
    /* 顶部边距按标题栏行高让位（XFF_TB_CONTENT_TOP=28，与 XDialog
     * 标题栏带同键）：子控件形态 + 已设标题时 XDialog 会在面板顶部
     * 绘制标题栏行，地址行若仍按 12 起排会叠上标题带、遮住标题字
     * （活体实证见条目 R1）；无标题保持原 12 边距布局。
     * [P3-37] 标题读实例窗口标题（caption 参数不再下探装配体）。 */
    title = XWidget_windowTitle((const XWidget*)dlg);
    titleUtf8 = title ? XString_toUtf8(title) : NULL;
    XLayout_setContentsMargins((XLayout*)ls->root, 12,
                               (titleUtf8 && titleUtf8[0])
                                   ? XFF_TB_CONTENT_TOP : 12,
                               12, 12);
    XLayout_setSpacing((XLayout*)ls->root, 8);
    /* 行 1：←后退 + 上级 + 目录下拉 + 搜索框（Win10 地址行：后退/上级
     * 导航钮 + 历史地址栏 + 右端搜索，对标 QFileDialog lookInCombo +
     * backButton/upButton 组合 + Win10 搜索框）。Win10 地址行无「目录:」
     * 文字标签，故不再插入（且标签无显式最小宽时在行布局中零宽不可
     * 见）；地址下拉白底（Win10 地址栏白底口径）。 */
    {
        XPushButton* back = XPushButton_create((XWidget*)dlg, 0);
        XPushButton* up = XPushButton_create((XWidget*)dlg, 0);
        XComboBox* combo;
        XLineEdit* search = XLineEdit_create((XWidget*)dlg, 0);
        combo = XComboBox_create((XWidget*)dlg, 0);
        if (combo) {
            xff_setName((XObject*)combo, XFF_NAME_DIRCOMBO);
            XWidget_setMinimumSize((XWidget*)combo, g_ffPortrait ? 120 : 280, 28);
            xff_setRoleColor((XWidget*)combo, XPaletteColorRole_Base,
                             XFF_WIN10_WHITE);
            /* XComboBox 基线焦点策略 NoFocus（类内未设置）——地址栏不可
             * Tab 达。对标 Qt QComboBox 默认 WheelFocus（Tab 可达）：
             * 置 StrongFocus 纳入对话框 Tab 链（Win10 地址栏可达口径）。 */
            XWidget_setFocusPolicy((XWidget*)combo,
                                   XWidgetFocusPolicy_StrongFocus);
        }
        if (up) {
            XAbstractButton_setText_2((XAbstractButton*)up, "上级");
            XWidget_setMinimumSize((XWidget*)up, 64, 28);
            xff_setName((XObject*)up, XFF_NAME_UPBTN);
            XWidget_setVisible((XWidget*)up, true);
            /* 导航钮退出 autoDefault 候选（对标 Qt QFileDialog 的
             * QToolButton 性质）：XDialog 默认按钮遍历按先序收首个
             * m_autoDefault!=Off 的可见按钮，Win10 改造加入的上级/
             * 后退钮排在确定之前——不退出则对话框初始焦点落到上级
             * 钮、Return 派发点上级（后退可用时点后退=回退导航），
             * 文件名框内 Return 无法确认文件（:121 活体 g3/h4 复现）。 */
            up->m_autoDefault = XPushButtonAutoDefault_Off;
        }
        if (back) {
            XAbstractButton_setText_2((XAbstractButton*)back, "←");
            XWidget_setMinimumSize((XWidget*)back, 36, 28);
            xff_setName((XObject*)back, XFF_NAME_BACKBTN);
            XWidget_setVisible((XWidget*)back, true);
            /* 首载后退栈为空：初始即禁用灰化（xff_cdEx 换目录后同步）。 */
            XWidget_setEnabled((XWidget*)back, false);
            /* 同上级钮：后退可用时不得劫持默认按钮遍历/Return 派发。 */
            back->m_autoDefault = XPushButtonAutoDefault_Off;
        }
        if (search) {
            xff_setName((XObject*)search, XFF_NAME_SEARCH);
            XWidget_setMinimumSize((XWidget*)search, g_ffPortrait ? 90 : 130, 24);
            XWidget_setFixedWidth((XWidget*)search, g_ffPortrait ? 100 : 150);
            XLineEdit_setPlaceholderText(search, "搜索");
            /* Win10 搜索框白底（主题 Base #FFFFE0 偏黄，控件级覆写）。 */
            xff_setRoleColor((XWidget*)search, XPaletteColorRole_Base,
                             XFF_WIN10_WHITE);
        }
        ls->navRow = XBoxLayout_create(XBoxLayoutDirection_LeftToRight, NULL);
        if (ls->navRow) {
            if (back) XBoxLayout_addWidget(ls->navRow, (XWidget*)back);
            if (up) XBoxLayout_addWidget(ls->navRow, (XWidget*)up);
            if (combo)
                XBoxLayout_addWidgetEx(ls->navRow, (XWidget*)combo, 1, 0);
            if (search)
                XBoxLayout_addWidget(ls->navRow, (XWidget*)search);
            XBoxLayout_addLayout(ls->root, (XLayout*)ls->navRow);
        }
    }
    /* 行 2：主体行（左导航窗格 + 文件视图容器；Win10 详情视图三列
     * 名称/大小/类型 + 表头，对标 detailMode。目录行大小列留空、
     * 类型列「文件夹」，Qt/Win10 口径）。
     * [B3 filedlg] 文件视图改由 XStackedWidget 双页承载（对标 Qt
     * qFileDialogUi->stackedWidget：page=QFileDialogListView、
     * page_2=QFileDialogTreeView，qfiledialog.ui:180-236）：页序固定
     * 0=List、1=Detail，setViewMode 只切页（qfiledialog.cpp:1651-1661）。
     * 导航窗格固定宽 ~120px，条目为用户可读名，数据侧路径由
     * xff_navEntries 映射，单击即跳转——CWD 无子目录/无匹配文件
     * 时用户仍可经此去桌面/文档/下载等常驻目录）。 */
    view = XTreeWidget_create((XWidget*)dlg, 0);
    if (view) {
        static const char* const kHeaders[3] = { "名称", "大小", "类型" };
        xff_setName((XObject*)view, XFF_NAME_VIEW);
        XWidget_setMinimumSize((XWidget*)view, g_ffPortrait ? 260 : 360, 220);
        /* 多列详情 + 表头（页5 树双列先例同款：setColumnCount +
         * setHeaderLabels；内建桥模型随条目同步，无外部 model）。 */
        XTreeWidget_setColumnCount(view, 3);
        XTreeWidget_setHeaderLabels(view, kHeaders, 3);
        /* 水平滚动条恒关（r1 猎捕 defect#13）。依据：①详情列模型为
         * 名称列自伸展（剩余宽均分）+ 大小/类型定宽，内容宽恒等于视
         * 口宽；②条目视图绘制仅按纵向 offY 平移（XTreeWidget paint
         * 无横向内容平移），横条即便出现也无内容可滚；③基类 AsNeeded
         * 的判定输入是控件全宽（XTreeWidget.c paintEvent setContentSize
         * 上报 r.width），而垂直条显示时视口宽=控件宽-16px 边带，
         * 「内容宽 > 视口宽」恒成立 → 垂直条在显的多条目态（如 /
         * 根目录）必出幻影横条；稀疏目录（如 /home 单条目，垂直条隐
         * 藏）反而没有——实证 b-XFileDialog-根目录-横向滚动条.png 与
         * 长路径-空目录对照图行为分裂。
         * 跨控件根修（contentWidth 按列宽和上报）归 XTreeWidget 属主；
         * 本对话框按上述实际承载能力显式关横条，消除幻影且无功能损失。 */
        XAbstractScrollArea_setHorizontalScrollBarPolicy(
            (XAbstractScrollArea*)&view->m_base.m_base,
            XScrollBarPolicy_AlwaysOff);
    }
    {
        XListView* nav = XListView_create((XWidget*)dlg, 0);
        XStackedWidget* viewStack = NULL;
        XListView* listView = NULL;
        if (nav) {
            XAbstractItemModel* navModel = XAbstractItemModel_create();
            xff_setName((XObject*)nav, XFF_NAME_NAV);
            XWidget_setMinimumSize((XWidget*)nav, g_ffPortrait ? 92 : 120, 220);
            XWidget_setFixedWidth((XWidget*)nav, g_ffPortrait ? 92 : 120);
            if (navModel) {
                XStringList* navNames = NULL;
                XStringList* navPaths = NULL;
                /* 对标 Qt：视图不拥有 model，析构归调用方。 */
                XAbstractItemView_setModel_base((XAbstractItemView*)nav, navModel);
                ls->navModel = navModel;
                /* [P3-44] 条目源=本对话框导航条目（m_sidebarUrls 非空
                 * 时来自该列表，否则内置表）——与点击/高亮解析同源。 */
                xff_navEntries(dlg, &navNames, &navPaths);
                if (navNames && navPaths) {
                    int64_t i, n = XStringList_size_base(
                        (const XContainer*)navNames);
                    XAbstractItemModel_setDimension(navModel, (int)n, 1);
                    for (i = 0; i < n; ++i) {
                        XString* nm = (XString*)(void*)
                            XStringList_at_base((const XVector*)navNames, i);
                        if (nm)
                            XAbstractItemModel_setData_2(
                                navModel, (int)i, 0, XString_toUtf8(nm));
                    }
                }
                if (navNames) XClassDelete((XClass*)navNames);
                if (navPaths) XClassDelete((XClass*)navPaths);
            }
            XWidget_setVisible((XWidget*)nav, true);
        }
        ls->bodyRow = XBoxLayout_create(XBoxLayoutDirection_LeftToRight, NULL);
        if (ls->bodyRow) {
            if (nav) XBoxLayout_addWidget(ls->bodyRow, (XWidget*)nav);
            /* [B3 filedlg] List 视图（对标 QFileDialogListView：
             * 单列图标+文本、SelectRows、Wrapping(true)、ResizeMode(Adjust)，
             * qfiledialog.cpp:4087-4098 + qfiledialog.ui:202 无列定义）。
             * 模型由对话框持有（视图不拥有 model，同导航窗格口径），
             * 按 objectName 取回视图本体。 */
            listView = XListView_create((XWidget*)dlg, 0);
            if (listView) {
                XAbstractItemModel* listModel = XAbstractItemModel_create();
                xff_setName((XObject*)listView, XFF_NAME_LISTVIEW);
                XWidget_setMinimumSize((XWidget*)listView,
                                       g_ffPortrait ? 260 : 360, 220);
                XListView_setViewMode(listView, XListViewViewMode_ListMode);
                XListView_setWrapping(listView, true);
                XListView_setResizeMode(listView, XListViewResizeMode_Adjust);
                XAbstractItemView_setSelectionBehavior(
                    (XAbstractItemView*)listView,
                    XAbstractItemViewSelectionBehavior_SelectRows);
                XAbstractItemView_setEditTriggers(
                    (XAbstractItemView*)listView,
                    XAbstractItemViewEditTrigger_EditKeyPressed);
                if (listModel) {
                    XAbstractItemView_setModel_base(
                        (XAbstractItemView*)listView, listModel);
                    dlg->m_listModel = listModel;
                }
                /* 条目装饰图（目录/文件）：这是**无 provider 时的回落**
                 * 口径——取样式标准位图的 16x16（见 xff_makeStandardIcon，
                 * 含"不得对堆 XImage 调 XPixmap_toImage"的框架缺陷注记）；
                 * 设了 provider 时由 xff_fillListView 优先取 provider 图
                 * （xff_providerEntryIcon）。 */
                if (!dlg->m_listIconDir)
                    dlg->m_listIconDir = xff_makeStandardIcon(
                        dlg, XStyleSP_DirClosedIcon);
                if (!dlg->m_listIconFile)
                    dlg->m_listIconFile = xff_makeStandardIcon(
                        dlg, XStyleSP_FileIcon);
            }
            /* 双视图容器：先加 List（页 0）再加 Detail 树（页 1）——
             * 页序与 qfiledialog.ui page/page_2 一致，viewMode() 由当前
             * 页派生（qfiledialog.cpp:1663-1669）。容器创建失败时回落
             * 单视图（树直接进主体行，等于旧行为）。 */
            viewStack = XStackedWidget_create((XWidget*)dlg, 0);
            if (viewStack) {
                xff_setName((XObject*)viewStack, XFF_NAME_VIEWSTACK);
                XWidget_setMinimumSize((XWidget*)viewStack,
                                       g_ffPortrait ? 260 : 360, 220);
                if (listView)
                    XStackedWidget_addWidget(viewStack, (XWidget*)listView);
                if (view)
                    XStackedWidget_addWidget(viewStack, (XWidget*)view);
            }
            if (viewStack)
                XBoxLayout_addWidgetEx(ls->bodyRow, (XWidget*)viewStack, 1, 0);
            else if (view)
                XBoxLayout_addWidgetEx(ls->bodyRow, (XWidget*)view, 1, 0);
            /* 主体行伸展因子 1：垂直多余空间全部归文件列表（Win10 口
             * 径：列表吸高、底部两行保持紧凑；否则空间均摊、文件名框
             * 被撑到 ~46px 高）。 */
            XBoxLayout_addLayoutEx(ls->root, (XLayout*)ls->bodyRow, 1);
        }
    }
    /* 行 3：文件名编辑。文件模式「文件名(N):」可编辑（Win10 助记样式，
     * 与下行「文件类型(T):」等宽左对齐）；目录模式转「文件夹:」只读
     * 回显当前选中目录（对标 Win10 FOS_PICKFOLDERS 底部所选文件夹名；
     * 点选列表条目由 xff_viewClicked 回填名，换目录由 xff_syncDirBox
     * 随动），不再整行隐藏——Win10 选文件夹时底部恒有所选文件夹名。 */
    {
        XLabel* lb = XLabel_create((XWidget*)dlg, 0);
        XLineEdit* edit;
        bool dirMode = (dlg->m_fileMode == XFileDialog_Directory) ? true
                                                                  : false;
        /* [P3-47] FileName 角色 → 名称标签（显式 setLabelText 优先）；
         * LookIn 角色无对应控件（Win10 地址行无「目录:」标签），保持
         * 只存取。文案规则单一定义在 xff_nameLabelText（运行期
         * setFileMode/setLabelText 复用同一函数）。 */
        XLabel_setText_2(lb, xff_nameLabelText(dlg));
        /* [P3-47 断言可查] 显式 objectName：对齐用例经 findChild 取回，
         * 与其余命名子控件同一口径（Qt 私有子对象命名）。 */
        if (lb) xff_setName((XObject*)lb, XFF_NAME_NAMELABEL);
        /* 标签显式最小宽（与下行「文件类型(T):」等宽，Win10 底部两行
         * 左对齐口径）：无显式最小宽时行布局按零宽摆放、标签不可见。 */
        XWidget_setMinimumSize((XWidget*)lb, XFF_LABEL_COL_WIDTH, 20);
        edit = XLineEdit_create((XWidget*)dlg, 0);
        if (edit) {
            xff_setName((XObject*)edit, XFF_NAME_NAMEEDIT);
            XWidget_setMinimumSize((XWidget*)edit, g_ffPortrait ? 150 : 240, 24);
            /* Win10 文件名框白底（主题 Base 偏黄，控件级覆写）。 */
            xff_setRoleColor((XWidget*)edit, XPaletteColorRole_Base,
                             XFF_WIN10_WHITE);
            if (dirMode) {
                char dbuf[256];
                /* 仅目录模式（Win10 文件夹回显）设只读：文件名框回显当前
                 * 选中目录。ReadOnly 选项**不**设只读——Qt qfiledialog.cpp:
                 * 786-792 只禁 model/newFolder/rename/delete，文件名框
                 * 仍可编辑。 */
                XLineEdit_setReadOnly(edit, true);
                xff_dirDisplayName(dlg->m_directory, dbuf, sizeof(dbuf));
                if (dbuf[0]) XLineEdit_setText(edit, dbuf);
            } else if (prefillName) {
                XLineEdit_setText(edit, prefillName);
            }
        }
        ls->nameRow = XBoxLayout_create(XBoxLayoutDirection_LeftToRight, NULL);
        if (ls->nameRow) {
            if (lb) XBoxLayout_addWidget(ls->nameRow, (XWidget*)lb);
            if (edit) XBoxLayout_addWidgetEx(ls->nameRow, (XWidget*)edit, 1, 0);
            XBoxLayout_addLayout(ls->root, (XLayout*)ls->nameRow);
        }
    }
    /* 行 4：名称过滤器下拉（条目=实例名称过滤器列表，对标 FileType
     * 组合；Win10 助记样式「文件类型(T):」）。过滤器列表非空才装配
     * （静态路径 filter=NULL 时 setNameFilter 清空列表 → 行缺席，
     * 与旧口径一致；实例路径缺省含 "All Files (*)" → 行在场）。 */
    if (dlg->m_nameFilters &&
        XStringList_size_base((const XContainer*)dlg->m_nameFilters) > 0) {
        XLabel* lb = XLabel_create((XWidget*)dlg, 0);
        XComboBox* combo;
        /* [P3-47] FileType 角色 → 类型标签（显式 setLabelText 优先；
         * 文案规则单一定义在 xff_typeLabelText）。 */
        XLabel_setText_2(lb, xff_typeLabelText(dlg));
        /* [P3-47 断言可查] 显式 objectName（同名称标签口径）。 */
        if (lb) xff_setName((XObject*)lb, XFF_NAME_TYPELABEL);
        /* 与上行「文件名(N):」标签等宽（Win10 底部两行左对齐口径）；
         * 无显式最小宽时行布局按零宽摆放、标签不可见。 */
        XWidget_setMinimumSize((XWidget*)lb, XFF_LABEL_COL_WIDTH, 20);
        combo = XComboBox_create((XWidget*)dlg, 0);
        if (combo) {
            xff_setName((XObject*)combo, XFF_NAME_FILTERCOMBO);
            XWidget_setMinimumSize((XWidget*)combo, 300, 26);
            /* Win10 文件类型下拉白底（控件级覆写，同地址栏）。 */
            xff_setRoleColor((XWidget*)combo, XPaletteColorRole_Base,
                             XFF_WIN10_WHITE);
            /* 同地址栏：NoFocus 基线改 StrongFocus，Tab 链可达。 */
            XWidget_setFocusPolicy((XWidget*)combo,
                                   XWidgetFocusPolicy_StrongFocus);
            /* 条目与选中项统一经 xff_rebuildFilterComboItems 落地
             * （setNameFilters/selectNameFilter 运行期复用同一实现）。 */
            xff_rebuildFilterComboItems(dlg);
        }
        ls->filterRow =
            XBoxLayout_create(XBoxLayoutDirection_LeftToRight, NULL);
        if (ls->filterRow) {
            if (lb) XBoxLayout_addWidget(ls->filterRow, (XWidget*)lb);
            if (combo) XBoxLayout_addWidgetEx(ls->filterRow, (XWidget*)combo, 1, 0);
            XBoxLayout_addLayout(ls->root, (XLayout*)ls->filterRow);
        }
    }
    /* 行 5：确定/取消（文本与 XDialogButtonBox 标准一致）。 */
    {
        XPushButton* ok = XPushButton_create((XWidget*)dlg, 0);
        XPushButton* cancel = XPushButton_create((XWidget*)dlg, 0);
        ls->bar = XBoxLayout_create(XBoxLayoutDirection_LeftToRight, NULL);
        if (ls->bar) {
            XBoxLayout_addStretch(ls->bar, 1);
            if (ok) {
                /* 目录模式确认钮「选择文件夹」（对标 Win10
                 * FOS_PICKFOLDERS 与 Qt getExistingDirectory 的 Accept
                 * 标签口径）；应用 setLabelText(Accept) 显式设置优先。
                 * 文案规则单一定义在 xff_acceptLabelText（运行期
                 * setFileMode/setLabelText 复用）。 */
                XAbstractButton_setText_2((XAbstractButton*)ok,
                                          xff_acceptLabelText(dlg));
                XWidget_setMinimumSize((XWidget*)ok, 88, 28);
                xff_setName((XObject*)ok, XFF_NAME_OK);
                /* 确定钮 = 显式默认按钮（对标 QFileDialog 的 Accept 钮
                 * setDefault(true)）：对话框 Return/初始焦点分派不再依
                 * 赖「先序首个 autoDefault 按钮」的插入序偶然性。 */
                XPushButton_setDefault(ok, true);
                XBoxLayout_addWidget(ls->bar, (XWidget*)ok);
                XObject_connect((XObject*)ok,
                                  (size_t)XAbstractButton_clicked_signal,
                                  (XObject*)dlg, xff_acceptSlot,
                                  XConnectionType_Direct);
            }
            if (cancel) {
                /* [P3-47] Reject 角色 → 取消按钮文本（显式 setLabelText
                 * 优先；空串回落缺省「取消」——Qt 空串显示原标签；
                 * 规则单一定义在 xff_rejectLabelText）。 */
                XAbstractButton_setText_2((XAbstractButton*)cancel,
                                          xff_rejectLabelText(dlg));
                XWidget_setMinimumSize((XWidget*)cancel, 88, 28);
                xff_setName((XObject*)cancel, XFF_NAME_CANCEL);
                XBoxLayout_addWidget(ls->bar, (XWidget*)cancel);
                XObject_connect((XObject*)cancel,
                                  (size_t)XAbstractButton_clicked_signal,
                                  (XObject*)dlg, xff_rejectSlot,
                                  XConnectionType_Direct);
            }
            /* 对标 Qt 模态对话框内 Tab 焦点链不越出对话框的窗口级语
               义（详见 XDialogButtonBox.c xdb_relayout 同款注记）：
               显式 Tab 环链把确定/取消围成子树内闭环（夜间台账
               #23/#24 同根防范）。 */
            if (ok && cancel) {
                XWidget_setTabOrder((XWidget*)ok, (XWidget*)cancel);
                XWidget_setTabOrder((XWidget*)cancel, (XWidget*)ok);
            }
            XBoxLayout_addLayout(ls->root, (XLayout*)ls->bar);
        }
    }
    /* 全链显式 Tab 环（对标 Qt QFileDialog：各交互控件均可 Tab 达，
     * 顺序=Win10 视觉序 后退→上级→地址栏→搜索→导航窗格→文件列表→
     * 文件名框→文件类型→确定→取消→回后退）。组合框基线 NoFocus 已
     * 上调 StrongFocus，setTabOrder 要求双端非 NoFocus（XWidget.c
     * :4384 门禁）故置于策略设置之后。单端为 NULL（裁剪/创建失败）
     * 时 setTabOrder 自身返回，链退化文档序。
     * [B3 filedlg] 链中并入 List 视图（隐藏页由焦点候选的显示性过滤
     * 跳过，见 XWidget.c:10047-10076，故两视图同时入链不会把 Tab 送进
     * 不可见页）。 */
    {
        XWidget* back = xff_childByName(&dlg->m_base, XFF_NAME_BACKBTN);
        XWidget* up = xff_childByName(&dlg->m_base, XFF_NAME_UPBTN);
        XWidget* dirCombo = xff_childByName(&dlg->m_base, XFF_NAME_DIRCOMBO);
        XWidget* search = xff_childByName(&dlg->m_base, XFF_NAME_SEARCH);
        XWidget* nav = xff_childByName(&dlg->m_base, XFF_NAME_NAV);
        XWidget* fileList = xff_childByName(&dlg->m_base, XFF_NAME_VIEW);
        XWidget* listView = xff_childByName(&dlg->m_base, XFF_NAME_LISTVIEW);
        XWidget* nameEdit = xff_childByName(&dlg->m_base, XFF_NAME_NAMEEDIT);
        XWidget* filterCombo =
            xff_childByName(&dlg->m_base, XFF_NAME_FILTERCOMBO);
        XWidget* ok = xff_childByName(&dlg->m_base, XFF_NAME_OK);
        XWidget* cancel = xff_childByName(&dlg->m_base, XFF_NAME_CANCEL);
        XWidget_setTabOrder(back, up);
        XWidget_setTabOrder(up, dirCombo);
        XWidget_setTabOrder(dirCombo, search);
        XWidget_setTabOrder(search, nav);
        XWidget_setTabOrder(nav, listView ? listView : fileList);
        if (listView)
            XWidget_setTabOrder(listView, fileList);
        XWidget_setTabOrder(fileList, nameEdit);
        XWidget_setTabOrder(nameEdit, filterCombo);
        XWidget_setTabOrder(filterCombo, ok);
        XWidget_setTabOrder(cancel, back);
    }
    /* 信号挂接（view/combo/导航窗格/上级/后退/搜索槽；接收者均为
     * 对话框，对标 Qt 信号连接）。文件树用自身 itemClicked/
     * itemDoubleClicked（载荷首参恒行号；XTreeView 不发射
     * XAbstractItemView clicked 族）。表头段点击排序：XTreeWidget
     * 自绘表头无 sectionClicked 信号源且指针事件绕过过滤器链，以
     * 实例级虚表接管承载（段点击在 xff_treePressHook 内翻转排序，
     * 分隔线热区放行自带拖宽手势）。 */
    if (view) {
        xff_sortViewInstall(dlg, view);
        XObject_connect((XObject*)view,
                          XSignal(XTreeWidget_itemDoubleClicked_signal),
                          (XObject*)dlg, xff_viewDoubleClicked,
                          XConnectionType_Direct);
        XObject_connect((XObject*)view,
                          XSignal(XTreeWidget_itemClicked_signal),
                          (XObject*)dlg, xff_viewClicked,
                          XConnectionType_Direct);
        /* 基类按压配对锚点：只记时间不动作（见 xff_viewBaseClicked）。 */
        XObject_connect((XObject*)view,
                          (size_t)XAbstractItemView_clicked_signal,
                          (XObject*)dlg, xff_viewBaseClicked,
                          XConnectionType_Direct);
        /* 键盘 Down/Up 等推进 current 行时回填文件名框（交互猎获④；
         * 树键盘路径 xtw_setCurrentRow 内发射，单击选中路径经同一
         * 信号重复回填同值，无副作用）。 */
        XObject_connect((XObject*)view,
                          XSignal(XTreeWidget_currentItemChanged_signal),
                          (XObject*)dlg, xff_viewCurrentChanged,
                          XConnectionType_Direct);
        /* 键盘激活（Return/Enter）：基类 keyPress 在当前行上发射
         * activated(row,col) 后 **ignore**（[B23 base-keys] Qt 非 macOS
         * 口径，qabstractitemview.cpp:2544-2554；文件列表树 XTreeWidget
         * 在自身 keyPress 内 accept 收口——qfiledialog.cpp:4148 同款，
         * 事件不再沿父链到对话框默认按钮路径），故必须在此接线才能
         * 键盘进目录/选文件（对标 Qt activated→QFileDialog）。 */
        XObject_connect((XObject*)view,
                          XSignal(XAbstractItemView_activated_signal),
                          (XObject*)dlg, xff_viewActivated,
                          XConnectionType_Direct);
    }
    /* [B3 filedlg] List 视图信号（XListView 走基类 clicked/doubleClicked/
     * activated，载荷均为 (row,col)）：单击回填、双击激活、Return 激活
     * 与 Detail 树共用同一组槽（qfiledialog.cpp:3037/:3077 两视图各自
     * connect activated→enterDirectory 同口径）。当前行变化经选择模型的
     * currentChanged 回填（列表无 XTreeWidget 式 currentItemChanged 信号）。 */
    {
        XListView* listView = xff_listViewOf(dlg);
        if (listView) {
            XObject_connect((XObject*)listView,
                              XSignal(XAbstractItemView_doubleClicked_signal),
                              (XObject*)dlg, xff_viewDoubleClicked,
                              XConnectionType_Direct);
            XObject_connect((XObject*)listView,
                              XSignal(XAbstractItemView_clicked_signal),
                              (XObject*)dlg, xff_viewClicked,
                              XConnectionType_Direct);
            XObject_connect((XObject*)listView,
                              XSignal(XAbstractItemView_activated_signal),
                              (XObject*)dlg, xff_viewActivated,
                              XConnectionType_Direct);
            {
                XItemSelectionModel* sm = XAbstractItemView_selectionModel(
                    (XAbstractItemView*)listView);
                if (sm)
                    XObject_connect(
                        (XObject*)sm,
                        XSignal(XItemSelectionModel_currentChanged_signal),
                        (XObject*)dlg, xff_viewCurrentChanged,
                        XConnectionType_Direct);
            }
        }
    }
    {
        XListView* nav = (XListView*)xff_childByName(&dlg->m_base,
                                                     XFF_NAME_NAV);
        if (nav) {
            XObject_connect((XObject*)nav,
                              (size_t)XAbstractItemView_clicked_signal,
                              (XObject*)dlg, xff_navClicked,
                              XConnectionType_Direct);
            /* 导航窗格 Return 激活：同 clicked 槽（载荷同为 行,列，
             * xff_navClicked 已按 args_2 解析），键达侧栏跳转对标 Qt。 */
            XObject_connect((XObject*)nav,
                              XSignal(XAbstractItemView_activated_signal),
                              (XObject*)dlg, xff_navClicked,
                              XConnectionType_Direct);
        }
    }
    {
        XPushButton* up = (XPushButton*)xff_childByName(&dlg->m_base,
                                                        XFF_NAME_UPBTN);
        if (up)
            XObject_connect((XObject*)up,
                              (size_t)XAbstractButton_clicked_signal,
                              (XObject*)dlg, xff_upClicked,
                              XConnectionType_Direct);
    }
    {
        XPushButton* back = (XPushButton*)xff_childByName(&dlg->m_base,
                                                          XFF_NAME_BACKBTN);
        if (back)
            XObject_connect((XObject*)back,
                              (size_t)XAbstractButton_clicked_signal,
                              (XObject*)dlg, xff_backClicked,
                              XConnectionType_Direct);
    }
    {
        XLineEdit* search = (XLineEdit*)xff_childByName(&dlg->m_base,
                                                        XFF_NAME_SEARCH);
        if (search)
            XObject_connect((XObject*)search,
                              (size_t)XLineEdit_textChanged_signal,
                              (XObject*)dlg, xff_searchChanged,
                              XConnectionType_Direct);
    }
    {
        XComboBox* combo = (XComboBox*)xff_childByName(&dlg->m_base,
                                                       XFF_NAME_DIRCOMBO);
        if (combo)
            XObject_connect((XObject*)combo,
                              (size_t)XComboBox_activated_signal,
                              (XObject*)dlg, xff_dirActivated,
                              XConnectionType_Direct);
    }
    {
        XComboBox* combo = (XComboBox*)xff_childByName(&dlg->m_base,
                                                       XFF_NAME_FILTERCOMBO);
        if (combo)
            XObject_connect((XObject*)combo,
                              (size_t)XComboBox_activated_signal,
                              (XObject*)dlg, xff_filterActivated,
                              XConnectionType_Direct);
    }
    /* 首次填充：地址下拉历史（P3-45：先按 m_history 逐项插入）+ 当前
     * 目录置顶选中 + 文件列表。条目填充与运行期 setHistory 共用
     * xff_rebuildDirCombo（同一份历史+当前目录口径）。 */
    xff_rebuildDirCombo(dlg);
    /* [P3-46] 装配后把登记的委托接入文件视图（[delegate-gate 2026-11-28]
     * 起同时是**绘制路径**的渲染器：条目内容一律走生效委托，缺省槽亦
     * 消费——委托不再需要覆写 Paint 才参与渲染；此前经 setItemDelegate
     * 登记但未建树的值在此生效）。对标 Qt QFileDialog::setItemDelegate
     * （qfiledialog.cpp:1923-1930）：委托**两视图同设**（listView +
     * treeView，:1928-1929）。 */
    {
        XTreeWidget* view2 = (XTreeWidget*)xff_childByName(&dlg->m_base,
                                                           XFF_NAME_VIEW);
        XListView* list2 = xff_listViewOf(dlg);
        void* reg = xfiledialog_opaqueRecord(dlg, "xgui.itemDelegate");
        if (view2 && reg)
            XAbstractItemView_setItemDelegate((XAbstractItemView*)view2,
                                              reg);
        if (list2 && reg)
            XAbstractItemView_setItemDelegate((XAbstractItemView*)list2,
                                              reg);
    }
    /* [iconProvider] 首装配把 DontUseCustomDirectoryIcons 推给已登记的
     * provider（Qt setOptions 在 usingWidgets() 恒成立的构造期口径，
     * qfiledialog.cpp:794-799）——首轮 xff_refresh 的装饰即按该选项取图。 */
    xff_syncProviderOptions(dlg);
    xff_refresh(dlg);
    /* P0-31：装配完成按当前 fileMode 兑现视图选择模式（实例路径
     * create→setFileMode→首显的兑现点；Qt 首显 createWidgets 后同由
     * setFileMode 调用链应用）。置于置位前执行（本函数按未建树取视图）。 */
    xff_applySelectionMode(dlg);
    /* [B3 filedlg] 装配收尾按当前视图模式落当前页（对标 Qt 首显
     * createWidgets 后 `q->setViewMode(options->viewMode())`，
     * qfiledialog.cpp:3110）。须在 xff_refresh 之后：切页时的选中集合
     * 同步需要两视图已有行。 */
    xff_applyViewMode(dlg);
    /* 幂等闸置位：静态路径与实例路径共用（重复 SHOW/二次装配早退）。 */
    dlg->m_ffBuilt = true;
    return true;
}

/** @brief 实例路径首显装配（[P3-37] 2026-11-12）：首次 SHOW 经共享
 *  装配体 xff_buildInto 懒建控件树（对标 Qt QFileDialogPrivate::
 *  setVisible 在首次显示时 createWidgets()，qfiledialog.cpp:858-881，
 *  createWidgets 调用点 :873）。
 *  @details 实例路径（XFileDialog_create + show/exec）此前只显示空壳
 *  （init 只置状态不建树）。首次 SHOW 装配后布局句柄经
 *  xff_pendingRegister 登记排空后回收（与静态便捷 teardown **同一
 *  收尾纪律**——取消崩溃根修的两条装配路径共用同一机制，实例析构帧
 *  VXFileDialog_deinit 兑现；静态路径的 deleteLater 收口不适用于用户
 *  持有的实例，只登记不收口）。幂等闸 m_ffBuilt 使重复 SHOW 早退，
 *  静态路径（exec 前已装配）同样经闸短路。不触碰浏览会话态/模态护栏
 *  （xff_browsingStateReset 属静态路径生命周期，见 xff_buildDialog
 *  注）。排序虚表接管的属主核对卸载在析构帧（VXFileDialog_deinit）。 */
static void xff_showEnsureBuilt(XFileDialog* dlg)
{
    XFFLayouts ls;
    if (!dlg || dlg->m_ffBuilt) return;
    XMemset(&ls, 0, sizeof(ls));
    if (xff_buildInto(dlg, NULL, &ls))
        xff_pendingRegister(dlg, &ls, false);
}

/** @brief 收尾：对话框子树（含确定/取消钮）与布局句柄、导航模型一律
 *  延迟回收（取消崩溃根修，见文件头「布局句柄集与排空后回收登记」块注）；
 *  浏览会话状态（后退栈/搜索前缀/排序态）随收尾即时清空——对话框已
 *  隐藏且退出模态在册，会话语义已终结，防跨对话框残留。 */
static void xff_teardown(XFileDialog* dlg, XFFLayouts* ls)
{
    /* 入口判空护栏原样保留（gdb 实抓 SIGSEGV 三连复现：XClass_delete_base
     * (object=0x1) ← xff_teardown(dlg=0x0) XFileDialog.c:2831 ←
     * getExistingDirectory :3139）：嵌套模态早退（xff_runDialog 重入
     * 护栏以 *outDlg=NULL 拒绝）时 ls 尚未装配、持未初始化栈垃圾，
     * 解构即崩；且此处绝不可落到 xff_browsingStateReset——那会把
     * 外层 exec 在册的护栏（xff_execActive）与浏览会话态一并清掉。
     * dlg=NULL 的构建失败路径经查无泄漏：xff_buildDialog 入口先清零
     * ls，两处失败返回均在任何布局创建之前，无可回收句柄。 */
    if (!dlg || !ls) return;
    /* 树实例虚表接管还原须在树析构前：延迟回收下此刻树仍存活，还原
     * 实例指向 + 释放克隆表安全；对话框稍后经 DeferredDelete 析构。 */
    xff_sortViewUninstall();
    /* 延迟回收：布局句柄与导航模型登记到对话框析构帧（排空后回收），
     * 对话框子树（含按钮）走 XObject_deleteLater——同步删除会在取消/
     * 确定槽尚未返回、事件派发仍以本子树为靶的窗口内回收控件，下一记
     * 落在对话框区域的输入事件即派发到已释放内存（ASan 实抓：取消钮
     * 释放后 XWidget_accumulateOffset UAF，Windows 必现/Linux 侥幸）。
     * DeferredDelete 的 loopLevel 语义保证析构发生在控制权返回事件循环
     * 之后，析构帧内经 VXFileDialog_deinit→xff_pendingReclaim 兑现
     * 布局/模型（删除序见登记块注）。返回值已在调用方于本函数之前
     * 提取，删除时机不影响结果回读（对标 Qt QDialog::exec 返回后
     * QObject 树的延迟消亡）。 */
    xff_pendingRegister(dlg, ls, true);
    XObject_deleteLater((XObject*)dlg);
    /* 浏览会话态即时清空（原同步删除路径同位清空，语义不变；不再
     * 依赖对话框消亡时机）。 */
    xff_browsingStateReset();
}

/** @brief 模态执行并回收：返回是否接受。 */
static bool xff_exec(XFileDialog* dlg)
{
    if (!dlg) return false;
    /* 尺寸随屏（2026-10-26 竖屏适配）：此前硬编码 680x460，竖屏
     * （480x800 类）被平台层钳到 480 宽而内部布局仍按 680 解算——
     * 正文整体空白（竖屏目验实证）。口径：
     *   横屏：680x460（Win10 幅面同量级），仅对屏幕收敛；
     *   竖屏：宽=屏宽-16、高=屏高 72%（Win10 手机文件对话框满宽
     *   窄高同款），盒布局按实际宽重排，工具栏/列表最小宽相应柔性
     *   化（见 xff_buildDialog 的竖屏分支）。 */
    {
        /* 尺寸取样链：父窗口几何（对话框总在其宿主屏上，最可靠）→
         * 主屏 → 旧幅面兜底。 */
        XRect g;
        int gw = 0, gh = 0;
        int w = 680, h = 460;
        bool portrait = false;
        {
            XWidget* parent = XWidget_parentWidget((XWidget*)dlg);
            if (parent) {
                g = XWidget_geometry(parent);
                gw = g.width;
                gh = g.height;
            }
        }
        if (gw <= 0 || gh <= 0) {
            XScreen* screen = XGuiApplication_primaryScreen();
            if (screen) {
                g = XScreen_geometry(screen);
                gw = g.width;
                gh = g.height;
            }
        }
        if (gw > 0 && gh > 0) {
            portrait = (gh > gw);
            if (portrait) {
                w = gw - 16;
                h = gh * 72 / 100;
                if (w < 320) w = 320;
                if (h < 400) h = 400;
                if (h > gh - 24) h = gh - 24;
            } else {
                if (w > gw - 16) w = gw - 16;
                if (h > gh - 16) h = gh - 16;
            }
        }
        /* 构建期屏向取样兜底（父/屏都不可得时沿用旧幅面）。 */
        if (g_ffPortrait && !portrait) {
            /* 不可得即维持旧幅面：无屏信息时不猜。 */
        }
        XWidget_resize((XWidget*)dlg, w, h);
    }
    xff_centerOnScreen((XWidget*)dlg);
    /* 不预聚焦文件名编辑框（项目口径）：嵌入式软键盘机型上文本框取得
     * 输入焦点即弹软键盘，打开对话框不应强制弹键盘（Qt 桌面
     * QFileDialogPrivate::setVisible 的 show 路径虽有
     * fileNameEdit->setFocus()，但桌面无软键盘无此副作用，不照搬）。
     * 用户点击文件名框经 XLineEdit 点击聚焦自然取焦并弹键盘。焦点
     * 回落到 exec 内 grabInitialFocus 的默认钮（「确定/选择文件夹」，
     * 非文本框故不触发软键盘，回车仍可确认）。 */
    return XDialog_exec(&dlg->m_base) == 1;
}

/** @brief 接受后取首个选中文件路径副本（无选中返回空串）。 */
static XString* xff_firstSelected(const XFileDialog* dlg)
{
    XString* item;
    if (!dlg || !dlg->m_selectedFiles) return XString_create();
    if (XStringList_size_base((const XContainer*)dlg->m_selectedFiles) == 0)
        return XString_create();
    item = (XString*)(void*)XStringList_at_base(
        (const XVector*)dlg->m_selectedFiles, 0);
    return item ? XString_create_copy(item) : XString_create();
}

/** @brief 真实弹窗路径公共主体：组装 → exec → 回收。
 *  @note 模态重入护栏（xff_execActive 注记）：exec 在册期间再入的
 *  便捷调用按取消语义立即返回空（*outDlg=NULL 且 ls 全空——下方
 *  memset；调用方 teardown 判空早退与空结果回读均为安全路径，
 *  修复前 teardown 解构未装配的 ls 即崩，见 xff_teardown 入口注记），
 *  不再叠开第二层对话框。 */
static bool xff_runDialog(XWidget* parent, const XString* caption,
                          const XString* dir, const XString* filter,
                          XFileDialogOptions options,
                          const XString* initialFilter,
                          XFileDialogFileMode fileMode,
                          XFileDialogAcceptMode acceptMode,
                          const char* prefillName, XFileDialog** outDlg,
                          XFFLayouts* outLs)
{
    XFileDialog* dlg;
    bool accepted;
    if (!outDlg || !outLs) return false;
    *outDlg = NULL;
    /* 早退/构建失败路径同样返回全空 ls（未装配即无句柄）：嵌套重入
     * 在 buildDialog 之前即返回，不清零则调用方 teardown 拿到栈垃圾
     * （修复前崩溃根源，见 xff_teardown 入口判空注记）。 */
    XMemset(outLs, 0, sizeof(*outLs));
    if (xff_execActive) return false;
    dlg = xff_buildDialog(parent, caption, dir, filter, options, fileMode,
                          acceptMode, prefillName, outLs);
    if (!dlg) return false;
    /* Qt 静态便捷入口在对话框构造后、exec 前应用非空初始过滤器
     * （qfiledialog.cpp:2143-2144 getOpenFileUrl / :2255-2256
     * getOpenFileUrls / :2486-2487 getSaveFileUrl：
     * `if (selectedFilter && !selectedFilter->isEmpty())
     *      dialog->selectNameFilter(*selectedFilter);`）。
     * 此时控件树已装配，selectNameFilter 内部会同步过滤器下拉并对
     * 列表重滤（xff_refreshFilterUi），与 Qt 的 useNameFilter 等价。 */
    if (initialFilter) {
        const char* initialUtf8 = XString_toUtf8(initialFilter);
        if (initialUtf8 && initialUtf8[0])
            XFileDialog_selectNameFilter(dlg, initialFilter);
    }
    *outDlg = dlg;
    xff_execActive = true;
    accepted = xff_exec(dlg);
    xff_execActive = false;
    return accepted;
}

#endif /* XFILE_ON && XDIR_ON */

/** @brief 创建临时实例并按静态参数应用存储 setter（无模态执行）。
 *  @param initialFilter 初始选中过滤器（Qt 静态入口 `selectedFilter`
 *         输入语义：非空才 selectNameFilter；NULL/空串不改变首条缺省）。 */
static XFileDialog* xfiledialog_tempSetup(XWidget* parent,
                                          const XString* caption,
                                          const XString* dir,
                                          const XString* filter,
                                          XFileDialogOptions options,
                                          const XString* initialFilter)
{
    XFileDialog* dlg = XFileDialog_create(parent, 0);
    if (!dlg) return NULL;
    if (caption)
        XWidget_setWindowTitle((XWidget*)dlg, caption);
    XFileDialog_setDirectory(dlg, dir);
    XFileDialog_setNameFilter(dlg, filter);
    /* 对标 Qt 静态入口：构造后、exec 前应用初始 selectedFilter
     * （qfiledialog.cpp:2143-2144/:2255-2256/:2486-2487）。 */
    if (initialFilter) {
        const char* initialUtf8 = XString_toUtf8(initialFilter);
        if (initialUtf8 && initialUtf8[0])
            XFileDialog_selectNameFilter(dlg, initialFilter);
    }
    XFileDialog_setOptions(dlg, options);
    return dlg;
}

/** @brief getOpenFileName/_3 公共体：GUI 路径建框→（初始过滤器）→exec→
 *  回收；无 GUI 桩路径建临时实例、应用存储 setter 后按桩约定返回默认值。
 *  @param initialFilter Qt 静态入口 `selectedFilter` 的输入选中；NULL 不选。
 *  @param options 选项位集（旧入口传 0；_3 由调用方给）。
 *  @param outDialog 可选回执：仅无 GUI 桩路径回传临时实例（未 exec、未
 *         装配；归调用方，须 XClassDelete）；GUI 路径恒 NULL。
 *  @return 新建路径串（无 GUI/取消为空串），调用方拥有。
 *  @note **出参口径按 Qt 6.8 分两条路**（不许混）：
 *        - GUI 路径：`*selectedFilterIndex` **只在 Accepted 写出**
 *          （qfiledialog.cpp:2146-2148 / :2258-2260 / :2489-2491 的赋值
 *          全在 `if (execResult == QDialog::Accepted)` 内）⇒ 取消/嵌套
 *          重入早退（accepted=false）时**调用方传入值原样保留**；入口处
 *          不再无条件清零（旧实现清零 ⇒ 取消也丢传入值）。
 *        - 无 GUI 桩路径：维持本库自有约定（`_3`/`_4` 回填初始过滤器
 *          在列表中的下标，未命中/未给/建实例失败为 0；旧入口恒 0）。
 *          Qt 的 selectedFilter 是「输入选中 + 输出回填」同一形参，桩
 *          路径没有「用户取消」面，故不套用 Accepted 门。 */
static XString* xfiledialog_getOpenFileNameCore(
    XWidget* parent, const XString* caption, const XString* dir,
    const XString* filter, const XString* initialFilter,
    XFileDialogOptions options, int* selectedFilterIndex,
    XFileDialog** outDialog)
{
    if (outDialog) *outDialog = NULL;
    if (xff_guiReady()) {
#if XFILE_ON && XDIR_ON
        XFileDialog* dlg = NULL;
        XFFLayouts ls;
        bool accepted = xff_runDialog(parent, caption, dir, filter, options,
                                      initialFilter,
                                      XFileDialog_ExistingFile,
                                      XFileDialog_AcceptOpen, NULL,
                                      &dlg, &ls);
        XString* result;
        /* 仅 Accepted 写出（Qt 6.8 同构；取消/嵌套早退 dlg 可为 NULL，
         * 连 xff_selectedFilterIndex 的读取也不发生）。 */
        if (accepted && selectedFilterIndex)
            *selectedFilterIndex = xff_selectedFilterIndex(dlg);
        result = accepted ? xff_firstSelected(dlg) : XString_create();
        xff_teardown(dlg, &ls);
        return result;
#else
        return XString_create(); /* 无 XDir 模块：无法浏览目录。 */
#endif
    }
    /* 无 GUI 环境（无头测试）：返回空串（桩约定）；*selectedFilterIndex
     * 回填初始过滤器在列表中的下标（未命中/未给 0）——桩路径自有约定，
     * 与 GUI 路径的 Accepted 门无关（见函数注）。 */
    {
        XFileDialog* dlg = xfiledialog_tempSetup(parent, caption, dir, filter,
                                                 options, initialFilter);
        XString* result;
        if (!dlg) {
            /* 桩约定：建实例失败按「未给过滤器」写 0（旧入口恒 0 口径），
             * 不静默保留调用方值。 */
            if (selectedFilterIndex) *selectedFilterIndex = 0;
            return XString_create();
        }
        /* 静态入口模式口径与 GUI 路径一致（getOpenFileUrl args.mode =
         * ExistingFile，qfiledialog.cpp:2138）；桩路径旧实现未设（无树
         * 无观察面），_3 的 outDialog 回执需要它。 */
        XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
        if (selectedFilterIndex)
            *selectedFilterIndex = xff_selectedFilterIndex(dlg);
        if (outDialog) {
            *outDialog = dlg; /* 调用方拥有并回收（测试/诊断回执）。 */
            return XString_create();
        }
        result = XString_create();
        XClassDelete(dlg);
        return result;
    }
}

/** @brief getOpenFileNames/_3 公共体（与 getOpenFileName 公共体同构；
 *  结果收集走 ExistingFiles 的 m_selectedFiles）。
 *  @param initialFilter Qt 静态入口 `selectedFilter` 的输入选中；NULL 不选。
 *  @param options 选项位集（旧入口传 0；_3 由调用方给）。
 *  @param outDialog 可选回执：仅无 GUI 桩路径回传临时实例（归调用方）。
 *  @return 新建 XStringList（无 GUI/取消为空列表），调用方拥有。
 *  @note 出参两条路同 getOpenFileName 公共体注：GUI 路径仅 Accepted 写
 *        `*selectedFilterIndex`（qfiledialog.cpp:2258-2260），取消保留
 *        调用方传入值；无 GUI 桩路径维持自有约定（回填初始过滤器下标）。 */
static XStringList* xfiledialog_getOpenFileNamesCore(
    XWidget* parent, const XString* caption, const XString* dir,
    const XString* filter, const XString* initialFilter,
    XFileDialogOptions options, int* selectedFilterIndex,
    XFileDialog** outDialog)
{
    if (outDialog) *outDialog = NULL;
    if (xff_guiReady()) {
#if XFILE_ON && XDIR_ON
        XFileDialog* dlg = NULL;
        XFFLayouts ls;
        bool accepted = xff_runDialog(parent, caption, dir, filter, options,
                                      initialFilter,
                                      XFileDialog_ExistingFiles,
                                      XFileDialog_AcceptOpen, NULL,
                                      &dlg, &ls);
        XStringList* result;
        /* 仅 Accepted 写出（Qt 6.8 同构；取消/嵌套早退 dlg 可为 NULL）。 */
        if (accepted && selectedFilterIndex)
            *selectedFilterIndex = xff_selectedFilterIndex(dlg);
        result = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (accepted && dlg && result && dlg->m_selectedFiles) {
            int64_t i, n = XStringList_size_base(
                (const XContainer*)dlg->m_selectedFiles);
            for (i = 0; i < n; ++i) {
                XString* item = (XString*)(void*)XStringList_at_base(
                    (const XVector*)dlg->m_selectedFiles, i);
                XString* copy = item ? XString_create_copy(item) : NULL;
                if (copy) {
                    XStringList_push_back_move_base((XVector*)result, copy);
                    XClassDelete((XClass*)copy);
                }
            }
        }
        xff_teardown(dlg, &ls);
        return result;
#else
        return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
#endif
    }
    /* 无 GUI 环境（无头测试）：返回空列表（桩约定）；下标回填同单选
     * （桩路径自有约定，与 GUI 路径的 Accepted 门无关）。 */
    {
        XFileDialog* dlg = xfiledialog_tempSetup(parent, caption, dir, filter,
                                                 options, initialFilter);
        XStringList* result =
            XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (dlg) {
            /* 同上：Qt getOpenFileUrls args.mode = ExistingFiles
             * （qfiledialog.cpp:2250）。 */
            XFileDialog_setFileMode(dlg, XFileDialog_ExistingFiles);
            if (selectedFilterIndex)
                *selectedFilterIndex = xff_selectedFilterIndex(dlg);
            if (outDialog) {
                *outDialog = dlg; /* 调用方拥有并回收（测试/诊断回执）。 */
                return result;
            }
            XClassDelete(dlg);
        } else if (selectedFilterIndex) {
            /* 桩约定：建实例失败写 0（同公共体 inception 口径）。 */
            *selectedFilterIndex = 0;
        }
        return result;
    }
}

/** @brief getSaveFileName/_3 公共体：保存模式的 dir 可含文件名（非现存
 *  路径按「父目录 + 预填名」拆分）；其余与打开公共体同构。
 *  @param initialFilter Qt 静态入口 `selectedFilter` 的输入选中；NULL 不选。
 *  @param options 选项位集（DontConfirmOverwrite 由 accept 消费）。
 *  @param outDialog 可选回执：仅无 GUI 桩路径回传临时实例（归调用方）。
 *  @return 新建路径串（无 GUI/取消为空串），调用方拥有。
 *  @note 出参两条路同 getOpenFileName 公共体注：GUI 路径仅 Accepted 写
 *        `*selectedFilterIndex`（qfiledialog.cpp:2489-2491），取消保留
 *        调用方传入值；无 GUI 桩路径维持自有约定（回填初始过滤器下标）。 */
static XString* xfiledialog_getSaveFileNameCore(
    XWidget* parent, const XString* caption, const XString* dir,
    const XString* filter, const XString* initialFilter,
    XFileDialogOptions options, int* selectedFilterIndex,
    XFileDialog** outDialog)
{
    if (outDialog) *outDialog = NULL;
    if (xff_guiReady()) {
#if XFILE_ON && XDIR_ON
        /* 对标 Qt：保存模式下 dir 可含文件名（路径不存在则按
         * "父目录 + 预填名"解释，预填文件名编辑框）。 */
        XFileDialog* dlg = NULL;
        XFFLayouts ls;
        XString* startDir = NULL;
        XString* prefill = NULL;
        const char* dutf;
        const char* slash;
        bool accepted;
        XString* result;
        bool dirIsPath = false;
        if (dir && (dutf = XString_toUtf8(dir)) && dutf[0]) {
            XDir probe;
            XDir_init_2(&probe, dir);
            dirIsPath = XDir_exists_1(&probe);
            XClassDeinit((XClass*)&probe);
            if (!dirIsPath) {
                /* 非现存目录：按“父目录 + 预填文件名”拆分（对标 Qt
                 * getSaveFileName 传入完整文件路径的行为）。 */
                slash = XStrrchr(dutf, '/');
                if (slash && slash != dutf) {
                    startDir = XString_create_fmt_utf8("%.*s",
                                                       (int)(slash - dutf),
                                                       dutf);
                    prefill = XString_create_utf8(slash + 1);
                }
            }
        }
        if (!startDir && dir) {
            startDir = xfiledialog_dupString(dir);
        }
        accepted = xff_runDialog(parent, caption, startDir, filter, options,
                                 initialFilter,
                                 XFileDialog_AnyFile,
                                 XFileDialog_AcceptSave,
                                 prefill ? XString_toUtf8(prefill) : NULL,
                                 &dlg, &ls);
        /* 仅 Accepted 写出（Qt 6.8 同构；取消/嵌套早退 dlg 可为 NULL）。 */
        if (accepted && selectedFilterIndex)
            *selectedFilterIndex = xff_selectedFilterIndex(dlg);
        result = accepted ? xff_firstSelected(dlg) : XString_create();
        if (startDir) XClassDelete((XClass*)startDir);
        if (prefill) XClassDelete((XClass*)prefill);
        xff_teardown(dlg, &ls);
        return result;
#else
        return XString_create(); /* 无 XDir 模块：无法浏览目录。 */
#endif
    }
    /* 无 GUI 环境（无头测试）：返回空串（桩约定）；下标回填初始过滤器
     * （桩路径自有约定，与 GUI 路径的 Accepted 门无关）。 */
    {
        XFileDialog* dlg = xfiledialog_tempSetup(parent, caption, dir, filter,
                                                 options, initialFilter);
        XString* result;
        if (!dlg) {
            /* 桩约定：建实例失败写 0（同公共体 inception 口径）。 */
            if (selectedFilterIndex) *selectedFilterIndex = 0;
            return XString_create();
        }
        /* Qt getSaveFileUrl args.mode = AnyFile（qfiledialog.cpp:2480）；
         * init 缺省同为 AnyFile，显式点名防缺省漂移。 */
        XFileDialog_setFileMode(dlg, XFileDialog_AnyFile);
        XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptSave);
        if (selectedFilterIndex)
            *selectedFilterIndex = xff_selectedFilterIndex(dlg);
        if (outDialog) {
            *outDialog = dlg; /* 调用方拥有并回收（测试/诊断回执）。 */
            return XString_create();
        }
        result = XString_create();
        XClassDelete(dlg);
        return result;
    }
}

XString* XFileDialog_getOpenFileName(XWidget* parent, const XString* caption,
                                     const XString* dir, const XString* filter,
                                     int* selectedFilterIndex)
{
    return xfiledialog_getOpenFileNameCore(parent, caption, dir, filter,
                                           NULL, 0, selectedFilterIndex, NULL);
}

XString* XFileDialog_getOpenFileName_3(XWidget* parent, const XString* caption,
                                       const XString* dir, const XString* filter,
                                       const XString* initialFilter,
                                       int* selectedFilterIndex,
                                       XFileDialog** outDialog)
{
    return xfiledialog_getOpenFileNameCore(parent, caption, dir, filter,
                                           initialFilter, 0,
                                           selectedFilterIndex, outDialog);
}

XString* XFileDialog_getOpenFileName_4(XWidget* parent, const XString* caption,
                                       const XString* dir, const XString* filter,
                                       const XString* initialFilter,
                                       XFileDialogOptions options,
                                       int* selectedFilterIndex,
                                       XFileDialog** outDialog)
{
    /* 纯增量重载：options 原样进公共体（GUI 路径 xff_runDialog →
     * xff_buildDialog 在 :4219 落实；无 GUI 桩路径 xfiledialog_tempSetup
     * 在 :5055 落实）。_3 仍硬传 0，签名/行为不变。 */
    return xfiledialog_getOpenFileNameCore(parent, caption, dir, filter,
                                           initialFilter, options,
                                           selectedFilterIndex, outDialog);
}

XString* XFileDialog_getOpenFileName_2(XWidget* parent, const char* caption,
                                       const char* dir, const char* filter,
                                       int* selectedFilterIndex)
{
    XString* c = caption ? XString_create_utf8(caption) : NULL;
    XString* d = dir ? XString_create_utf8(dir) : NULL;
    XString* f = filter ? XString_create_utf8(filter) : NULL;
    XString* result = XFileDialog_getOpenFileName(parent, c, d, f,
                                                  selectedFilterIndex);
    xfiledialog_freeString(&c);
    xfiledialog_freeString(&d);
    xfiledialog_freeString(&f);
    return result;
}

XStringList* XFileDialog_getOpenFileNames(XWidget* parent,
                                          const XString* caption,
                                          const XString* dir,
                                          const XString* filter,
                                          int* selectedFilterIndex)
{
    /* [P3-39 实化 2026-11-12] 装配 ExistingFiles 真弹窗（对标 Qt
     * getOpenFileNames）：确认时收集树选中行（xff_acceptSlot 的
     * ExistingFiles 分支）→ 逐行「当前目录 + 条目名」拼全路径 →
     * accept 漏斗（逐个存在性校验 + filesSelected）→ 结算进
     * m_selectedFiles。无 GUI 环境仍走桩约定：返回空列表。
     * 公共体见 xfiledialog_getOpenFileNamesCore（_3 复用同一路径）。 */
    return xfiledialog_getOpenFileNamesCore(parent, caption, dir, filter,
                                            NULL, 0, selectedFilterIndex, NULL);
}

XStringList* XFileDialog_getOpenFileNames_3(XWidget* parent,
                                            const XString* caption,
                                            const XString* dir,
                                            const XString* filter,
                                            const XString* initialFilter,
                                            int* selectedFilterIndex,
                                            XFileDialog** outDialog)
{
    return xfiledialog_getOpenFileNamesCore(parent, caption, dir, filter,
                                            initialFilter, 0,
                                            selectedFilterIndex, outDialog);
}

XStringList* XFileDialog_getOpenFileNames_2(XWidget* parent,
                                            const char* caption,
                                            const char* dir,
                                            const char* filter,
                                            int* selectedFilterIndex)
{
    XString* c = caption ? XString_create_utf8(caption) : NULL;
    XString* d = dir ? XString_create_utf8(dir) : NULL;
    XString* f = filter ? XString_create_utf8(filter) : NULL;
    XStringList* result = XFileDialog_getOpenFileNames(parent, c, d, f,
                                                       selectedFilterIndex);
    xfiledialog_freeString(&c);
    xfiledialog_freeString(&d);
    xfiledialog_freeString(&f);
    return result;
}

XString* XFileDialog_getSaveFileName(XWidget* parent, const XString* caption,
                                     const XString* dir, const XString* filter,
                                     int* selectedFilterIndex)
{
    return xfiledialog_getSaveFileNameCore(parent, caption, dir, filter,
                                           NULL, 0, selectedFilterIndex, NULL);
}

XString* XFileDialog_getSaveFileName_3(XWidget* parent, const XString* caption,
                                       const XString* dir, const XString* filter,
                                       const XString* initialFilter,
                                       XFileDialogOptions options,
                                       int* selectedFilterIndex,
                                       XFileDialog** outDialog)
{
    return xfiledialog_getSaveFileNameCore(parent, caption, dir, filter,
                                           initialFilter, options,
                                           selectedFilterIndex, outDialog);
}

XString* XFileDialog_getSaveFileName_2(XWidget* parent, const char* caption,
                                       const char* dir, const char* filter,
                                       int* selectedFilterIndex)
{
    XString* c = caption ? XString_create_utf8(caption) : NULL;
    XString* d = dir ? XString_create_utf8(dir) : NULL;
    XString* f = filter ? XString_create_utf8(filter) : NULL;
    XString* result = XFileDialog_getSaveFileName(parent, c, d, f,
                                                  selectedFilterIndex);
    xfiledialog_freeString(&c);
    xfiledialog_freeString(&d);
    xfiledialog_freeString(&f);
    return result;
}

XString* XFileDialog_getExistingDirectory(XWidget* parent,
                                          const XString* caption,
                                          const XString* dir)
{
    if (xff_guiReady()) {
#if XFILE_ON && XDIR_ON
        /* 对标 Qt getExistingDirectory（Win10 FOS_PICKFOLDERS）：目录
         * 模式 + ShowDirsOnly（列表仅文件夹）+ 底部「文件夹:」只读框
         * + 「选择文件夹」确认钮；确认结算所选子目录或当前目录到
         * selectedFiles（xff_acceptSlot），Esc/取消回传空语义不变。 */
        XFileDialog* dlg = NULL;
        XFFLayouts ls;
        bool accepted = xff_runDialog(parent, caption, dir, NULL,
                                      (XFileDialogOptions)XFileDialog_ShowDirsOnly,
                                      NULL,
                                      XFileDialog_Directory,
                                      XFileDialog_AcceptOpen, NULL,
                                      &dlg, &ls);
        XString* result;
        if (accepted && dlg) {
            /* Qt 口径：selectedFiles 首项优先，空回落当前目录。 */
            result = xff_firstSelected(dlg);
            if (result && XString_toUtf8(result) && XString_toUtf8(result)[0]) {
                /* 已选中：直接采用。 */
            } else {
                /* 无选中/空串/分配失败统一重造回落值。 */
                if (result) XClassDelete((XClass*)result);
                result = dlg->m_directory
                    ? xfiledialog_dupString(dlg->m_directory)
                    : XString_create();
            }
        } else
            result = XString_create();
        xff_teardown(dlg, &ls);
        return result;
#else
        return XString_create(); /* 无 XDir 模块：无法浏览目录。 */
#endif
    }
    /* 无 GUI 环境（无头测试）：返回空串（桩约定）。 */
    {
        XFileDialog* dlg;
        XString* result;
        dlg = xfiledialog_tempSetup(parent, caption, dir, NULL,
                                    (XFileDialogOptions)XFileDialog_ShowDirsOnly,
                                    NULL);
        if (!dlg) return XString_create();
        result = XString_create();
        XClassDelete(dlg);
        return result;
    }
}

XString* XFileDialog_getExistingDirectory_2(XWidget* parent,
                                            const char* caption,
                                            const char* dir)
{
    XString* c = caption ? XString_create_utf8(caption) : NULL;
    XString* d = dir ? XString_create_utf8(dir) : NULL;
    XString* result = XFileDialog_getExistingDirectory(parent, c, d);
    xfiledialog_freeString(&c);
    xfiledialog_freeString(&d);
    return result;
}

/* ==================== URL 静态便捷函数（对标 Qt getOpenFileUrl 族） ====================
 * 本库 URL 以路径字符串承载（selectedUrls 从 selectedFiles 派生、
 * directoryUrl 与 directory 单一事实源同值，P0-41 根修见
 * XFileDialog_setDirectoryUrl 注）：
 * 四个 URL 版便捷函数行为与对应路径版完全一致，仅 API 面对齐 Qt；
 * Qt 尾参 supportedSchemes（协议过滤）无 QUrl/协议设施承载，不提供。 */

XString* XFileDialog_getOpenFileUrl(XWidget* parent, const XString* caption,
                                    const XString* dir, const XString* filter,
                                    int* selectedFilterIndex)
{
    return XFileDialog_getOpenFileName(parent, caption, dir, filter,
                                       selectedFilterIndex);
}

XString* XFileDialog_getOpenFileUrl_2(XWidget* parent, const char* caption,
                                      const char* dir, const char* filter,
                                      int* selectedFilterIndex)
{
    return XFileDialog_getOpenFileName_2(parent, caption, dir, filter,
                                         selectedFilterIndex);
}

XString* XFileDialog_getSaveFileUrl(XWidget* parent, const XString* caption,
                                    const XString* dir, const XString* filter,
                                    int* selectedFilterIndex)
{
    return XFileDialog_getSaveFileName(parent, caption, dir, filter,
                                       selectedFilterIndex);
}

XString* XFileDialog_getSaveFileUrl_2(XWidget* parent, const char* caption,
                                      const char* dir, const char* filter,
                                      int* selectedFilterIndex)
{
    return XFileDialog_getSaveFileName_2(parent, caption, dir, filter,
                                         selectedFilterIndex);
}

XString* XFileDialog_getExistingDirectoryUrl(XWidget* parent,
                                             const XString* caption,
                                             const XString* dir)
{
    return XFileDialog_getExistingDirectory(parent, caption, dir);
}

XString* XFileDialog_getExistingDirectoryUrl_2(XWidget* parent,
                                               const char* caption,
                                               const char* dir)
{
    return XFileDialog_getExistingDirectory_2(parent, caption, dir);
}

XStringList* XFileDialog_getOpenFileUrls(XWidget* parent,
                                         const XString* caption,
                                         const XString* dir,
                                         const XString* filter,
                                         int* selectedFilterIndex)
{
    return XFileDialog_getOpenFileNames(parent, caption, dir, filter,
                                        selectedFilterIndex);
}

XStringList* XFileDialog_getOpenFileUrls_2(XWidget* parent,
                                           const char* caption,
                                           const char* dir,
                                           const char* filter,
                                           int* selectedFilterIndex)
{
    return XFileDialog_getOpenFileNames_2(parent, caption, dir, filter,
                                          selectedFilterIndex);
}

/* ==================== 文件内容便捷函数（对标 Qt getOpenFileContent/
 * saveFileContent） ====================
 * 一次调用完成「选文件→读全部字节」/「选保存位置→写全部字节」。回调为
 * 函数指针+userData 惯例（仿 XHostInfo_Callback/XPermissionCallback）；
 * 字节流经 XFile/XIODevice（XFILE_ON 门控，同真实弹窗的 XDir 门控口径），
 * 路径选择复用本文件真实弹窗（xff_runDialog）。无 GUI 环境（无
 * XCoreApplication 实例，如无头测试）：不弹窗、不回调、不写盘（桩约定：
 * 等效用户取消）。 */

#if XFILE_ON && XDIR_ON

/** @brief 读取文件全部字节（成功返回新建 XByteArray，调用方拥有；
 *  打开/读失败返回 NULL）。 */
static XByteArray* xff_readAllBytes(const XString* path)
{
    XFile* file;
    XByteArray* bytes;
    if (!path) return NULL;
    file = XFile_create_2(path);
    if (!file) return NULL;
    if (!XFile_open_2(file, XIODevice_ReadOnly, 0)) {
        XClassDelete((XClass*)file);
        return NULL;
    }
    bytes = XIODevice_readAll_3((XIODevice*)file);
    XIODevice_close_base((XIODevice*)file);
    XClassDelete((XClass*)file);
    return bytes;
}

/** @brief 保存提示串拆分：现存目录→起始目录（不预填）；非现存路径→
 *  「父目录 + 末段文件名」预填（对标 Qt fileNameHint 语义）；无分隔符→
 *  纯预填名（起始目录交由弹窗 CWD/家目录回退）。与 getSaveFileName 的
 *  dir 拆分同口径（此处 hint 无分隔符时不再按目录解释，预填语义更贴近
 *  Qt）。输出均可为 NULL；返回的串调用方拥有。 */
static void xff_splitSaveHint(const XString* hint, XString** outDir,
                              XString** outPrefill)
{
    const char* utf;
    const char* slash;
    XDir probe;
    bool isDir;
    *outDir = NULL;
    *outPrefill = NULL;
    if (!hint || !(utf = XString_toUtf8(hint)) || !utf[0]) return;
    XDir_init_2(&probe, hint);
    isDir = XDir_exists_1(&probe);
    XClassDeinit((XClass*)&probe);
    if (isDir) {
        *outDir = xfiledialog_dupString(hint);
        return;
    }
    slash = XStrrchr(utf, '/');
    if (slash && slash != utf)
        *outDir = XString_create_fmt_utf8("%.*s", (int)(slash - utf), utf);
    *outPrefill = XString_create_utf8(slash ? slash + 1 : utf);
}

#endif /* XFILE_ON && XDIR_ON */

void XFileDialog_getOpenFileContent(const XString* nameFilter,
                                    XFileDialogFileContentReady ready,
                                    void* userData, XWidget* parent)
{
    if (!ready) return;
    if (xff_guiReady()) {
#if XFILE_ON && XDIR_ON
        XFileDialog* dlg = NULL;
        XFFLayouts ls;
        bool accepted = xff_runDialog(parent, NULL, NULL, nameFilter, 0,
                                      NULL,
                                      XFileDialog_ExistingFile,
                                      XFileDialog_AcceptOpen, NULL,
                                      &dlg, &ls);
        XString* selected = accepted ? xff_firstSelected(dlg) : NULL;
        XByteArray* bytes = selected ? xff_readAllBytes(selected) : NULL;
        if (bytes)
            ready(userData, selected, bytes);
        if (selected) XClassDelete((XClass*)selected);
        if (bytes) XClassDelete((XClass*)bytes);
        xff_teardown(dlg, &ls);
#endif
    }
    /* 无 GUI 环境/无 XFile·XDir：不选文件不回调（等效用户取消）。 */
}

void XFileDialog_getOpenFileContent_2(const char* nameFilter,
                                      XFileDialogFileContentReady ready,
                                      void* userData, XWidget* parent)
{
    XString* f = nameFilter ? XString_create_utf8(nameFilter) : NULL;
    XFileDialog_getOpenFileContent(f, ready, userData, parent);
    xfiledialog_freeString(&f);
}

void XFileDialog_saveFileContent(const XByteArray* content,
                                 const XString* fileNameHint,
                                 XWidget* parent)
{
    if (!content) return;
    if (xff_guiReady()) {
#if XFILE_ON && XDIR_ON
        XFileDialog* dlg = NULL;
        XFFLayouts ls;
        XString* startDir = NULL;
        XString* prefill = NULL;
        XString* target;
        bool accepted;
        xff_splitSaveHint(fileNameHint, &startDir, &prefill);
        accepted = xff_runDialog(parent, NULL, startDir, NULL, 0,
                                 NULL,
                                 XFileDialog_AnyFile,
                                 XFileDialog_AcceptSave,
                                 prefill ? XString_toUtf8(prefill) : NULL,
                                 &dlg, &ls);
        if (startDir) XClassDelete((XClass*)startDir);
        if (prefill) XClassDelete((XClass*)prefill);
        /* 首个选中路径须在 teardown 前取（析构后 m_selectedFiles 失效）。 */
        target = accepted ? xff_firstSelected(dlg) : NULL;
        xff_teardown(dlg, &ls);
        if (target) {
            XFile* file = XFile_create_2(target);
            if (file) {
                if (XIODevice_open_base(
                        (XIODevice*)file,
                        (XIODeviceBaseMode)(XIODevice_WriteOnly |
                                            XIODevice_Truncate |
                                            XIODevice_Create))) {
                    XIODevice_write_2((XIODevice*)file, content);
                    XIODevice_close_base((XIODevice*)file);
                }
                XClassDelete((XClass*)file);
            }
            XClassDelete((XClass*)target);
        }
#endif
    }
    /* 无 GUI 环境/无 XFile·XDir：不选位置不写盘（等效用户取消）。 */
}

void XFileDialog_saveFileContent_2(const XByteArray* content,
                                   const char* fileNameHint,
                                   XWidget* parent)
{
    XString* hint = fileNameHint ? XString_create_utf8(fileNameHint) : NULL;
    XFileDialog_saveFileContent(content, hint, parent);
    xfiledialog_freeString(&hint);
}

/* ==================== 信号 ==================== */

void* XFileDialog_fileSelected_signal(XFileDialog* self, const XString* file)
{
    xfiledialog_emitString(self, (size_t)XFileDialog_fileSelected_signal,
                           file);
    return (void*)(size_t)XFileDialog_fileSelected_signal;
}

void* XFileDialog_filesSelected_signal(XFileDialog* self,
                                       const XStringList* files)
{
    xfiledialog_emitList(self, (size_t)XFileDialog_filesSelected_signal,
                         files);
    return (void*)(size_t)XFileDialog_filesSelected_signal;
}

void* XFileDialog_currentChanged_signal(XFileDialog* self, const XString* path)
{
    xfiledialog_emitString(self, (size_t)XFileDialog_currentChanged_signal,
                           path);
    return (void*)(size_t)XFileDialog_currentChanged_signal;
}

void* XFileDialog_directoryEntered_signal(XFileDialog* self,
                                          const XString* directory)
{
    xfiledialog_emitString(self, (size_t)XFileDialog_directoryEntered_signal,
                           directory);
    return (void*)(size_t)XFileDialog_directoryEntered_signal;
}

void* XFileDialog_filterSelected_signal(XFileDialog* self,
                                        const XString* filter)
{
    xfiledialog_emitString(self, (size_t)XFileDialog_filterSelected_signal,
                           filter);
    return (void*)(size_t)XFileDialog_filterSelected_signal;
}

/* URL 版信号（对标 Qt urlSelected 族；URL 以路径字符串承载，载荷与
 * 非 URL 版同型——见 URL 静态便捷函数区注记）。 */

void* XFileDialog_urlSelected_signal(XFileDialog* self, const XString* url)
{
    xfiledialog_emitString(self, (size_t)XFileDialog_urlSelected_signal,
                           url);
    return (void*)(size_t)XFileDialog_urlSelected_signal;
}

void* XFileDialog_urlsSelected_signal(XFileDialog* self,
                                      const XStringList* urls)
{
    xfiledialog_emitList(self, (size_t)XFileDialog_urlsSelected_signal,
                         urls);
    return (void*)(size_t)XFileDialog_urlsSelected_signal;
}

void* XFileDialog_currentUrlChanged_signal(XFileDialog* self, const XString* url)
{
    xfiledialog_emitString(self, (size_t)XFileDialog_currentUrlChanged_signal,
                           url);
    return (void*)(size_t)XFileDialog_currentUrlChanged_signal;
}

void* XFileDialog_directoryUrlEntered_signal(XFileDialog* self,
                                             const XString* directory)
{
    xfiledialog_emitString(self,
                           (size_t)XFileDialog_directoryUrlEntered_signal,
                           directory);
    return (void*)(size_t)XFileDialog_directoryUrlEntered_signal;
}


/* ==================== 非阻塞打开（[P3-38] 对标 QFileDialog::open） ====================
 * Qt：open(receiver, member) 按文件模式连接完成信号——fileMode 是
 * ExistingFiles 时连 filesSelected(QStringList)，否则 fileSelected(
 * QString)（qfiledialog.cpp 与头文档同口径）；对话框关闭时自动断开
 * （QDialog::open 的 receiverToDisconnectOnClose）。C 无签名反射 ⇒
 * urlPayload 显式指定路径/URL 变体（载荷同为路径串）。 */

static void xff_openFinishedSlot(XObject* receiver, XVarList* args);

/** @brief open_2 收口清理：断开临时连接与 finished 监视连接并清空
 *  记录字段。任何关闭收口路径（确定/取消/Esc/[×]）经 XDialog_done
 *  发射 finished → 内部监视槽进入本函数（XMessageBox openCleanup
 *  同款「超出 Qt 严格对等的健壮性收口」：关闭路径自身不断开，此处
 *  按头文件契约补齐）。未 open 过或已清理时空操作（幂等）。 */
static void xff_openCleanup(XFileDialog* dlg)
{
    if (!dlg) return;
    if (dlg->m_openReceiver && dlg->m_openMember && dlg->m_openSignal)
        XObject_disconnect((XObject*)dlg, dlg->m_openSignal,
                             dlg->m_openReceiver, dlg->m_openMember);
    XObject_disconnect((XObject*)dlg,
                         (size_t)XDialog_finished_signal, (XObject*)dlg,
                         xff_openFinishedSlot);
    dlg->m_openReceiver = NULL;
    dlg->m_openMember = NULL;
    dlg->m_openSignal = 0;
}

/** @brief open_2 的 finished 监视槽：对话框任一关闭收口（done 发射
 *  finished，在 accepted/rejected 之后）断开 open 连接——载荷信号
 *  （fileSelected/filesSelected）先于 finished 到达，receiver 恰好
 *  收到一次收口载荷。 */
static void xff_openFinishedSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    if (receiver) xff_openCleanup((XFileDialog*)receiver);
}

void XFileDialog_open_2(XFileDialog* self, XObject* receiver,
                        XSlotFunc1 member, bool urlPayload)
{
    size_t signal;
    if (!self || !member) return;
    /* 重复 open 防叠连（XMessageBox_open_2/XColorDialog_open_2 同款）：
     * 旧记录尚存时先断开旧连接（disconnect_1 移除全部匹配），再落新
     * 记录。 */
    if (self->m_openReceiver || self->m_openMember || self->m_openSignal)
        xff_openCleanup(self);
    /* 按 fileMode 选信号（Qt 文档同口径）+ urlPayload 选变体。 */
    signal = (self->m_fileMode == XFileDialog_ExistingFiles)
        ? (urlPayload ? (size_t)XFileDialog_urlsSelected_signal
                      : (size_t)XFileDialog_filesSelected_signal)
        : (urlPayload ? (size_t)XFileDialog_urlSelected_signal
                      : (size_t)XFileDialog_fileSelected_signal);
    self->m_openReceiver = receiver;
    self->m_openMember = member;
    self->m_openSignal = signal;
    if (receiver)
        XObject_connect((XObject*)self, signal, receiver, member,
                          XConnectionType_Direct);
    /* finished 监视连接：任何关闭收口自动断开 open 连接（记录信号
     * id 而非重推 fileMode——open 后改 fileMode 不影响断开正确性）。 */
    XObject_connect((XObject*)self, (size_t)XDialog_finished_signal,
                      (XObject*)self, xff_openFinishedSlot,
                      XConnectionType_Direct);
    /* 对标 QDialog::open：窗口模态显示并立即返回（XMessageBox_open_2
     * 同款收口：经基类 XDialog_open 承载窗口模态改写/居中/置顶/模态
     * 门全套）。 */
    XDialog_open(&self->m_base);
}

/* ==================== Task 2.21 回检补齐：URL/过滤/历史/状态 API ========== */

XStringList* XFileDialog_selectedUrls(const XFileDialog* self)
{
    return XFileDialog_selectedFiles(self);
}

/* [P0-41 根修 2026-11-12] URL 与目录为**单一事实源**（此前 m_directoryUrl
 * 独立存储、与 m_directory 互不联动，两字段可永久矛盾）：Qt 只有一个
 * 事实源——setDirectoryUrl 对本地 URL 直接 setDirectory
 * （qfiledialog.cpp:1031-1038），directoryUrl 由 directory().absolutePath()
 * 派生（:1040-1044）。X 侧 URL 恒为路径串（无 QUrl 设施），故
 * m_directoryUrl 字段整体移除（XFileDialog.h 同步），directoryUrl()
 * 即 directory() 的同值副本。 */

void XFileDialog_setDirectoryUrl(XFileDialog* self, const XString* directory)
{
    /* 对标 Qt：本地 URL 直接 setDirectory（qfiledialog.cpp:1031-1038）。 */
    XFileDialog_setDirectory(self, directory);
}

XString* XFileDialog_directoryUrl(const XFileDialog* self)
{
    /* 由 directory 派生（Qt QUrl::fromLocalFile(directory().absolutePath())
     * 的路径串等价物）；与 directory() 恒同值。 */
    return self ? xfiledialog_dupString(self->m_directory) : XString_create();
}

void XFileDialog_selectUrl(XFileDialog* self, const XString* url)
{
    const char* utf8;
    if (!self || !url) return;
    utf8 = XString_toUtf8(url);
    if (!utf8 || !utf8[0]) return; /* Qt selectUrl 对无效/空 URL 直接忽略。 */
    /* [P0-42 根修 2026-11-12] 一行转发 selectFile（对标 Qt 本地 URL →
     * selectFile(url.toLocalFile())，qfiledialog.cpp:1099-1112）：相对名
     * 按当前目录补全为绝对路径、绝对名同时把 directory 切到其父目录，
     * 替换语义与 selectFile 完全一致。X 侧 URL 恒为路径串，不做
     * toLocalFile 转换。旧实现只把原串 push 进选中表（不解析相对名、
     * 不切目录），与 Qt 行为相悖且注释错记为已转发。 */
    XFileDialog_selectFile(self, url);
}

void XFileDialog_setFilter(XFileDialog* self, int filters)
{
    /* 对标 QFileDialog::setFilter(QDir::Filters)（qfiledialog.h:94-95）：
     * 存目录枚举位标志（XDirFilter 位域），非文本通配过滤器——文本
     * 过滤器走 setNameFilter/setNameFilters。位集真实接进枚举
     * （xff_listDir 合并式，见其头注）。 */
    if (!self) return;
    self->m_dirFilters = filters;
#if XFILE_ON && XDIR_ON
    /* 控件树已装配：立即按新过滤位重列（Qt setFilter 即刷新视图；
     * 否则位集要到下一次导航才可见＝「选了不兑现」）。 */
    if (self->m_ffBuilt) {
        XTreeWidget* view = xff_viewOf(self);
        if (view) xff_refresh(self);
    }
#endif
}

int XFileDialog_filter(const XFileDialog* self)
{
    return self ? self->m_dirFilters : 0;
}

/* ==================== MIME 过滤器（内置表，对标 QMimeDatabase） ====================
 * Qt 6.8.3 qfiledialog.cpp:1531-1544 的 nameFilterForMime：
 *   QMimeType mime = QMimeDatabase().mimeTypeForName(mimeType);
 *   - 无效 MIME        → 空串（调用方 setMimeTypeFilters :1567-1570 丢弃）；
 *   - mime.isDefault() → tr("All files (*)")（application/octet-stream，
 *                        :1536-1537）；
 *   - 其余             → comment() + " (" + globPatterns().join(' ') + ")"。
 * 本库无 QMimeDatabase ⇒ 内置「MIME → 注释 + 通配」表（任务口径至少
 * image/*、text/html、application/octet-stream；image/* 是 Qt 的
 * QMimeDatabase 不认的分组写法，本表按分组条目承载）。表外 MIME 生成空串
 * ⇒ 与 Qt 的 invalid 分支同款（不进 nameFilters，但原列表仍登记进
 * mimeTypeFilters()）。通配串空格分隔，与 Qt globPatterns().join(' ')
 * 同形（xff_filterPatterns 按 " ;," 切分，两侧兼容）。
 * 注：本节函数在 XFILE_ON/XDIR_ON 门之外（头文件 API 无该门）⇒ 不复用
 * 门内的 xff_filterDisplayText/xff_asciiLower，去细节与大小写归一在本节
 * 就地实现（口径逐条引 Qt 行号）。 */
typedef struct XFFMimeFilterEntry
{
    const char* mime;      /**< MIME 名（小写）。 */
    const char* comment;   /**< 过滤器描述（Qt QMimeType::comment()）。 */
    const char* patterns;  /**< 通配模式（空格分隔，Qt globPatterns()）。 */
} XFFMimeFilterEntry;

static const XFFMimeFilterEntry xff_mimeTable[] =
{
    { "text/plain", "Text files", "*.txt *.text" },
    { "text/html", "HTML files", "*.html *.htm" },
    { "text/css", "CSS files", "*.css" },
    { "text/xml", "XML files", "*.xml" },
    { "application/json", "JSON files", "*.json" },
    { "application/pdf", "PDF files", "*.pdf" },
    { "application/zip", "ZIP files", "*.zip" },
    { "image/*", "Images", "*.png *.jpg *.jpeg *.bmp *.gif *.webp *.svg" },
    { "image/png", "PNG images", "*.png" },
    { "image/jpeg", "JPEG images", "*.jpg *.jpeg" },
    { "image/gif", "GIF images", "*.gif" },
    { "image/bmp", "BMP images", "*.bmp" },
    { "image/svg+xml", "SVG images", "*.svg" },
    { "application/octet-stream", "All files", "*" }
};

/** @brief ASCII 小写（MIME 名大小写不敏感；QMimeDatabase 同款归一）。 */
static char xff_mimeLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/** @brief 内置表查 MIME（大小写不敏感；未命中 NULL）。 */
static const XFFMimeFilterEntry* xff_mimeEntry(const char* mimeUtf8)
{
    size_t i, n = sizeof(xff_mimeTable) / sizeof(xff_mimeTable[0]);
    if (!mimeUtf8 || !mimeUtf8[0]) return NULL;
    for (i = 0; i < n; ++i) {
        const char* a = xff_mimeTable[i].mime;
        const char* b = mimeUtf8;
        while (*a && *b && xff_mimeLower(*a) == xff_mimeLower(*b)) {
            ++a;
            ++b;
        }
        if (*a == '\0' && *b == '\0') return &xff_mimeTable[i];
    }
    return NULL;
}

/** @brief 按 MIME 生成名称过滤器串（对标 nameFilterForMime，
 *  qfiledialog.cpp:1531-1544）。未识别 MIME 返回空 XString（调用方按首
 *  字符判空），与 Qt 返回空 QString 同款。 */
static XString* xff_nameFilterForMime(const XString* mime)
{
    const XFFMimeFilterEntry* entry;
    char buf[256];
    if (!mime) return XString_create();
    entry = xff_mimeEntry(XString_toUtf8(mime));
    if (!entry) return XString_create();
    XSnprintf(buf, sizeof(buf), "%s (%s)", entry->comment, entry->patterns);
    return XString_create_utf8(buf);
}

void XFileDialog_setMimeTypeFilters(XFileDialog* self,
                                    const XStringList* filters)
{
    XStringList* nameFilters;
    int64_t i, n;
    if (!self) return;
    /* 对标 qfiledialog.cpp:1563-1574：逐 MIME 生成名称过滤器 → setNameFilters
     * （整体替换并选中首条，:1437）→ 再把**原 MIME 列表**记进 options
     * （:1573 在 setNameFilters 之后 ⇒ 表外 MIME 仍留在 mimeTypeFilters()，
     * 只是不产生名称过滤器）。 */
    nameFilters = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    n = filters ? XStringList_size_base((const XContainer*)filters) : 0;
    for (i = 0; i < n; ++i) {
        const XString* mime = (const XString*)(const void*)
            XStringList_at_base((const XVector*)filters, i);
        XString* text;
        if (!mime) continue;
        text = xff_nameFilterForMime(mime);
        if (text) {
            const char* utf8 = XString_toUtf8(text);
            if (utf8 && utf8[0]) {
                XString* copy = XString_create_copy(text);
                if (copy) {
                    XStringList_push_back_move_base((XVector*)nameFilters,
                                                    copy);
                    XClassDelete((XClass*)copy);
                }
            }
            XClassDelete((XClass*)text);
        }
    }
    if (nameFilters) {
        XFileDialog_setNameFilters(self, nameFilters);
        XClassDelete((XClass*)nameFilters);
    }
    if (self->m_mimeTypeFilters)
        XClassDelete((XClass*)self->m_mimeTypeFilters);
    self->m_mimeTypeFilters = filters
        ? XStringList_create_copy(filters) : NULL;
}

XStringList* XFileDialog_mimeTypeFilters(const XFileDialog* self)
{
    if (!self || !self->m_mimeTypeFilters)
        return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    return XStringList_create_copy(self->m_mimeTypeFilters);
}

void XFileDialog_selectMimeTypeFilter(XFileDialog* self,
                                      const XString* filter)
{
    XString* text;
    if (!self) return;
    /* 对标 qfiledialog.cpp:1593-1610：先记 options->setInitiallySelected
     * MimeTypeFilter(filter)，随后仅在 nameFilterForMime 非空时
     * selectNameFilter（未知 MIME 不改当前名称过滤器）。 */
    xfiledialog_freeString(&self->m_selectedMimeTypeFilter);
    self->m_selectedMimeTypeFilter = xfiledialog_dupString(filter);
    text = xff_nameFilterForMime(filter);
    if (!text) return;
    {
        const char* utf8 = XString_toUtf8(text);
        if (utf8 && utf8[0])
            XFileDialog_selectNameFilter(self, text);
    }
    XClassDelete((XClass*)text);
}

XString* XFileDialog_selectedMimeTypeFilter(const XFileDialog* self)
{
    int64_t i, n;
    const char* sel;
    if (!self || !self->m_mimeTypeFilters || !self->m_selectedNameFilter)
        return XString_create();
    n = XStringList_size_base((const XContainer*)self->m_mimeTypeFilters);
    if (n <= 0) return XString_create();
    sel = XString_toUtf8(self->m_selectedNameFilter);
    if (!sel || !sel[0]) return XString_create();
    /* 对标 qfiledialog.cpp:1616-1635：由当前选中名称过滤器反推 MIME——
     * 逐条重生成候选串；HideNameFilterDetails 置位时按 qt_strip_filters
     * 去细节后再比较（:1627-1630）。未命中返回空串（Qt null QString）。 */
    for (i = 0; i < n; ++i) {
        const XString* mime = (const XString*)(const void*)
            XStringList_at_base((const XVector*)self->m_mimeTypeFilters, i);
        XString* text;
        const char* shown;
        char dbuf[256];
        if (!mime) continue;
        text = xff_nameFilterForMime(mime);
        if (!text) continue;
        shown = XString_toUtf8(text);
        if (shown && XFileDialog_testOption(
                         self, XFileDialog_HideNameFilterDetails)) {
            const char* lparen = XStrchr(shown, '(');
            if (lparen) {
                size_t len = (size_t)(lparen - shown);
                while (len > 0 &&
                       (shown[len - 1] == ' ' || shown[len - 1] == '\t'))
                    --len;
                if (len > 0 && len < sizeof(dbuf)) {
                    XMemcpy(dbuf, shown, len);
                    dbuf[len] = '\0';
                    shown = dbuf;
                }
            }
        }
        if (shown && XStrcmp(shown, sel) == 0) {
            XString* out = XString_create_copy(mime);
            XClassDelete((XClass*)text);
            return out ? out : XString_create();
        }
        XClassDelete((XClass*)text);
    }
    return XString_create();
}

void XFileDialog_setHistory(XFileDialog* self, const XStringList* history)
{
    if (!self) return;
    if (self->m_history)
        XClassDelete((XClass*)self->m_history);
    self->m_history = history
        ? XStringList_create_copy(history) : NULL;
#if XFILE_ON && XDIR_ON
    /* 已装配：地址下拉重建（Qt setHistory :1867-1872 →
     * QFileDialogComboBox::setHistory :1874-1887；history() 读 combo
     * 历史 :1897，再按 :1899-1902 补当前根目录）。 */
    if (self->m_ffBuilt)
        xff_rebuildDirCombo(self);
#endif
}

XStringList* XFileDialog_history(const XFileDialog* self)
{
    XStringList* out;
    const char* dirUtf8;
    if (!self)
        return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    /* 对标 QFileDialog::history（qfiledialog.cpp:1892-1903）：
     *   currentHistory = lookInCombo->history();
     *   newHistory = <当前根目录>;
     *   if (!currentHistory.contains(newHistory))
     *       currentHistory << newHistory;
     * 前置门是 Qt 的 `if (!d->usingWidgets()) return QStringList();`，而
     * usingWidgets() = `!nativeDialogInUse && qFileDialogUi`
     * （qfiledialog.cpp:710-713）。**本库恒走控件路径**（无原生对话框：
     * DontUseNativeDialog 位仅承载，见 xff_applyOptionsUi 注记）⇒ 该门
     * 恒真，本函数不再按 m_ffBuilt 分叉（旧实现未首显时只回读 m_history
     * 而不追加当前目录，与「无原生路径 ⇒ usingWidgets() 恒真」相悖）。
     * 单一事实源：`m_history` 即 lookInCombo->history() 的存储面，
     * `m_directory` 即 rootIndex 路径（X 路径串统一 '/'，不做
     * QDir::toNativeSeparators 转换）。
     * 追加按值判重（QStringList::contains 语义，大小写敏感）。 */
    out = self->m_history
        ? XStringList_create_copy(self->m_history)
        : XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!out) return out;
    dirUtf8 = self->m_directory ? XString_toUtf8(self->m_directory) : NULL;
    if (dirUtf8 && dirUtf8[0] &&
        !XStringList_contains_utf8(out, dirUtf8, XChar_CaseSensitive))
        XStringList_push_back_utf8(out, dirUtf8);
    return out;
}

void XFileDialog_setSidebarUrls(XFileDialog* self, const XStringList* urls)
{
    if (!self) return;
    if (self->m_sidebarUrls)
        XClassDelete((XClass*)self->m_sidebarUrls);
    self->m_sidebarUrls = urls
        ? XStringList_create_copy(urls) : NULL;
#if XFILE_ON && XDIR_ON
    /* 已装配：导航窗格模型重建（Qt setSidebarUrls →
     * QFileDialogUi::sidebar->setUrls，qfiledialog.cpp:401-406；
     * restoreState 也经本 setter 兑现）。 */
    if (self->m_ffBuilt)
        xff_rebuildNav(self);
#endif
}

XStringList* XFileDialog_sidebarUrls(const XFileDialog* self)
{
    if (!self || !self->m_sidebarUrls)
        return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    return XStringList_create_copy(self->m_sidebarUrls);
}

void XFileDialog_setSupportedSchemes(XFileDialog* self,
                                     const XStringList* schemes)
{
    if (!self) return;
    if (self->m_supportedSchemes)
        XClassDelete((XClass*)self->m_supportedSchemes);
    self->m_supportedSchemes = schemes
        ? XStringList_create_copy(schemes) : NULL;
}

XStringList* XFileDialog_supportedSchemes(const XFileDialog* self)
{
    if (!self || !self->m_supportedSchemes)
        return XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    return XStringList_create_copy(self->m_supportedSchemes);
}

/* ==================== saveState/restoreState（[P3-41/42] 私有格式）
 * 用 XDataStream 序列化原语组**私有格式**。@warning **不是** Qt
 * QFileDialog::saveState 的 0xbe/版本 4 blob——Qt 侧是
 * QFileDialogPrivate::saveState 的私有线格式（qfiledialog.cpp:425-458），
 * 与本格式双向不兼容，不得与 Qt 产物互换（跨库本无兼容契约）。
 * 线格式（XDataStream 大端缺省）：
 *   int32   魔数 'XFD1'（0x58 0x46 0x44 0x31）
 *   uint32  格式版本（当前 1）
 *   int32   viewMode
 *   string  directory（Qt QDataStream 线格式字符串）
 *   int32   history 条数 + N 条 string
 *   int32   sidebarUrls 条数 + N 条 string
 *   bytearray 表头状态（XHeaderView_saveState 产物；未建树时空承载）
 * restoreState 校验先行：魔数/版本不符或流读失败整体拒绝（同
 * XHeaderView_restoreState 的不做部分恢复口径）。 ==================== */

#define XFF_STATE_MAGIC   ((int32_t)0x58464431) /* 大端写出即 'XFD1'。 */
#define XFF_STATE_VERSION ((uint32_t)1)

#if XFILE_ON && XDIR_ON
/** @brief 取已装配的文件列表树（未建树返回 NULL；const 入口的借用
 *  查询——仅读不改）。 */
static XTreeWidget* xff_viewOf(const XFileDialog* dlg)
{
    if (!dlg) return NULL;
    return (XTreeWidget*)xff_childByName(&((XFileDialog*)dlg)->m_base,
                                         XFF_NAME_VIEW);
}

/** @brief 按 fileMode 应用视图选择模式（P0-31，2026-11-13）。
 *  对标 Qt setFileMode 的选择模式分支（qfiledialog.cpp:1694-1702）：
 *  ExistingFiles→QAbstractItemView::ExtendedSelection，其余
 *  （AnyFile/ExistingFile/Directory）→SingleSelection；Qt 原文对
 *  listView/treeView **双视图同设**（:1698-1701）——本库同样两视图都设
 *  （List 视图此前无此路径，多选在 List 模式下同样生效）。
 *  调用点两处：setFileMode（视图已装配时随动）与装配体 xff_buildInto
 *  收尾（先设模式后建视图的实例路径首显兑现）。 */
static void xff_applySelectionMode(XFileDialog* dlg)
{
    XTreeWidget* tree;
    XListView* list;
    int selectionMode;
    if (!dlg) return;
    selectionMode =
        (dlg->m_fileMode == XFileDialog_ExistingFiles)
            ? XAbstractItemViewSelectionMode_ExtendedSelection
            : XAbstractItemViewSelectionMode_SingleSelection;
    tree = xff_viewOf(dlg);
    if (tree)
        XAbstractItemView_setSelectionMode((XAbstractItemView*)tree,
                                           selectionMode);
    list = xff_listViewOf(dlg);
    if (list)
        XAbstractItemView_setSelectionMode((XAbstractItemView*)list,
                                           selectionMode);
}
#endif /* XFILE_ON && XDIR_ON */

void XFileDialog_saveState(const XFileDialog* self, XByteArray* out)
{
    XDataStream stream;
    XString* dirCopy;
    int64_t i, n;
    if (!out) return;
    /* 清空原位写出（不清空则追加；不 re-init——对已初始化的容器
     * 再 init 会丢原载体）。 */
    XVector_clear_base((XVector*)out);
    XDataStream_init_array(&stream, out);
    if (!XDataStream_writeInt32(&stream, XFF_STATE_MAGIC)) return;
    if (!XDataStream_writeUInt32(&stream, XFF_STATE_VERSION)) return;
    XDataStream_writeInt32(
        &stream,
        (int32_t)(self ? XFileDialog_viewMode(self)
                       : (int)XFileDialogViewMode_Detail));
    dirCopy = xfiledialog_dupString(self ? self->m_directory : NULL);
    XDataStream_writeString(&stream, dirCopy);
    xfiledialog_freeString(&dirCopy);
    /* history 逐条 string（条数前置）。 */
    n = (self && self->m_history)
            ? XStringList_size_base((const XContainer*)self->m_history)
            : 0;
    XDataStream_writeInt32(&stream, (int32_t)n);
    for (i = 0; i < n; ++i) {
        XString* item = (XString*)(void*)XStringList_at_base(
            (const XVector*)self->m_history, i);
        XDataStream_writeString(&stream, item);
    }
    /* sidebarUrls 逐条 string（条数前置）。 */
    n = (self && self->m_sidebarUrls)
            ? XStringList_size_base((const XContainer*)self->m_sidebarUrls)
            : 0;
    XDataStream_writeInt32(&stream, (int32_t)n);
    for (i = 0; i < n; ++i) {
        XString* item = (XString*)(void*)XStringList_at_base(
            (const XVector*)self->m_sidebarUrls, i);
        XDataStream_writeString(&stream, item);
    }
    /* 表头状态（XHeaderView_saveState 产物；未建树写空承载）。 */
#if XFILE_ON && XDIR_ON && XByteArray_ON
    {
        XTreeWidget* view = xff_viewOf(self);
        XByteArray empty;
        XByteArray* hs = NULL;
        XByteArray_init(&empty, true);
        if (view) {
            XHeaderView* header = XTreeView_header(&view->m_base);
            hs = header ? XHeaderView_saveState(header) : NULL;
        }
        XDataStream_writeByteArray(&stream, hs ? hs : &empty);
        if (hs) XClassDelete((XClass*)hs);
        XClassDeinit((XClass*)&empty);
    }
#endif
}

bool XFileDialog_restoreState(XFileDialog* self, const XByteArray* state)
{
    XDataStream stream;
    int32_t magic;
    uint32_t version;
    int32_t viewMode;
    int32_t count;
    int64_t i;
    XString* dir = NULL;
    XStringList* history = NULL;
    XStringList* sidebar = NULL;
    XByteArray* headerBlob = NULL;
    if (!self || !state) return false;
    XDataStream_init_arrayReadOnly(&stream, state);
    /* 校验先行：魔数/版本不符整体拒绝（不做部分恢复）。 */
    if (!XDataStream_readInt32(&stream, &magic) ||
        magic != XFF_STATE_MAGIC)
        return false;
    if (!XDataStream_readUInt32(&stream, &version) ||
        version != XFF_STATE_VERSION)
        return false;
    if (!XDataStream_readInt32(&stream, &viewMode)) return false;
    dir = XDataStream_readString(&stream);
    if (!dir) return false;
    if (!XDataStream_readInt32(&stream, &count) || count < 0) {
        xfiledialog_freeString(&dir);
        return false;
    }
    history = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    for (i = 0; i < (int64_t)count && history; ++i) {
        XString* item = XDataStream_readString(&stream);
        if (!item) {
            xfiledialog_freeString(&dir);
            XClassDelete((XClass*)history);
            return false;
        }
        XStringList_push_back_move_base((XVector*)history, item);
        XClassDelete((XClass*)item);
    }
    if (!XDataStream_readInt32(&stream, &count) || count < 0) {
        xfiledialog_freeString(&dir);
        XClassDelete((XClass*)history);
        return false;
    }
    sidebar = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    for (i = 0; i < (int64_t)count && sidebar; ++i) {
        XString* item = XDataStream_readString(&stream);
        if (!item) {
            xfiledialog_freeString(&dir);
            XClassDelete((XClass*)history);
            XClassDelete((XClass*)sidebar);
            return false;
        }
        XStringList_push_back_move_base((XVector*)sidebar, item);
        XClassDelete((XClass*)item);
    }
    headerBlob = XDataStream_readByteArray(&stream);
    if (!history || !sidebar || !headerBlob ||
        XDataStream_status(&stream) != XDataStream_Status_Ok) {
        xfiledialog_freeString(&dir);
        if (history) XClassDelete((XClass*)history);
        if (sidebar) XClassDelete((XClass*)sidebar);
        if (headerBlob) XClassDelete((XClass*)headerBlob);
        return false;
    }
    /* 全部读取成功才回填（校验先行，不做部分恢复）。 */
    XFileDialog_setViewMode(self, (XFileDialogViewMode)viewMode);
    XFileDialog_setDirectory(self, dir);
    XFileDialog_setHistory(self, history);
    XFileDialog_setSidebarUrls(self, sidebar);
#if XFILE_ON && XDIR_ON && XByteArray_ON
    {
        XTreeWidget* view = xff_viewOf(self);
        if (view && XByteArray_size_base((const XVector*)headerBlob) > 0) {
            XHeaderView* header = XTreeView_header(&view->m_base);
            if (header)
                (void)XHeaderView_restoreState(header, headerBlob);
        }
        /* 树已装配：按回填后的目录/过滤器/排序态刷新列表。 */
        if (view)
            xff_refresh(self);
    }
#endif
    xfiledialog_freeString(&dir);
    XClassDelete((XClass*)history);
    XClassDelete((XClass*)sidebar);
    XClassDelete((XClass*)headerBlob);
    return true;
}

void XFileDialog_setIconProvider(XFileDialog* self,
                                 XAbstractFileIconProvider* provider)
{
    if (!self) return;
    if (self->m_iconProvider == provider) return;
    self->m_iconProvider = provider;
    /* 对标 Qt 6.8 qfiledialog.cpp:1946-1956：provider 交给文件模型后
     * `sidebar->setUrls(sidebar->urls())` 强制全量刷新。本库的装饰消费点
     * 是 List 视图（provider 优先/空图标回落 XStyle，见 xff_fillListView）
     * ⇒ 已装配即重列；未装配由首装配的 xff_refresh 兑现。同时把对话框
     * 的 DontUseCustomDirectoryIcons 选项推给 provider
     * （qfiledialog.cpp:794-799）。 */
#if XFILE_ON && XDIR_ON
    xff_syncProviderOptions(self);
    if (self->m_ffBuilt)
        xff_refresh(self);
#endif
}

XAbstractFileIconProvider* XFileDialog_iconProvider(const XFileDialog* self)
{
    return self ? self->m_iconProvider : NULL;
}

/* ---- 不透明借用登记（delegate）：结构体无专用槽位，经对象动态属性
 * （XObject_setProperty，XVariant Ptr 变体）承载，随对象析构自动释放；
 * 对标 Qt setItemDelegate 的"记录"语义（装配前登记、装配时接入视图）。
 * 注：proxyModel 自 2026-11-27 起走专用字段 m_proxyModel（getter 以视图
 * 实际模型为准，见 XFileDialog_proxyModel），不再经本通道。 ---- */

/** @brief 写入一条不透明借用登记；指针为 NULL 时撤销登记。 */
static void xfiledialog_setOpaqueRecord(XFileDialog* self,
                                        const char* keyUtf8, void* value)
{
    XString key;
    if (!self || !keyUtf8) return;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    if (value) {
        XVariant* v = XVariant_create_ptr(value);
        if (v) {
            /* 2026-11-11 口径：setProperty **总是**接管 value（Qt 按值语义），
             * 返回值是「是否命中静态属性」（动态写入恒 false）⇒ 不再按返回值释放。 */
            (void)XObject_setProperty((XObject*)self, &key, v);
        }
    } else {
        /* Qt 6.8 删除动态属性的唯一入口是 setProperty(name, QVariant())；
         * XObject_removeProperty 已于 2026-11-11 删除（Qt 无此名）。 */
        (void)XObject_setProperty((XObject*)self, &key, NULL);
    }
    XClassDeinit(&key);
}

/** @brief 读回一条不透明借用登记；未登记返回 NULL。 */
static void* xfiledialog_opaqueRecord(const XFileDialog* self,
                                      const char* keyUtf8)
{
    XString key;
    XVariant* v;
    void* out = NULL;
    if (!self || !keyUtf8) return NULL;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    v = XObject_property_const((const XObject*)self, &key);
    if (v) out = XVariant_toPtr(v);
    XClassDeinit(&key);
    return out;
}

/* [P3-46 接线 2026-11-12；绘制面 2026-11-15 §B5 复核订正；
 *  绘制面订正 2026-11-26 详情树委托接线；
 *  [delegate-gate 2026-11-28] 渲染链打通——缺省委托 paint 消费闸拆除]
 * setItemDelegate/itemDelegate：控件树已装配时委托接到**两个**视图
 * （XAbstractItemView_setItemDelegate），同时参与编辑路径（编辑器创建/
 * 取值回写）与**绘制路径**。绘制链现状（随 delegate-gate 收敛）：
 *   - List 视图 = XListView：paintEvent 逐行
 *     XAbstractItemView_resolveDelegate（XListView.c）后**一律**经
 *     XItemDelegate_paint_base 绘制该行（XListView.c 分派点）——设置的
 *     委托就是行内容的唯一渲染器（覆写 Paint 用其实现；未覆写经缺省
 *     槽绘制，视图自绘已拆除）；
 *   - Detail 视图（缺省）= XTreeWidget：行体逐列分派委托——
 *     xtw_drawRowBody 的 xtw_paintCellByDelegate（XTreeWidget.c）解析
 *     生效委托，**一律**经 XItemDelegate_paint_base 绘制该列内容
 *     ⇒ 委托 Paint 两视图都生效（不再要求覆写 Paint 才参与）。
 * 对标 Qt：QFileDialog::setItemDelegate 把委托设到 listView/treeView
 * 两个条目视图（qfiledialog.cpp:1923-1930），条目渲染一律走
 * `itemDelegateForIndex(index)->paint(...)`（qlistview.cpp:1078 /
 * qtreeview.cpp:1852）——委托（含缺省实现）是条目内容的唯一渲染器。
 * 全库 paint_base 调用点：XListView / XTableView / XTableWidget /
 * XTreeWidget 的 paintEvent（另 XItemDelegate.c 自身定义）。
 * 未装配时仅登记、装配体（xff_buildInto）把登记值接入新视图。
 * getter：有视图回读视图委托、无视图回落登记值。 */

void XFileDialog_setItemDelegate(XFileDialog* self, void* delegate)
{
    if (!self) return;
    /* 登记值保留（装配前 getter 回读口径；装配体按登记值接入视图）。 */
    xfiledialog_setOpaqueRecord(self, "xgui.itemDelegate", delegate);
#if XFILE_ON && XDIR_ON
    /* 对标 Qt QFileDialog::setItemDelegate（qfiledialog.cpp:1923-1930）：
     * 委托两视图同设（listView :1928 + treeView :1929）。 */
    {
        XTreeWidget* view = xff_viewOf(self);
        XListView* list = xff_listViewOf(self);
        if (view)
            XAbstractItemView_setItemDelegate((XAbstractItemView*)view,
                                              delegate);
        if (list)
            XAbstractItemView_setItemDelegate((XAbstractItemView*)list,
                                              delegate);
    }
#endif
}

void* XFileDialog_itemDelegate(const XFileDialog* self)
{
#if XFILE_ON && XDIR_ON
    {
        XTreeWidget* view = xff_viewOf(self);
        if (view)
            return XAbstractItemView_itemDelegate(
                (const XAbstractItemView*)view);
    }
#endif
    return xfiledialog_opaqueRecord(self, "xgui.itemDelegate");
}

void XFileDialog_setProxyModel(XFileDialog* self, void* model)
{
    if (!self) return;
    /* 对标 Qt 6.8 qfiledialog.cpp:3156-3164：同值/双 NULL 早退，否则记录。
     * **本库不换视图模型**：XGui 无 XAbstractProxyModel 类型，文件列表是
     * 条目式填充；把外观未知的 void* 交给 XAbstractItemView_setModel_base
     * 会按 XObject 解引用（vfptr 解引用即崩）⇒ 只做登记。见
     * XFileDialog_proxyModel 的读取顺序注记。 */
    if (self->m_proxyModel == model) return;
    self->m_proxyModel = model;
}

void* XFileDialog_proxyModel(const XFileDialog* self)
{
    if (!self) return NULL;
#if XFILE_ON && XDIR_ON
    /* ① 控件树已装配：以**视图实际使用的模型**为准——List 视图的模型若
     * 不是对话框自己填行的源模型（m_listModel），即视为代理（任何外部
     * 装配路径换进来的模型都读得到）。Qt qfiledialog.cpp:3215-3219 直接
     * 回 d->proxyModel；本库把「换入视图」当作代理的定义面，view 侧优先。 */
    {
        XListView* list = xff_listViewOf(self);
        if (list) {
            void* used = (void*)XAbstractItemView_model(
                (const XAbstractItemView*)list);
            if (used && used != self->m_listModel)
                return used;
        }
    }
#endif
    /* ② 未换模：回落 setProxyModel 登记值（未装配期间的等价态）。
     * 两者皆无 ⇒ NULL（Qt 构造期 d->proxyModel 缺省 nullptr，
     * qfiledialog.cpp:517）。 */
    return self->m_proxyModel;
}

#endif /* XWIDGET_ON && XDIALOG_ON */

#endif /* XGUI_ON */
