/******************************************************************************
 * @file       XFileDialog.h
 * @brief      XFileDialog 文件对话框控件（对标 Qt 6.8 QFileDialog : QDialog）。
 * @details    继承 XDialog，提供文件选择对话框的公共 API 面：
 *             - 静态便捷函数 getOpenFileName/getOpenFileNames/
 *               getSaveFileName/getExistingDirectory（每个均带 _2 UTF-8
 *               重载；打开/保存三族另带 _3「初始选中过滤器」重载，
 *               getSaveFileName_3 同时暴露 options；单文件打开另有
 *               getOpenFileName_4 = 初始过滤器 + options——对齐 Qt 静态
 *               入口的 `QString *selectedFilter` 输入选中与 `Options`
 *               形参；无 GUI 对话框环境时按 @note 约定返回默认值）；
 *               及 URL 对应族 getOpenFileUrl/getOpenFileUrls/
 *               getSaveFileUrl/getExistingDirectoryUrl（URL 以路径
 *               字符串承载，与 selectedUrls/directoryUrl 同一口径）；
 *             - 文件内容便捷函数 getOpenFileContent/saveFileContent
 *               （选文件读写全部字节；回调为 函数指针+userData 惯例）；
 *             - 构造：init/create（Qt 两参 QFileDialog(QWidget*,
 *               Qt::WindowFlags)）与 _2 变体 init_2/create_2（Qt 四参
 *               QFileDialog(parent, caption, directory, filter)：构造即应用
 *               标题/过滤器/目录，见各函数注记）；
 *             - 实例属性：fileMode/acceptMode/nameFilter/nameFilters/
 *               directory/selectedFiles/selectedFile/defaultSuffix/
 *               option 位集/labelText/viewMode/selectFile/selectNameFilter；
 *             - MIME 过滤器族：setMimeTypeFilters/mimeTypeFilters/
 *               selectMimeTypeFilter/selectedMimeTypeFilter（内置 MIME 表
 *               生成名称过滤器；selectedMimeTypeFilter 由当前名称过滤器
 *               反推，同 Qt qfiledialog.cpp:1616-1635）；
 *             - XAbstractFileIconProvider（对标 QAbstractFileIconProvider；
 *               XObject 派生、icon(IconType)/icon(const XFileInfo*)/options
 *               虚槽）+ setIconProvider/iconProvider：条目装饰 **provider
 *               优先、空图标回落 XStyle**；
 *             - setProxyModel/proxyModel（proxyModel 以视图实际模型优先，
 *               无代理返回 NULL，同 Qt qfiledialog.cpp:3215-3219）；
 *             - 非阻塞打开 open_2(receiver,member,urlPayload)：按
 *               fileMode 选连接信号（ExistingFiles→filesSelected 族，
 *               否则 fileSelected 族；urlPayload 选 URL 变体），
 *               关闭自动断开（对标 QDialog::open +
 *               receiverToDisconnectOnClose）；
 *             - 信号：fileSelected/filesSelected/currentChanged/
 *               directoryEntered/filterSelected（参数带 Qt 语义）及
 *               URL 版 urlSelected/urlsSelected/currentUrlChanged/
 *               directoryUrlEntered（载荷同为路径字符串）。
 *             枚举 FileMode/AcceptMode/Option 数值与 Qt 6.8.3
 *             qtbase/src/widgets/dialogs/qfiledialog.h 完全一致。
 * @note       模块总开关 XDIALOG_ON（XWIDGET_ON && XDIALOG_ON 有效）。
 * @note       **实例路径**（XFileDialog_create + 显示/执行）：控件树在**首次
 *             显示**时懒装配（XWidget_show / XWidget_setVisible(true) /
 *             XDialog_open / XDialog_exec 都会先发 SHOW 事件 ⇒ 装配；对标
 *             Qt QFileDialogPrivate::setVisible 首次 createWidgets，
 *             qfiledialog.cpp:858-881（createWidgets 调用点 :873）），此后重复显示复用同一棵树（m_ffBuilt
 *             幂等闸）；建树后再调 setDirectory/setNameFilter(s)/
 *             selectNameFilter/setFileMode/setLabelText/setHistory/
 *             setSidebarUrls 会即时刷新对应控件与文件列表（Qt 同名 setter
 *             的非原生实现）。show 语义 = XWidget_show（非阻塞，立即返回）；
 *             exec = 继承的 **XDialog_exec**（阻塞事件循环，exec 期间应用
 *             模态，与 Qt QDialog::exec 缺省同口径）；open 的窗口模态是
 *             应用级门（Qt 只阻父窗）属 XDialog 层既有已登记偏差，见
 *             XDialog.h 注记与 docs/XQt68_API对齐矩阵_20261111.md 偏差栏。
 * @note       getOpenFileName/getSaveFileName（及 getExistingDirectory）
 *             有 XCoreApplication 实例时构造真实对话框并 exec 阻塞执行：
 *             目录下拉 + XListView 文件列表（双击进入目录 / 回上级、
 *             名称过滤）+ 文件名编辑 + 确定/取消，应用模态、
 *             Escape→reject；目录列举依赖 XFILE_ON && XDIR_ON。
 *             无 GUI 对话框环境：静态函数创建临时实例、应用存储 setter，
 *             但不执行模态对话框循环，一律返回默认值（字符串类返回空串、
 *             列表类返回空列表）；旧入口 *selectedFilterIndex 保持 0，
 *             `_3` 入口回填初始过滤器在列表中的下标（未命中/未给为 0）
 *             ——即「无头桩路径维持自有约定」；GUI 路径则按 Qt 6.8
 *             只在 Accepted 写出该出参（取消保留调用方传入值，见静态
 *             便捷函数节首注与 qfiledialog.cpp:2146-2148/:2258-2260/
 *             :2489-2491）；信号可由应用手动触发供测试。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XFILEDIALOG_H
#define XFILEDIALOG_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XString.h"
#include "XStringList.h"

typedef struct XByteArray XByteArray; /* 前向声明。 */
/* 图标提供者虚槽的出参/入参类型前向声明（借用；定义见 XIcon.h /
 * XFileInfo.h）。重复 typedef 同型在本仓既有惯例（XStyle.h:21）。 */
typedef struct XIcon XIcon;
typedef struct XFileInfo XFileInfo;
#if XDIALOG_ON
#include "XDialog.h"
#endif /* XDIALOG_ON */

#if XWIDGET_ON && XDIALOG_ON

/** @brief 文件对话框文件模式（对标 QFileDialog::FileMode，数值一致）。 */
typedef enum XFileDialogFileMode
{
    XFileDialog_AnyFile = 0,       /**< 任意文件（含不存在文件）。 */
    XFileDialog_ExistingFile = 1,  /**< 已存在的单个文件。 */
    XFileDialog_Directory = 2,     /**< 目录。 */
    XFileDialog_ExistingFiles = 3  /**< 已存在的多个文件。 */
} XFileDialogFileMode;

/** @brief 文件对话框接受模式（对标 QFileDialog::AcceptMode，数值一致）。 */
typedef enum XFileDialogAcceptMode
{
    XFileDialog_AcceptOpen = 0,    /**< 打开模式。 */
    XFileDialog_AcceptSave = 1     /**< 保存模式。 */
} XFileDialogAcceptMode;

/** @brief 文件对话框标签角色（对标 QFileDialog::DialogLabel，数值一致）。 */
typedef enum XFileDialogDialogLabel
{
    XFileDialogDialogLabel_LookIn = 0,   /**< 目录浏览标签。 */
    XFileDialogDialogLabel_FileName = 1, /**< 文件名标签。 */
    XFileDialogDialogLabel_FileType = 2, /**< 文件类型标签。 */
    XFileDialogDialogLabel_Accept = 3,   /**< 接受按钮标签。 */
    XFileDialogDialogLabel_Reject = 4    /**< 拒绝按钮标签。 */
} XFileDialogDialogLabel;

/** @brief 文件对话框选项位（对标 QFileDialog::Option，数值一致）。 */
typedef enum XFileDialogOption
{
    XFileDialog_ShowDirsOnly                = 0x00000001, /**< 仅显示目录。 */
    XFileDialog_DontResolveSymlinks         = 0x00000002, /**< 不解析符号链接。
                                        Qt 语义仅 Windows 相关（qfiledialog.cpp:
                                        784-785；qfilesystemmodel.cpp:1646-1650）：
                                        Windows 缺省解析、设位不解析；POSIX 恒不
                                        解析（qfileinfogatherer.cpp:99-106/
                                        :120-127）。 */
    XFileDialog_DontConfirmOverwrite        = 0x00000004, /**< 覆盖前不确认。 */
    XFileDialog_DontUseNativeDialog         = 0x00000008, /**< 不使用原生对话框。 */
    XFileDialog_ReadOnly                    = 0x00000010, /**< 只读（对标
                                        Qt QFileDialog::ReadOnly）：仅模型
                                        只读 + 禁用新建目录/改名/删除，
                                        **文件名输入框仍可编辑**
                                        （qfiledialog.cpp:786-792）。 */
    XFileDialog_HideNameFilterDetails       = 0x00000020, /**< 隐藏过滤器细节。 */
    XFileDialog_DontUseCustomDirectoryIcons = 0x00000040  /**< 不使用自定义目录图标。 */
} XFileDialogOption;
/** @brief 选项位集类型（XFileDialogOption 位按位组合；对标
 *         QFileDialog::Options）。 */
typedef uint32_t XFileDialogOptions;

/** @brief 文件对话框视图模式（对标 QFileDialog::ViewMode，数值一致）。 */
typedef enum XFileDialogViewMode
{
    XFileDialogViewMode_Detail = 0, /**< 详细信息视图。 */
    XFileDialogViewMode_List = 1    /**< 列表视图。 */
} XFileDialogViewMode;

/* ==================== 文件图标提供者（对标 QAbstractFileIconProvider） ====================
 * Qt 依据（Qt 6.8.3 qtbase/src/gui/image/qabstractfileiconprovider.h:16-40
 * 与 qabstractfileiconprovider.cpp）：QAbstractFileIconProvider 是
 * QFileSystemModel 取条目图标的抽象基座——icon(IconType)/icon(const QFileInfo&)
 * 两个取图标虚函数 + setOptions/options 一对选项虚函数；options 缺省 0
 * （cpp:198-215 "By default, all options are disabled"）。QFileDialog::
 * setIconProvider 把它交给 QFileSystemModel（qfiledialog.cpp:1946-1956），
 * 条目的 DecorationRole 即 provider 产物。
 *
 * 本库映射：
 *   - 类型放 XGui（本仓无 QtGui 层），随本头文件声明（Qt 的独立头
 *     qabstractfileiconprovider.h 在本仓无对应文件，不新增文件）；
 *   - **无平台主题单例** ⇒ 缺省虚槽返回空 XIcon，消费端（XFileDialog
 *     条目装饰）在空图标时回落 XStyle 标准位图
 *     （XStyleSP_DirClosedIcon/XStyleSP_FileIcon）⇒ 缺省 provider 的净
 *     效果与 Qt 相同（图标仍来自当前样式）；
 *   - 虚槽用出参 `XIcon* out`（调用方先 XIcon_init；本库虚槽不返回对象
 *     值），对标 Qt 的 QIcon 返回值语义。
 * 派生类在自身 XVTABLE 里用与下方 `*Func` typedef 同签名的 static 函数
 * 覆写；分派入口一律 `_base`。 */

/** @brief 文件图标类别（对标 QAbstractFileIconProvider::IconType，数值一致）。 */
typedef enum XAbstractFileIconProviderIconType
{
    XAbstractFileIconProvider_Computer = 0, /**< 整机（Computer）。 */
    XAbstractFileIconProvider_Desktop = 1,  /**< 用户桌面目录（Desktop）。 */
    XAbstractFileIconProvider_Trashcan = 2, /**< 回收站（Trashcan）。 */
    XAbstractFileIconProvider_Network = 3,  /**< 网络位置（Network）。 */
    XAbstractFileIconProvider_Drive = 4,    /**< 磁盘驱动器（Drive）。 */
    XAbstractFileIconProvider_Folder = 5,   /**< 目录（Folder）。 */
    XAbstractFileIconProvider_File = 6      /**< 普通文件（File）。 */
} XAbstractFileIconProviderIconType;

/** @brief 文件图标提供者选项位（对标 QAbstractFileIconProvider::Option，
 *         数值一致：DontUseCustomDirectoryIcons = 0x00000001）。 */
typedef enum XAbstractFileIconProviderOption
{
    XAbstractFileIconProvider_DontUseCustomDirectoryIcons = 0x00000001
} XAbstractFileIconProviderOption;
/** @brief 选项位集（对标 QAbstractFileIconProvider::Options）。 */
typedef uint32_t XAbstractFileIconProviderOptions;

/* 虚槽：Icon（icon(IconType)）/ IconInfo（icon(const XFileInfo&)）/
 * SetOptions / Options（对标同名虚函数）。 */
XCLASS_DEFINE_BEGING(XAbstractFileIconProvider)
XCLASS_DEFINE_ENUM(XAbstractFileIconProvider, Icon) = XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XAbstractFileIconProvider, IconInfo),
XCLASS_DEFINE_ENUM(XAbstractFileIconProvider, SetOptions),
XCLASS_DEFINE_ENUM(XAbstractFileIconProvider, Options),
XCLASS_DEFINE_END(XAbstractFileIconProvider)

/**
 * @brief      文件图标提供者（对标 QAbstractFileIconProvider；XObject 派生）。
 * @note       借用承载：XFileDialog 只记录指针、不取得所有权（同 Qt
 *             setIconProvider 的 provider 生命周期归调用方）。
 */
typedef struct XAbstractFileIconProvider
{
    XObject m_base;      /**< 基类成员；必须是第一个。 */
    uint32_t m_options;  /**< 选项位集（缺省 0，同 Qt options() 缺省）。 */
} XAbstractFileIconProvider;

/** @brief 按类别取图标虚槽签名（对标 icon(IconType)；out 必须已 XIcon_init）。 */
typedef void (*XAbstractFileIconProvider_IconFunc)(
    XAbstractFileIconProvider* self, int iconType, XIcon* out);
/** @brief 按文件信息取图标虚槽签名（对标 icon(const QFileInfo&)；out 必须已 XIcon_init）。 */
typedef void (*XAbstractFileIconProvider_IconInfoFunc)(
    XAbstractFileIconProvider* self, const XFileInfo* info, XIcon* out);
/** @brief 选项写入虚槽签名（对标 setOptions）。 */
typedef void (*XAbstractFileIconProvider_SetOptionsFunc)(
    XAbstractFileIconProvider* self, XAbstractFileIconProviderOptions options);
/** @brief 选项读取虚槽签名（对标 options）。 */
typedef XAbstractFileIconProviderOptions (*XAbstractFileIconProvider_OptionsFunc)(
    XAbstractFileIconProvider* self);

/**
 * @brief      初始化文件图标提供者类虚函数表（对标 Qt 类构造）。
 * @return     共享 XVtable 指针。
 */
XVtable* XAbstractFileIconProvider_class_init(void);
/**
 * @brief      初始化文件图标提供者（对标 QAbstractFileIconProvider 构造；
 *             options 缺省 0）。
 * @param      self 目标对象；不可为 NULL。
 * @return     无返回值。
 */
void XAbstractFileIconProvider_init(XAbstractFileIconProvider* self);
/**
 * @brief      以指定内存类型创建堆对象。
 * @param      memory 内存类型。
 * @return     新对象（调用方拥有，须 XClassDelete）；失败 NULL。
 */
XAbstractFileIconProvider* XAbstractFileIconProvider_create_ex(XMemoryType memory);
/** @brief 以默认内存池创建堆对象（转发 _create_ex）。 */
#define XAbstractFileIconProvider_create() \
    XAbstractFileIconProvider_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)
/**
 * @brief      按类别取图标（对标 icon(IconType)；虚槽分派）。
 * @param      self 目标提供者；NULL 时无操作。
 * @param      iconType XAbstractFileIconProviderIconType 值。
 * @param      out 输出图标（调用方已 XIcon_init；失败/缺省实现保持空图标）。
 * @return     无返回值。
 */
void XAbstractFileIconProvider_icon_base(XAbstractFileIconProvider* self,
                                         int iconType, XIcon* out);
/**
 * @brief      按文件信息取图标（对标 icon(const QFileInfo&)；虚槽分派）。
 * @details    缺省实现按 `isRoot → Drive / isDir → Folder / 其余 → File`
 *             走 icon(IconType)（对标 Qt 缺省经平台主题的同一分类，
 *             qabstractfileiconprovider.cpp:115-126）。
 * @param      self 目标提供者；NULL 时无操作。
 * @param      info 文件信息（借用；NULL 按普通文件）。
 * @param      out 输出图标（调用方已 XIcon_init）。
 * @return     无返回值。
 */
void XAbstractFileIconProvider_iconInfo_base(XAbstractFileIconProvider* self,
                                             const XFileInfo* info, XIcon* out);
/**
 * @brief      写入选项（对标 setOptions；虚槽分派）。
 * @param      self 目标提供者；NULL 时无操作。
 * @param      options 选项位集。
 * @return     无返回值。
 */
void XAbstractFileIconProvider_setOptions_base(
    XAbstractFileIconProvider* self, XAbstractFileIconProviderOptions options);
/**
 * @brief      读取选项（对标 options；虚槽分派）。
 * @param      self 目标提供者；NULL 返回 0。
 * @return     当前选项位集。
 */
XAbstractFileIconProviderOptions XAbstractFileIconProvider_options_base(
    XAbstractFileIconProvider* self);

XCLASS_DEFINE_BEGING(XFileDialog)
XCLASS_DEFINE_EXTEND_END(XFileDialog, XDialog)

/**
 * @brief      XFileDialog 文件对话框对象；m_base 必须是第一个成员。
 * @details    所有字符串字段为拥有型 XString*，列表字段为拥有型
 *             XStringList*；销毁随 XClassDeinit 一并释放。
 */
typedef struct XFileDialog
{
    XDialog m_base;                /**< 基类成员；必须是第一个。 */
    uint8_t m_fileMode;    /**< 文件模式；默认 AnyFile（对标 Qt init）。 */
    uint8_t m_acceptMode;/**< 接受模式；默认 AcceptOpen。 */
    uint8_t m_viewMode;    /**< 视图模式；默认 Detail。 */
    XFileDialogOptions m_options;      /**< 选项位集；默认 0。 */
    XString* m_directory;          /**< 当前目录（拥有；对标 directory）。 */
    XStringList* m_nameFilters;    /**< 名称过滤器列表（拥有）。 */
    XString* m_selectedNameFilter; /**< 当前选中过滤器（拥有）。 */
    XStringList* m_selectedFiles;  /**< 已选文件列表（拥有）。 */
    XString* m_defaultSuffix;      /**< 默认后缀（拥有）。 */
    XString* m_labelTexts[5];      /**< 各 DialogLabel 的标签文本（拥有）。 */
    int m_dirFilters;              /**< 目录枚举过滤位集（对标
                                        filter(QDir::Filters)；位值
                                        XDirFilter，缺省 = Qt 值
                                        AllEntries|NoDotAndDotDot|AllDirs
                                        （qfiledialog.cpp:166 缺省 filter
                                        口径），接进 xff_listDir 枚举）。 */
    XObject* m_openReceiver;       /**< open_2 记录的接收对象（关闭收口
                                        自动断开；对标
                                        receiverToDisconnectOnClose）。 */
    XSlotFunc1 m_openMember;       /**< open_2 记录的槽函数。 */
    size_t m_openSignal;           /**< open_2 实际连接的信号标识（按
                                        open 时的 fileMode/urlPayload
                                        选定；fileMode 事后变更不影响
                                        关闭断开的正确性）。 */
    bool m_ffBuilt;                /**< 内部：控件树已装配（P3-37 幂等
                                        闸；init 清零，静态便捷路径与
                                        实例路径 showEvent 共用；置位后
                                        二次 show 复用同一棵树，属性
                                        setter 即时刷新对应控件）。 */
    XStringList* m_mimeTypeFilters;/**< MIME 过滤器列表（拥有）。 */
    XString* m_selectedMimeTypeFilter; /**< 最近一次 selectMimeTypeFilter 的
                                参数（拥有；对标 Qt options 的
                                initiallySelectedMimeTypeFilter——**读取面**
                                selectedMimeTypeFilter 由当前名称过滤器反推，
                                不直接回读本字段）。 */
    XStringList* m_history;        /**< 历史目录列表（拥有）。 */
    XStringList* m_sidebarUrls;    /**< 侧栏 URL 列表（拥有）。 */
    XStringList* m_supportedSchemes; /**< 支持协议列表（拥有）。 */
    XAbstractFileIconProvider* m_iconProvider; /**< 图标提供者（借用；条目装饰
                                **provider 优先**，空图标/未设置回落 XStyle
                                标准位图，见 xff_fillListView/xff_providerEntryIcon）。 */
    /* ---- [B3 filedlg] List/Detail 双视图（尾部追加，既有字段偏移不变） ----
     * 对标 Qt QFileDialog 的 qFileDialogUi->stackedWidget 双页结构
     * （qfiledialog.ui:180-236：page 184-209 载 QFileDialogListView、
     * page_2 210-235 载 QFileDialogTreeView；setViewMode 切页
     * qfiledialog.cpp:1651-1661，showListView/showDetailsView :3480-3498）。
     * 两个视图控件本身按 objectName 取回（qt_file_dialog_list_view /
     * qt_file_dialog_view），此字段只承载「视图不拥有」的 List 模型
     * （XAbstractItemView 不拥有 model ⇒ 归对话框所有，析构帧回收）。 */
    void* m_listModel;    /**< List 视图模型（XAbstractItemModel*，拥有）。
                               以 void* 承载免头文件引入模型类型依赖。 */
    void* m_listIconDir;  /**< List 视图目录/上级行装饰图（XImage*，拥有；
                               条目装饰按借用指针存进视图 role 表 ⇒ 本图
                               生命周期须覆盖视图，析构帧晚于子树释放）。 */
    void* m_listIconFile; /**< List 视图文件行装饰图（XImage*，拥有；同
                               m_listIconDir 的生命周期口径）。 */
    void* m_entryIcons;   /**< provider 条目装饰图缓存（XVector*，拥有
                               XImage*；provider 存在时每轮 xff_fillListView
                               重建，装饰经借用指针存进视图 ⇒ 析构帧须晚于
                               子树释放，同 m_listIconDir 口径）。 */
    void* m_proxyModel;   /**< 代理模型登记（借用；对标 Qt d->proxyModel。
                               XGui 无 XAbstractProxyModel 类型 ⇒ 不换视图
                               模型，见 XFileDialog_proxyModel 注记）。 */
} XFileDialog;

/**
 * @brief      XFileDialog 类虚函数表初始化（对标 Qt 同名接口）。
 * @return     共享 XVtable 指针。
 */
XVtable* XFileDialog_class_init(void);

/**
 * @brief      初始化 XFileDialog（对标 QFileDialog 构造）。
 * @param      self 目标对象指针；不可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     无返回值。
 */
void XFileDialog_init(XFileDialog* self, XWidget* parent, XWidgetFlags flags);
/**
 * @brief      以默认内存类型创建 XFileDialog 堆对象（转发
 *             XFileDialog_create_ex）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针，调用方拥有，须 XClassDelete；失败返回 NULL。
 */
#define XFileDialog_create(parent, flags) XFileDialog_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      使用指定内存类型创建 XFileDialog。
 * @param      memory 对象内存类型。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针；失败返回 NULL。
 */
XFileDialog* XFileDialog_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/**
 * @brief      带初始标题/目录/过滤器初始化 XFileDialog（对标 Qt
 *             QFileDialog(parent, caption, directory, filter)，
 *             qfiledialog.cpp:345-356）。
 * @details    构造即应用三项，次序照 QFileDialogPrivate::init
 *             （qfiledialog.cpp:2911-2924）：
 *             ① caption → setWindowTitle（:2911-2915；空串跳过，保留
 *                缺省标题）；
 *             ② filter → setNameFilter（:2922-2923；空串跳过，保留缺省
 *                "All Files (*)"）；
 *             ③ directory → setDirectory（:2924；空串=不指定，保持本库
 *                缺省当前目录口径）。
 *             字符串按 UTF-8 解码（本文件 `_2` 后缀沿用「UTF-8 重载」惯例，
 *             同 XFileDialog_getOpenFileName_2 / XLabel_init_2）。
 * @param      self 目标对象指针；不可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @param      caption 对话框标题（UTF-8）；NULL/空串=不设置。
 * @param      directory 起始目录（UTF-8）；NULL/空串=不指定。
 * @param      filter 名称过滤器（UTF-8，";;" 分隔多段）；NULL/空串=不设置。
 * @return     无返回值。
 */
void XFileDialog_init_2(XFileDialog* self, XWidget* parent, XWidgetFlags flags,
                        const char* caption, const char* directory,
                        const char* filter);
/**
 * @brief      以默认内存类型创建带初始标题/目录/过滤器的 XFileDialog
 *             （转发 XFileDialog_create_ex_2）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @param      caption 对话框标题（UTF-8）；NULL/空串=不设置。
 * @param      directory 起始目录（UTF-8）；NULL/空串=不指定。
 * @param      filter 名称过滤器（UTF-8）；NULL/空串=不设置。
 * @return     新对象指针，调用方拥有，须 XClassDelete；失败返回 NULL。
 */
#define XFileDialog_create_2(parent, flags, caption, directory, filter) \
    XFileDialog_create_ex_2(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags), \
                            (caption), (directory), (filter))
/**
 * @brief      使用指定内存类型创建带初始标题/目录/过滤器的 XFileDialog
 *             （对标 Qt QFileDialog(parent, caption, directory, filter)）。
 * @param      memory 对象内存类型。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @param      caption 对话框标题（UTF-8）；NULL/空串=不设置。
 * @param      directory 起始目录（UTF-8）；NULL/空串=不指定。
 * @param      filter 名称过滤器（UTF-8）；NULL/空串=不设置。
 * @return     新对象指针；失败返回 NULL。
 */
XFileDialog* XFileDialog_create_ex_2(XMemoryType memory, XWidget* parent,
                                     XWidgetFlags flags, const char* caption,
                                     const char* directory,
                                     const char* filter);

/* ==================== 实例属性（对标 QFileDialog） ==================== */

/**
 * @brief      设置文件模式（对标 QFileDialog::setFileMode）。
 * @param      self 目标对话框。
 * @param      mode 文件模式（XFileDialogFileMode）。
 * @return     无返回值。
 */
void XFileDialog_setFileMode(XFileDialog* self, XFileDialogFileMode mode);
/**
 * @brief      获取文件模式（对标 QFileDialog::fileMode）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前文件模式；无效时返回 XFileDialog_AnyFile（Qt 默认）。
 */
XFileDialogFileMode XFileDialog_fileMode(const XFileDialog* self);
/**
 * @brief      确认收口（对标 QFileDialog::accept 公有虚槽，qfiledialog.cpp:2706-2796）。
 * @details    按 fileMode 分模式校验后结算收口：Directory 校验目录存在
 *             且确为目录；AnyFile 对已存在目标（保存模式且未设
 *             DontConfirmOverwrite）过覆盖确认询问（无问询 UI 的实例
 *             路径按已确认放行）；ExistingFile/ExistingFiles 逐个校验
 *             存在性，任一不存在即弹 itemNotFound（无问询 UI 时静默）
 *             并 return 不关窗。校验通过恒发 filesSelected(files)，
 *             仅当列表单元素时补发 fileSelected(first)（对标
 *             emitFilesSelected，qfiledialog.cpp:686-692）。C 无虚
 *             函数，沿用 XWizard_done 的同名漏斗惯例：GUI 路径的 OK
 *             槽结算文件名后转发到这里，实例路径可直接调用。
 * @param      self 目标对话框；NULL 时函数不执行任何操作。
 * @return     无返回值。
 */
void XFileDialog_accept(XFileDialog* self);
/**
 * @brief      非阻塞打开并连接完成信号（对标 QFileDialog::open
 *             (receiver, member)，qfiledialog.h:141）。
 * @details    按 fileMode 选连接信号（对标 Qt 文档「fileMode 是
 *             ExistingFiles 时连 filesSelected()，否则 fileSelected()」）：
 *             ExistingFiles → filesSelected/urlsSelected，其余 →
 *             fileSelected/urlSelected；C 无签名反射，urlPayload 显式
 *             指定路径/URL 变体（载荷同为路径串）。窗口模态显示并
 *             立即返回（经 XDialog_open 全套语义）；对话框关闭收口
 *             自动断开（对标 receiverToDisconnectOnClose）；重复 open
 *             先按旧记录断开旧连接（防叠连）。
 * @param      self 目标对话框；NULL 或 member 为 NULL 时忽略。
 * @param      receiver 接收对象；可为 NULL（仅显示不连接）。
 * @param      member 接收槽函数（XObject* receiver, XVarList* args）。
 * @param      urlPayload true=连接 URL 变体信号（urlSelected/
 *             urlsSelected），false=路径变体（fileSelected/
 *             filesSelected）。
 * @return     无返回值。
 */
void XFileDialog_open_2(XFileDialog* self, XObject* receiver,
                        XSlotFunc1 member, bool urlPayload);
/**
 * @brief      设置接受模式（对标 QFileDialog::setAcceptMode）。
 * @param      self 目标对话框。
 * @param      mode 接受模式（XFileDialogAcceptMode）。
 * @return     无返回值。
 */
void XFileDialog_setAcceptMode(XFileDialog* self, XFileDialogAcceptMode mode);
/**
 * @brief      获取接受模式（对标 QFileDialog::acceptMode）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前接受模式；无效时返回 XFileDialog_AcceptOpen。
 */
XFileDialogAcceptMode XFileDialog_acceptMode(const XFileDialog* self);
/**
 * @brief      设置视图模式（对标 QFileDialog::setViewMode）。
 * @details    行为对齐 Qt 6.8 `QFileDialog::setViewMode`（qfiledialog.cpp
 *             :1651-1661）：先记选项，widgets 路径随即切页——Detail →
 *             `showDetailsView()`（:3490-3497：细节树为当前页），List →
 *             `showListView()`（:3480-3487：列表视图为当前页）。
 *             本库两视图常驻同一 `XStackedWidget`（首显装配时建齐，
 *             页序 0=List、1=Detail，同 qfiledialog.ui 的 page/page_2），
 *             切页**不重列目录**、**不丢选择**（切页时按条目路径在两视图
 *             间同步选中集合，多选同样同步）；未装配只记值，由首显装配
 *             收尾兑现（同 Qt options 先记、createWidgets 后应用的时序）。
 * @param      self 目标对话框。
 * @param      mode 视图模式（XFileDialogViewMode）。
 * @return     无返回值。
 */
void XFileDialog_setViewMode(XFileDialog* self, XFileDialogViewMode mode);
/**
 * @brief      获取视图模式（对标 QFileDialog::viewMode）。
 * @details    语义同 Qt 6.8 `QFileDialog::viewMode`（qfiledialog.cpp:
 *             1663-1669）：widgets 路径下**由当前页面派生**
 *             （`stackedWidget->currentWidget() == listView->parent()`），
 *             未装配时回读选项值。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前视图模式；无效时返回 XFileDialogViewMode_Detail。
 */
XFileDialogViewMode XFileDialog_viewMode(const XFileDialog* self);
/**
 * @brief      设置单一名称过滤器（对标 QFileDialog::setNameFilter）。
 * @details    Qt 侧 setNameFilter 委托 setNameFilters（qfiledialog.cpp:
 *             1369-1372）：按 ";;" 拆分后逐条按 `QString::simplified()`
 *             规范化（去首尾空白、内部连续空白折叠为单空格），首条成为
 *             当前选中（:1418-1422/:1437）。
 * @param      self 目标对话框。
 * @param      filter 过滤器文本（如 "Images (*.png *.jpg)"）；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setNameFilter(XFileDialog* self, const XString* filter);
/**
 * @brief      设置名称过滤器列表（对标 QFileDialog::setNameFilters）。
 * @details    逐条按 `QString::simplified()` 规范化后整体替换
 *             （qfiledialog.cpp:1418-1422：去首尾空白、内部连续空白
 *             折叠为单空格），当前选中过滤器取**首条**（对标
 *             qfiledialog.cpp:1415-1438 的 `useNameFilter(0)`（:1437））；
 *             列表为空则选中清空（本机 Qt 6.8 实测同口径）。
 * @param      self 目标对话框。
 * @param      filters 过滤器列表（深拷贝）；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setNameFilters(XFileDialog* self, const XStringList* filters);
/**
 * @brief      获取名称过滤器列表副本（对标 QFileDialog::nameFilters）。
 * @details    构造缺省为单条 "All Files (*)"（qplatformdialoghelper.cpp:
 *             587-591/600-603），当前选中过滤器同值；显式
 *             setNameFilters/setNameFilter 后整体替换（空列表即清空）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 深拷贝，调用方拥有，须
 *             XClassDelete；无效时返回空列表。
 */
XStringList* XFileDialog_nameFilters(const XFileDialog* self);
/**
 * @brief      选中指定名称过滤器（对标 QFileDialog::selectNameFilter）。
 * @details    仅当 filter 存在于当前过滤器列表时才切换选中（对标
 *             qfiledialog.cpp:1455-1475 的 findText 命中判定）；不在
 *             列表内的字符串不改变状态（本机 Qt 6.8 实测）。
 * @param      self 目标对话框。
 * @param      filter 要选中的过滤器文本；NULL 或不在列表内时不改变。
 * @return     无返回值。
 */
void XFileDialog_selectNameFilter(XFileDialog* self, const XString* filter);
/**
 * @brief      获取当前选中的名称过滤器副本（对标 QFileDialog::selectedNameFilter）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无效或无选中时返回空串。
 */
XString* XFileDialog_selectedNameFilter(const XFileDialog* self);
/**
 * @brief      设置当前目录（对标 QFileDialog::setDirectory）。
 * @param      self 目标对话框。
 * @param      directory 目录路径；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setDirectory(XFileDialog* self, const XString* directory);
/**
 * @brief      获取当前目录副本（对标 QFileDialog::directory）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无效时返回空串。
 */
XString* XFileDialog_directory(const XFileDialog* self);
/**
 * @brief      在对话框中选中一个文件（对标 QFileDialog::selectFile）。
 * @details    替换语义（非累积）：每次调用清空旧选择后写入单条
 *             （qfiledialog.cpp:1058-1098 行编辑承载 + selectionModel
 *             clear；本机 Qt 6.8 探针 F7：两次 selectFile 后
 *             selectedFiles() 仍为 1 条）。相对名按当前目录补全为绝对
 *             路径（QDir::filePath）；绝对名同时把 directory 切到其父
 *             目录（QFileInfo::path）；空串忽略。
 * @param      self 目标对话框。
 * @param      filename 文件名；NULL 或空串忽略。
 * @return     无返回值。
 */
void XFileDialog_selectFile(XFileDialog* self, const XString* filename);
/**
 * @brief      获取已选文件列表副本（对标 QFileDialog::selectedFiles）。
 * @details    无选择且 fileMode 不是 ExistingFile/ExistingFiles 时回落
 *             当前目录（qfiledialog.cpp:1291-1306；本机 Qt 6.8 探针
 *             F0/F5：AnyFile→[当前目录]、ExistingFile→空列表）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 深拷贝，调用方拥有，须
 *             XClassDelete；无效时返回空列表。
 */
XStringList* XFileDialog_selectedFiles(const XFileDialog* self);
/**
 * @brief      获取第一个已选文件副本（对标 QFileDialog::selectedFiles 首项）。
 * @details    与 selectedFiles() 同一回落口径（无选择时返回当前目录）。
 *             实例路径控件树已装配时，文件列表的单击/键盘选中会即时记入
 *             选择（对标 Qt selectedFiles 派生自 selectionModel/行编辑，
 *             qfiledialog.cpp:1222-1242），selectFile 同时回填文件名编辑
 *             （qfiledialog.cpp:1094-1097）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无选中或无效时返回空串。
 */
XString* XFileDialog_selectedFile(const XFileDialog* self);
/**
 * @brief      选中文件 URL 列表（对标 selectedUrls；从 selectedFiles 派生）。
 * @note       URL 以路径字符串承载（与 directoryUrl 同一口径）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 副本，调用方拥有，须 XClassDelete；
 *             无效时返回空列表。
 */
XStringList* XFileDialog_selectedUrls(const XFileDialog* self);
/**
 * @brief      设置目录 URL（对标 setDirectoryUrl）。
 * @details    本库 URL 以路径字符串承载且**单一事实源**：本函数即
 *             setDirectory（Qt 本地 URL 直接 setDirectory，
 *             qfiledialog.cpp:1031-1038）——与 directory() 恒联动，
 *             不存在两字段各自独立存储的矛盾态。X 侧 URL 恒为路径
 *             串，不做 QUrl::toLocalFile 转换。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      directory 目录 URL（即路径）；借用、深拷贝存储；可为
 *             NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setDirectoryUrl(XFileDialog* self, const XString* directory);
/**
 * @brief      获取目录 URL 副本（对标 directoryUrl）。
 * @details    由 directory() 派生（Qt：QUrl::fromLocalFile(
 *             directory().absolutePath())，qfiledialog.cpp:1040-1044
 *             同口径）——与 directory() 恒同值。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无目录时返回空串。
 */
XString* XFileDialog_directoryUrl(const XFileDialog* self);
/**
 * @brief      选中 URL（对标 selectUrl）。
 * @details    一行转发 selectFile（Qt 本地 URL →
 *             selectFile(url.toLocalFile())，qfiledialog.cpp:1099-1112；
 *             X 侧 URL 恒为路径串，不做 toLocalFile 转换）——相对名按
 *             当前目录补全、绝对名同时把 directory 切到其父目录，替换
 *             语义与 selectFile 完全一致。
 * @param      self 目标对话框；本参数或 url 为 NULL 时忽略。
 * @param      url 要选中的 URL（路径串）；借用、深拷贝存储。
 * @return     无返回值。
 */
void XFileDialog_selectUrl(XFileDialog* self, const XString* url);
/**
 * @brief      设置目录枚举过滤器位集（对标 setFilter(QDir::Filters)，
 *             qfiledialog.h:94-95；位值取 XDir.h 的 XDirFilter 枚举：
 *             Dirs|Files|Drives|NoSymLinks...，类型同域 int）。
 * @details    位集**真实接进目录枚举**（xff_listDir）：可见性位
 *             （Hidden/System/NoSymLinks/Readable/Writable/Executable/
 *             Modified/CaseSensitive）与 Dirs/Files 类型位参与合并；
 *             XDir_NoFilter(-1) 哨兵视为无限制，挡在合并式外。
 * @note       与名称过滤器（setNameFilter 的 "Images (*.png)" 文本
 *             通配）分属两个维度：本函数是目录枚举位标志（Qt 语义），
 *             不做文本通配。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      filters 目录枚举过滤位组合（XDirFilter 按位或）。
 * @return     无返回值。
 */
void XFileDialog_setFilter(XFileDialog* self, int filters);
/**
 * @brief      获取目录枚举过滤器位集（对标 filter()，qfiledialog.h:92）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前过滤位组合；无效时返回 0。缺省为 Qt 值
 *             AllEntries|NoDotAndDotDot|AllDirs（qfiledialog.cpp:166）。
 */
int XFileDialog_filter(const XFileDialog* self);
/**
 * @brief      设置 MIME 过滤器列表（对标 setMimeTypeFilters）。
 * @details    对齐 Qt 6.8 qfiledialog.cpp:1563-1574：逐 MIME 生成一条名称
 *             过滤器串（`注释 (通配…)`，application/octet-stream 特例为
 *             "All files (*)"，:1531-1544），**整体替换** nameFilters 并把
 *             当前选中落为首条（setNameFilters 的 useNameFilter(0)，
 *             qfiledialog.cpp:1437）；无法识别的 MIME 不产生名称过滤器
 *             （Qt `if (!text.isEmpty())` 同款），但**仍登记进
 *             mimeTypeFilters()**（:1573 在 setNameFilters 之后写入原列表）。
 *             Qt 用 QMimeDatabase 查表；本库内置「MIME 名 → 注释+通配」
 *             表（至少 image/*、text/html、application/octet-stream；
 *             image/* 是 Qt 的 QMimeDatabase 不认的分组写法，按任务口径
 *             内置为分组条目）。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      filters MIME 过滤器列表；借用、深拷贝存储；可为 NULL
 *             清空（同时把名称过滤器清空，Qt 空列表同款）。
 * @return     无返回值。
 */
void XFileDialog_setMimeTypeFilters(XFileDialog* self,
                                    const XStringList* filters);
/**
 * @brief      获取 MIME 过滤器列表副本（对标 mimeTypeFilters）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 深拷贝，调用方拥有，须 XClassDelete；
 *             未设置时返回空列表。
 */
XStringList* XFileDialog_mimeTypeFilters(const XFileDialog* self);
/**
 * @brief      选择 MIME 过滤器（对标 selectMimeTypeFilter）。
 * @details    对齐 Qt 6.8 qfiledialog.cpp:1593-1610：先按该 MIME 生成名称
 *             过滤器串（未知 MIME 生成空串 ⇒ **不改**当前名称过滤器），
 *             再经 selectNameFilter 切换——只有该串**在 nameFilters 内**
 *             才生效（qfiledialog.cpp:1455-1475）。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      filter 要选中的 MIME 过滤器；借用（不要求已在列表中）。
 * @return     无返回值。
 */
void XFileDialog_selectMimeTypeFilter(XFileDialog* self,
                                      const XString* filter);
/**
 * @brief      获取当前选中 MIME 过滤器副本（对标 selectedMimeTypeFilter）。
 * @details    对齐 Qt 6.8 qfiledialog.cpp:1616-1635：**由当前选中名称过滤器
 *             反推**——逐条重生成 mimeTypeFilters() 里各项的名称过滤器串
 *             （HideNameFilterDetails 置位时按 qt_strip_filters 去细节后
 *             比较，同 Qt :1627-1630），命中即返回该 MIME 名。
 *             未命中/无 MIME 列表返回空串（Qt 返回 null QString）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_selectedMimeTypeFilter(const XFileDialog* self);
/**
 * @brief      设置历史目录列表（对标 setHistory）。
 * @details    历史是**地址下拉的 per-dialog 历史**（Qt 交
 *             QFileSystemModel::setHistory）：控件树装配时先按本列表
 *             逐项插入地址下拉、再把当前目录置顶选中；运行期换目录
 *             （xff_cdEx）同步维护本列表（不接文件级全局后退栈——Qt
 *             history 为 per-dialog 状态）。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      history 历史目录列表；借用、深拷贝存储；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setHistory(XFileDialog* self, const XStringList* history);
/**
 * @brief      获取历史目录列表副本（对标 QFileDialog::history）。
 * @details    对齐 Qt 6.8 qfiledialog.cpp:1892-1903：先取地址下拉历史，
 *             再把**当前根目录**按「缺则追加」补进列表（Qt 用
 *             `currentHistory.contains(newHistory)` 判重后 append）。
 *             X 侧单一事实源为 `m_history` + `m_directory`（`m_history`
 *             即 lookInCombo->history() 的存储面）。Qt 的前置门
 *             `usingWidgets()`（qfiledialog.cpp:710-713 =
 *             `!nativeDialogInUse && qFileDialogUi`）在本库**恒真**：
 *             本库没有原生对话框路径（DontUseNativeDialog 位仅承载），
 *             也不存在「对话框对象在、控件树永不可建」的对外可见态
 *             ⇒ 恒按「存储历史 + 当前目录判重追加」产出，**不以
 *             `m_ffBuilt` 分叉**（旧实现在未首显时只回读存储历史、不
 *             追加当前目录，属已清除的有界差异）。
 *             分隔符不做 QDir::toNativeSeparators 转换（X 路径串统一
 *             '/'，见有界差异注）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 深拷贝，调用方拥有，须 XClassDelete；
 *             未设置历史且无当前目录时返回空列表。
 */
XStringList* XFileDialog_history(const XFileDialog* self);
/**
 * @brief      设置侧栏 URL 列表（对标 setSidebarUrls）。
 * @details    列表非空时导航窗格条目改由本列表产出（条目名取路径
 *             末段），替换固定内置表；导航点击的行→路径映射与装配
 *             共用同一「本对话框的导航条目」函数（xff_navEntries），
 *             行序一一对应。空列表回落内置表（Qt 语义一致）。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      urls 侧栏 URL 列表；借用、深拷贝存储；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setSidebarUrls(XFileDialog* self,
                                const XStringList* urls);
/**
 * @brief      获取侧栏 URL 列表副本（对标 sidebarUrls）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 深拷贝，调用方拥有，须 XClassDelete；
 *             未设置时返回空列表。
 */
XStringList* XFileDialog_sidebarUrls(const XFileDialog* self);
/**
 * @brief      设置支持协议列表（对标 setSupportedSchemes）。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      schemes 协议列表；借用、深拷贝存储；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setSupportedSchemes(XFileDialog* self,
                                     const XStringList* schemes);
/**
 * @brief      获取支持协议列表副本（对标 supportedSchemes）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XStringList 深拷贝，调用方拥有，须 XClassDelete；
 *             未设置时返回空列表。
 */
XStringList* XFileDialog_supportedSchemes(const XFileDialog* self);
/**
 * @brief      保存对话框状态（对标 saveState）。
 * @details    用 XDataStream 原语序列化**私有格式**：魔数 'XFD1' +
 *             版本 + viewMode + directory + history + sidebarUrls +
 *             表头状态（XHeaderView_saveState 产物，未建树时空承载）。
 *             @warning **不是** Qt QFileDialog::saveState 的
 *             0xbe/版本 4 blob——两种格式双向不兼容，不得与 Qt 产物
 *             互换（Qt 该 blob 为 QFileDialogPrivate 私有线格式，
 *             跨库本无兼容契约）。
 * @param      self 目标对话框；可为 NULL。
 * @param      out 输出字节容器（调用方提供存储）；本函数将其初始化后
 *             追加序列化字节；传入 NULL 时忽略。
 * @return     无返回值。
 */
void XFileDialog_saveState(const XFileDialog* self, XByteArray* out);
/**
 * @brief      恢复对话框状态（对标 restoreState）。
 * @details    解析 XFileDialog_saveState 的同一私有格式：魔数/版本
 *             不符或流读失败整体拒绝并返回 false（不做部分恢复，
 *             校验先行先例同 XHeaderView_restoreState）；通过则逐字段
 *             回填（viewMode/directory/history/sidebarUrls/表头）并在
 *             控件树已装配时刷新列表（xff_refresh）。
 * @param      self 目标对话框。
 * @param      state 先前保存的状态数据（借用；NULL 视为失败）。
 * @return     恢复成功返回 true。
 */
bool XFileDialog_restoreState(XFileDialog* self, const XByteArray* state);
/**
 * @brief      设置图标提供者（对标 setIconProvider）。
 * @details    对齐 Qt 6.8 qfiledialog.cpp:1946-1956：provider 交给文件模型，
 *             条目装饰（DecorationRole）即 provider 产物。本库的条目装饰
 *             消费点是 List 视图（xff_fillListView）：**provider 优先**，
 *             provider 返回空图标时回落 XStyle 标准位图（等价 Qt 缺省
 *             provider 的平台主题产物，见 XAbstractFileIconProvider 注记）。
 *             已装配时立即重列（Qt setSidebarUrls(同值) 的刷新效果）。
 *             同时把对话框的 DontUseCustomDirectoryIcons 选项推给
 *             provider（qfiledialog.cpp:794-799）。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      provider 提供者指针；借用、不取得所有权；可为 NULL 回落
 *             XStyle 缺省图标。
 * @return     无返回值。
 */
void XFileDialog_setIconProvider(XFileDialog* self,
                                 XAbstractFileIconProvider* provider);
/**
 * @brief      图标提供者（对标 iconProvider）。
 * @param      self 目标对话框；可为 NULL。
 * @return     先前记录的借用指针；未设置返回 NULL。
 */
XAbstractFileIconProvider* XFileDialog_iconProvider(const XFileDialog* self);
/**
 * @brief      设置条目代理（对标 setItemDelegate）。
 * @details    **接线语义**：控件树已装配时把委托接到文件列表视图
 *             （XAbstractItemView_setItemDelegate），未装配时仅登记、
 *             装配时（xff_buildInto）把登记值接入新视图。委托参与
 *             **编辑路径**（编辑器创建/取值回写）。
 * @details    **绘制面尚未消费（重要）**：文件列表视图是 **XTreeWidget**，
 *             而 §B5/P3-46 接线的绘制面消费点目前只在 XTableView 与
 *             XTableWidget 的 paintEvent 里——XTreeWidget/XTreeView/
 *             XListView 尚无 resolveDelegate → paint_base 调用点。故本
 *             对话框的自定义委托覆写 Paint **暂不会**改变文件列表的条目
 *             绘制（编辑行为不受影响）。待这些派生视图接入同一消费点后
 *             本条自动生效，口径与 XAbstractItemView 一致。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      delegate 代理指针（XItemDelegate* 或其派生）；借用、
 *             不取得所有权；可为 NULL 恢复默认。
 * @return     无返回值。
 */
void XFileDialog_setItemDelegate(XFileDialog* self, void* delegate);
/**
 * @brief      条目代理（对标 itemDelegate）。
 * @param      self 目标对话框；可为 NULL。
 * @return     控件树已装配时回读视图委托，否则回落登记值；未设置
 *             返回 NULL。
 */
void* XFileDialog_itemDelegate(const XFileDialog* self);
/**
 * @brief      设置代理模型（对标 setProxyModel；登记语义见 proxyModel）。
 * @details    对齐 Qt 6.8 qfiledialog.cpp:3156-3200 的登记面：同值/双 NULL
 *             早退，否则记录借用指针。**本库不换视图模型**（XGui 无
 *             XAbstractProxyModel 类型；文件列表是条目式填充，换入外观
 *             未知的 void* 模型会在视图 setModel 里按 XObject 解引用 ⇒
 *             崩溃面）。
 * @param      self 目标对话框；传入 NULL 时函数不执行任何操作。
 * @param      model 模型指针；借用、不取得所有权；可为 NULL 撤销登记。
 * @return     无返回值。
 */
void XFileDialog_setProxyModel(XFileDialog* self, void* model);
/**
 * @brief      代理模型（对标 proxyModel）。
 * @details    对齐 Qt 6.8 qfiledialog.cpp:3215-3219（`return d->proxyModel`；
 *             构造期缺省 nullptr，qfiledialog.cpp:517）。本库读取顺序：
 *             ① 控件树已装配时以**视图实际使用的模型**为准——List 视图的
 *             模型若不是对话框自己填行的源模型，即视为代理（任何外部
 *             装配路径换进来的模型都能被读到）；否则
 *             ② 回落 setProxyModel 的登记值（未装配期间的 Qt d->proxyModel
 *             等价态）。两者皆无 ⇒ **NULL**（Qt 缺省同值）。
 * @param      self 目标对话框；可为 NULL。
 * @return     代理模型借用指针；无代理返回 NULL。
 */
void* XFileDialog_proxyModel(const XFileDialog* self);
/**
 * @brief      设置默认后缀（对标 QFileDialog::setDefaultSuffix）。
 * @param      self 目标对话框。
 * @param      suffix 默认后缀（不含点号）；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setDefaultSuffix(XFileDialog* self, const XString* suffix);
/**
 * @brief      获取默认后缀副本（对标 QFileDialog::defaultSuffix）。
 * @param      self 目标对话框；可为 NULL。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             无效时返回空串。
 */
XString* XFileDialog_defaultSuffix(const XFileDialog* self);
/**
 * @brief      设置单个选项位（对标 QFileDialog::setOption）。
 * @param      self 目标对话框。
 * @param      option 选项位（XFileDialogOption）。
 * @param      on true=置位，false=清位。
 * @return     无返回值。
 */
void XFileDialog_setOption(XFileDialog* self, XFileDialogOption option, bool on);
/**
 * @brief      测试选项位（对标 QFileDialog::testOption）。
 * @param      self 目标对话框；可为 NULL。
 * @param      option 选项位（XFileDialogOption）。
 * @return     置位返回 true；无效返回 false。
 */
bool XFileDialog_testOption(const XFileDialog* self, XFileDialogOption option);
/**
 * @brief      设置整个选项位集（对标 QFileDialog::setOptions）。
 * @param      self 目标对话框。
 * @param      options 选项位组合。
 * @return     无返回值。
 */
void XFileDialog_setOptions(XFileDialog* self, XFileDialogOptions options);
/**
 * @brief      获取选项位集（对标 QFileDialog::options）。
 * @param      self 目标对话框；可为 NULL。
 * @return     当前选项位组合；无效返回 0。
 */
XFileDialogOptions XFileDialog_options(const XFileDialog* self);
/**
 * @brief      设置指定标签角色的文本（对标 QFileDialog::setLabelText）。
 * @details    接线口径（装配时生效）：FileName → 文件名/文件夹标签；
 *             FileType → 文件类型标签；Reject → 取消按钮文本；
 *             Accept → 确定按钮文本（既有）；**LookIn 无对应控件**
 *             （Win10 风格地址行没有「目录:」标签），仅存取。
 * @param      self 目标对话框。
 * @param      label 标签角色（XFileDialogDialogLabel）。
 * @param      text 标签文本；可为 NULL 清空。
 * @return     无返回值。
 */
void XFileDialog_setLabelText(XFileDialog* self, XFileDialogDialogLabel label,
                              const XString* text);
/**
 * @brief      获取指定标签角色的文本副本（对标 QFileDialog::labelText）。
 * @param      self 目标对话框；可为 NULL。
 * @param      label 标签角色（XFileDialogDialogLabel）。
 * @return     新建的 XString 拷贝，调用方拥有，须 XClassDelete；
 *             未设置时返回空串。
 */
XString* XFileDialog_labelText(const XFileDialog* self, XFileDialogDialogLabel label);

/* ==================== 静态便捷函数（对标 QFileDialog） ====================
 * 出参 `selectedFilterIndex` 的**两条路**（Qt 6.8 语义，不许混写）：
 *  - **GUI 路径**：只有 Accepted 才写出（qfiledialog.cpp:2146-2148
 *    getOpenFileUrl / :2258-2260 getOpenFileUrls / :2489-2491
 *    getSaveFileUrl 的 `*selectedFilter = ...` 全在
 *    `if (execResult == QDialog::Accepted)` 内）⇒ **取消时调用方传入值
 *    原样保留**（旧实现入口处无条件清零，取消即丢传入值，已根修）。
 *    Qt 的 `QString *selectedFilter` 是「输入选中 + 输出回填」同一形参；
 *    X 侧拆成 initialFilter 入参 + int* 下标出参（形状差异），输入语义
 *    在构造后、exec 前应用（同 :2143-2144 / :2255-2256 / :2486-2487）。
 *  - **无 GUI 桩路径**（无 XGuiApplication，见 .c 的 xff_guiReady）：
 *    维持本库自有约定——返回空串/空列表，`selectedFilterIndex` 回填
 *    （旧入口置 0；`_3`/`_4` 回填初始过滤器下标，未命中/未给 0）。桩路径
 *    没有「用户取消」面，故不套用 Accepted 门。 */

/**
 * @brief      获取单个打开文件名（对标 QFileDialog::getOpenFileName）。
 * @note       无 GUI 桩路径：返回空串，selectedFilterIndex 按桩约定置 0
 *             （GUI 路径仅 Accepted 写出，取消保留调用方传入值；见节首注）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getOpenFileName(XWidget* parent, const XString* caption,
                                     const XString* dir, const XString* filter,
                                     int* selectedFilterIndex);
/**
 * @brief      获取单个打开文件名（UTF-8 重载）。
 * @note       无 GUI 桩路径：返回空串，selectedFilterIndex 按桩约定置 0
 *             （GUI 路径仅 Accepted 写出，取消保留调用方传入值；见节首注）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录（UTF-8）；可为 NULL。
 * @param      filter 名称过滤器（UTF-8）；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getOpenFileName_2(XWidget* parent, const char* caption,
                                       const char* dir, const char* filter,
                                       int* selectedFilterIndex);
/**
 * @brief      获取单个打开文件名（带初始选中过滤器重载）。
 * @details    补齐 Qt 静态入口 `QString *selectedFilter` 的**输入**语义
 *             （qfiledialog.cpp:2143-2144：非空即
 *             `dialog->selectNameFilter(*selectedFilter)`，建框后、exec
 *             前应用）：旧 `_2` 只能回填下标、不能指定初始选中。
 *             initialFilter 不在 filter 拆分列表内时不改变选中（同
 *             `XFileDialog_selectNameFilter` 的 findText 判定）。
 * @note       `outDialog` 为可选回执（**非 Qt API**，对齐测试/诊断用）：
 *             **仅无 GUI 桩路径**（无 XGuiApplication，见 .c 的
 *             xff_guiReady）回传按本入口参数构建的临时实例——未 exec、
 *             未装配控件树，调用方拥有，须 XClassDelete；GUI 路径实例
 *             已在 exec 后回收，`*outDialog` 恒 NULL。可为 NULL（不关心）。
 *             无 GUI 桩路径：返回空串，selectedFilterIndex 回填初始过滤器
 *             在列表中的下标（未命中 0）——桩路径自有约定；GUI 路径仅
 *             Accepted 写出，**取消保留调用方传入值**。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      initialFilter 初始选中过滤器；NULL/空串不改变首条缺省。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @param      outDialog 可选：无 GUI 桩路径临时实例回执（见 @note）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getOpenFileName_3(XWidget* parent, const XString* caption,
                                       const XString* dir, const XString* filter,
                                       const XString* initialFilter,
                                       int* selectedFilterIndex,
                                       XFileDialog** outDialog);
/**
 * @brief      获取单个打开文件名（带初始过滤器与选项重载）。
 * @details    补齐 Qt 静态入口 `Options` 形参：Qt `getOpenFileName` /
 *             `getOpenFileUrl` 收 `options` 后填入 `QFileDialogArgs`
 *             （qfiledialog.cpp:2083-2100 / :2129-2150，args.options 在
 *             :361-369 落实），旧 X 静态打开入口把 options 硬编码 0 ⇒
 *             `ReadOnly`/`HideNameFilterDetails`/`DontUseNativeDialog`
 *             无法从便捷函数下发。本重载把 options 原样交给对话框
 *             （GUI 路径 `xff_buildDialog`、无 GUI 桩路径
 *             `xfiledialog_tempSetup` 均走 `XFileDialog_setOptions`，
 *             建框后、exec 前生效），与已带 options 的
 *             `XFileDialog_getSaveFileName_3` 对称。
 * @note       `_3` 签名与行为不变（继续硬传 0）；本重载是纯增量入口。
 *             其余口径同 `XFileDialog_getOpenFileName_3`：无 GUI 桩路径
 *             返回空串，selectedFilterIndex 回填初始过滤器在列表中的
 *             下标（未命中/未给 0）；GUI 路径仅 Accepted 写出（取消保留
 *             调用方传入值）。`outDialog` 仅无 GUI 桩路径回传临时
 *             实例（调用方拥有，须 XClassDelete），GUI 路径恒 NULL，可为
 *             NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      initialFilter 初始选中过滤器；NULL/空串不改变首条缺省。
 * @param      options 选项位集（如 ReadOnly/DontUseNativeDialog）；exec 前生效。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @param      outDialog 可选：无 GUI 桩路径临时实例回执（见 @note）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getOpenFileName_4(XWidget* parent, const XString* caption,
                                       const XString* dir, const XString* filter,
                                       const XString* initialFilter,
                                       XFileDialogOptions options,
                                       int* selectedFilterIndex,
                                       XFileDialog** outDialog);
/**
 * @brief      获取多个打开文件名（对标 QFileDialog::getOpenFileNames）。
 * @note       无 GUI 桩路径：返回空列表，selectedFilterIndex 按桩约定置 0
 *             （GUI 路径仅 Accepted 写出，取消保留调用方传入值；见节首注）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XStringList，调用方拥有，须 XClassDelete。
 */
XStringList* XFileDialog_getOpenFileNames(XWidget* parent, const XString* caption,
                                          const XString* dir, const XString* filter,
                                          int* selectedFilterIndex);
/**
 * @brief      获取多个打开文件名（UTF-8 重载）。
 * @note       无 GUI 桩路径：返回空列表，selectedFilterIndex 按桩约定置 0
 *             （GUI 路径仅 Accepted 写出，取消保留调用方传入值；见节首注）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录（UTF-8）；可为 NULL。
 * @param      filter 名称过滤器（UTF-8）；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XStringList，调用方拥有，须 XClassDelete。
 */
XStringList* XFileDialog_getOpenFileNames_2(XWidget* parent, const char* caption,
                                            const char* dir, const char* filter,
                                            int* selectedFilterIndex);
/**
 * @brief      获取多个打开文件名（带初始选中过滤器重载）。
 * @details    补齐 Qt 静态入口 `QString *selectedFilter` 的输入语义
 *             （qfiledialog.cpp:2255-2256：建框后、exec 前非空即
 *             `selectNameFilter`）。其余行为与
 *             `XFileDialog_getOpenFileNames` 完全一致（ExistingFiles 真
 *             多选弹窗；无 GUI 环境返回空列表）。
 * @note       `outDialog` 语义与 `XFileDialog_getOpenFileName_3` 同
 *             （仅无 GUI 桩路径回传临时实例，调用方拥有须 XClassDelete；
 *             GUI 路径恒 NULL）；可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      initialFilter 初始选中过滤器；NULL/空串不改变首条缺省。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @param      outDialog 可选：无 GUI 桩路径临时实例回执（见 @note）。
 * @return     新建的 XStringList，调用方拥有，须 XClassDelete。
 */
XStringList* XFileDialog_getOpenFileNames_3(XWidget* parent,
                                            const XString* caption,
                                            const XString* dir,
                                            const XString* filter,
                                            const XString* initialFilter,
                                            int* selectedFilterIndex,
                                            XFileDialog** outDialog);
/**
 * @brief      获取保存文件名（对标 QFileDialog::getSaveFileName）。
 * @note       无 GUI 桩路径：返回空串，selectedFilterIndex 按桩约定置 0
 *             （GUI 路径仅 Accepted 写出，取消保留调用方传入值；见节首注）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getSaveFileName(XWidget* parent, const XString* caption,
                                     const XString* dir, const XString* filter,
                                     int* selectedFilterIndex);
/**
 * @brief      获取保存文件名（UTF-8 重载）。
 * @note       无 GUI 桩路径：返回空串，selectedFilterIndex 按桩约定置 0
 *             （GUI 路径仅 Accepted 写出，取消保留调用方传入值；见节首注）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录（UTF-8）；可为 NULL。
 * @param      filter 名称过滤器（UTF-8）；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getSaveFileName_2(XWidget* parent, const char* caption,
                                       const char* dir, const char* filter,
                                       int* selectedFilterIndex);
/**
 * @brief      获取保存文件名（带初始过滤器与选项重载）。
 * @details    对齐 Qt 6.8 `getSaveFileUrl` 的静态装配顺序
 *             （qfiledialog.cpp:2468-2495：构造时 `args.options=options`、
 *             建框后 `setAcceptMode(AcceptSave)`，再对非空 selectedFilter
 *             调 `selectNameFilter`，最后 exec）：
 *             - `initialFilter` 补齐 `QString *selectedFilter` 的**输入**
 *               选中（旧 `_2` 仅回填下标）；
 *             - `options` 补齐 Qt `Options` 形参——其中
 *               `XFileDialog_DontConfirmOverwrite` 已被 accept 消费
 *               （.c 的 XFileDialog_accept AnyFile 分支），旧静态入口
 *               硬编码 0 ⇒ 无法从便捷函数关闭覆盖确认；本重载原样传给
 *               对话框（exec 前生效）。
 * @note       其余口径同 `XFileDialog_getSaveFileName`（dir 可含文件名：
 *             非现存路径按「父目录 + 预填名」拆分）。无 GUI 桩路径：
 *             返回空串，selectedFilterIndex 回填初始过滤器在列表
 *             中的下标（未命中/未给 0）；GUI 路径仅 Accepted 写出
 *             （**取消保留调用方传入值**）。
 *             `outDialog` 语义与 `XFileDialog_getOpenFileName_3` 同（仅
 *             无 GUI 桩路径回传临时实例，调用方拥有须 XClassDelete；
 *             GUI 路径恒 NULL）；可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录或完整保存路径；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      initialFilter 初始选中过滤器；NULL/空串不改变首条缺省。
 * @param      options 选项位集（如 DontConfirmOverwrite）；exec 前生效。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @param      outDialog 可选：无 GUI 桩路径临时实例回执（见 @note）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getSaveFileName_3(XWidget* parent, const XString* caption,
                                       const XString* dir, const XString* filter,
                                       const XString* initialFilter,
                                       XFileDialogOptions options,
                                       int* selectedFilterIndex,
                                       XFileDialog** outDialog);
/**
 * @brief      获取已存在目录（对标 QFileDialog::getExistingDirectory）。
 * @note       无 GUI 对话框环境：返回空串。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getExistingDirectory(XWidget* parent, const XString* caption,
                                          const XString* dir);
/**
 * @brief      获取已存在目录（UTF-8 重载）。
 * @note       无 GUI 对话框环境：返回空串。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录（UTF-8）；可为 NULL。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getExistingDirectory_2(XWidget* parent, const char* caption,
                                            const char* dir);

/**
 * @brief      获取单个打开文件 URL（对标 QFileDialog::getOpenFileUrl）。
 * @note       本库 URL 以路径字符串承载（无 QUrl 设施，与 selectedUrls/
 *             directoryUrl 同一口径），行为与 getOpenFileName 完全一致；
 *             Qt 尾参 supportedSchemes（协议过滤）无对应设施不提供。
 *             无 GUI 对话框环境：返回空串，selectedFilterIndex 置 0。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getOpenFileUrl(XWidget* parent, const XString* caption,
                                    const XString* dir, const XString* filter,
                                    int* selectedFilterIndex);
/**
 * @brief      获取单个打开文件 URL（UTF-8 重载）。
 * @note       语义同 getOpenFileUrl。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录（UTF-8）；可为 NULL。
 * @param      filter 名称过滤器（UTF-8）；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getOpenFileUrl_2(XWidget* parent, const char* caption,
                                      const char* dir, const char* filter,
                                      int* selectedFilterIndex);
/**
 * @brief      获取保存文件 URL（对标 QFileDialog::getSaveFileUrl）。
 * @note       URL 以路径字符串承载（同 getOpenFileUrl 注记），行为与
 *             getSaveFileName 完全一致；supportedSchemes 不提供。
 *             无 GUI 对话框环境：返回空串，selectedFilterIndex 置 0。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录或完整保存路径；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getSaveFileUrl(XWidget* parent, const XString* caption,
                                    const XString* dir, const XString* filter,
                                    int* selectedFilterIndex);
/**
 * @brief      获取保存文件 URL（UTF-8 重载）。
 * @note       语义同 getSaveFileUrl。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录或完整保存路径（UTF-8）；可为 NULL。
 * @param      filter 名称过滤器（UTF-8）；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getSaveFileUrl_2(XWidget* parent, const char* caption,
                                      const char* dir, const char* filter,
                                      int* selectedFilterIndex);
/**
 * @brief      获取已存在目录 URL（对标 QFileDialog::getExistingDirectoryUrl）。
 * @note       URL 以路径字符串承载（同 getOpenFileUrl 注记），行为与
 *             getExistingDirectory 完全一致；supportedSchemes 不提供。
 *             无 GUI 对话框环境：返回空串。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getExistingDirectoryUrl(XWidget* parent,
                                             const XString* caption,
                                             const XString* dir);
/**
 * @brief      获取已存在目录 URL（UTF-8 重载）。
 * @note       语义同 getExistingDirectoryUrl。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录（UTF-8）；可为 NULL。
 * @return     新建的 XString，调用方拥有，须 XClassDelete。
 */
XString* XFileDialog_getExistingDirectoryUrl_2(XWidget* parent,
                                               const char* caption,
                                               const char* dir);
/**
 * @brief      获取多个打开文件 URL（对标 QFileDialog::getOpenFileUrls）。
 * @note       URL 以路径字符串承载（同 getOpenFileUrl 注记），行为与
 *             getOpenFileNames 完全一致；supportedSchemes 不提供。
 *             无 GUI 对话框环境：返回空列表，selectedFilterIndex 置 0。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题；可为 NULL。
 * @param      dir 起始目录；可为 NULL。
 * @param      filter 名称过滤器；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XStringList，调用方拥有，须 XClassDelete。
 */
XStringList* XFileDialog_getOpenFileUrls(XWidget* parent,
                                         const XString* caption,
                                         const XString* dir,
                                         const XString* filter,
                                         int* selectedFilterIndex);
/**
 * @brief      获取多个打开文件 URL（UTF-8 重载）。
 * @note       语义同 getOpenFileUrls。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      caption 对话框标题（UTF-8）；可为 NULL。
 * @param      dir 起始目录（UTF-8）；可为 NULL。
 * @param      filter 名称过滤器（UTF-8）；可为 NULL。
 * @param      selectedFilterIndex 输出：选中的过滤器下标（**仅 GUI 路径
 *             Accepted 写出**；取消保留调用方传入值；无 GUI 桩路径按节首
 *             桩约定回填；可为 NULL）。
 * @return     新建的 XStringList，调用方拥有，须 XClassDelete。
 */
XStringList* XFileDialog_getOpenFileUrls_2(XWidget* parent,
                                           const char* caption,
                                           const char* dir,
                                           const char* filter,
                                           int* selectedFilterIndex);

/**
 * @brief      文件内容读取回调（对标 getOpenFileContent 的
 *             fileContentsReady；函数指针+userData 惯例仿
 *             XHostInfo_Callback/XPermissionCallback）。
 * @param      userData 调用方透传上下文。
 * @param      fileName 选中文件路径（仅回调期内有效，不得长期持有）。
 * @param      content 文件全部字节（仅回调期内有效；读取失败为 NULL）。
 */
typedef void (*XFileDialogFileContentReady)(void* userData,
                                            const XString* fileName,
                                            const XByteArray* content);

/**
 * @brief      选文件并读全部字节（对标 QFileDialog::getOpenFileContent）。
 * @note       有 GUI 对话框环境：弹真实打开对话框（应用模态），确认后
 *             读文件全部字节并同步回调 ready；取消或读取失败不回调。
 *             无 GUI 环境（无 XCoreApplication 实例）或不支持目录列举
 *             （XFILE_ON/XDIR_ON 关闭）时无操作（等效用户取消）。
 * @param      nameFilter 名称过滤器；可为 NULL 不过滤。
 * @param      ready 读取就绪回调；NULL 时本函数无意义（直接返回）。
 * @param      userData 回调透传上下文；可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 */
void XFileDialog_getOpenFileContent(const XString* nameFilter,
                                    XFileDialogFileContentReady ready,
                                    void* userData, XWidget* parent);
/**
 * @brief      选文件并读全部字节（UTF-8 重载）。
 * @note       语义同 getOpenFileContent。
 * @param      nameFilter 名称过滤器（UTF-8）；可为 NULL 不过滤。
 * @param      ready 读取就绪回调；NULL 时本函数直接返回。
 * @param      userData 回调透传上下文；可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 */
void XFileDialog_getOpenFileContent_2(const char* nameFilter,
                                      XFileDialogFileContentReady ready,
                                      void* userData, XWidget* parent);
/**
 * @brief      选保存位置并写入全部字节（对标 QFileDialog::saveFileContent）。
 * @note       有 GUI 对话框环境：弹真实保存对话框（应用模态），
 *             fileNameHint 按保存路径语义拆分预填（现存目录→起始目录；
 *             非现存路径→“父目录+末段文件名”；无分隔符→纯预填名），
 *             确认后把 content 写入所选路径（覆盖）。取消不写盘。
 *             无 GUI 环境或目录列举不支持时无操作（等效用户取消）。
 *             Qt 6.8 版无完成回调，本函数同为写完即返回。
 * @param      content 待写入字节；NULL 时本函数直接返回。
 * @param      fileNameHint 保存文件名提示；可为 NULL（无预填）。
 * @param      parent 父控件借用指针；可为 NULL。
 */
void XFileDialog_saveFileContent(const XByteArray* content,
                                 const XString* fileNameHint,
                                 XWidget* parent);
/**
 * @brief      选保存位置并写入全部字节（UTF-8 重载）。
 * @note       语义同 saveFileContent。
 * @param      content 待写入字节；NULL 时本函数直接返回。
 * @param      fileNameHint 保存文件名提示（UTF-8）；可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 */
void XFileDialog_saveFileContent_2(const XByteArray* content,
                                   const char* fileNameHint,
                                   XWidget* parent);

/* ==================== 信号（对标 QFileDialog） ==================== */

/**
 * @brief      单个文件选中信号（对标 QFileDialog::fileSelected）。
 * @param      self 目标对话框。
 * @param      file 选中的文件路径（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_fileSelected_signal(XFileDialog* self, const XString* file);
/**
 * @brief      多个文件选中信号（对标 QFileDialog::filesSelected）。
 * @param      self 目标对话框。
 * @param      files 选中的文件列表（XStringList*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_filesSelected_signal(XFileDialog* self, const XStringList* files);
/**
 * @brief      当前路径变化信号（对标 QFileDialog::currentChanged）。
 * @param      self 目标对话框。
 * @param      path 当前路径（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_currentChanged_signal(XFileDialog* self, const XString* path);
/**
 * @brief      目录进入信号（对标 QFileDialog::directoryEntered）。
 * @param      self 目标对话框。
 * @param      directory 进入的目录（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_directoryEntered_signal(XFileDialog* self, const XString* directory);
/**
 * @brief      过滤器选中信号（对标 QFileDialog::filterSelected）。
 * @param      self 目标对话框。
 * @param      filter 选中的过滤器（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_filterSelected_signal(XFileDialog* self, const XString* filter);
/**
 * @brief      单个 URL 选中信号（对标 QFileDialog::urlSelected）。
 * @note       URL 以路径字符串承载（与 selectedUrls 同一口径），载荷与
 *             fileSelected 同型。
 * @param      self 目标对话框。
 * @param      url 选中的 URL（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_urlSelected_signal(XFileDialog* self, const XString* url);
/**
 * @brief      多个 URL 选中信号（对标 QFileDialog::urlsSelected）。
 * @param      self 目标对话框。
 * @param      urls 选中的 URL 列表（XStringList*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_urlsSelected_signal(XFileDialog* self, const XStringList* urls);
/**
 * @brief      当前 URL 变化信号（对标 QFileDialog::currentUrlChanged）。
 * @param      self 目标对话框。
 * @param      url 当前 URL（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_currentUrlChanged_signal(XFileDialog* self, const XString* url);
/**
 * @brief      目录 URL 进入信号（对标 QFileDialog::directoryUrlEntered）。
 * @param      self 目标对话框。
 * @param      directory 进入的目录 URL（XString*，载荷深拷贝）。
 * @return     信号标识。
 */
void* XFileDialog_directoryUrlEntered_signal(XFileDialog* self,
                                             const XString* directory);

#endif /* XWIDGET_ON && XDIALOG_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XFILEDIALOG_H */
