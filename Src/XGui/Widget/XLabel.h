/******************************************************************************
 * @file       XLabel.h
 * @brief      XLabel 标签控件（对标 Qt 6.8 QLabel，公开 API 的 C 适配）。
 * @details    XLabel 继承 XFrame（QLabel : QFrame），在控件矩形内显示
 *             文本、像素图、绘图记录或影片的单内容单元：
 *             - 文本显示：纯文本完整支持（换行、wordWrap 自动断行、对齐、
 *               边距/缩进、程序化选择渲染）；AutoText 自动检测 HTML；
 *               RichText/MarkdownText 支持最小子集（剥标签/标记、5 种
 *               HTML 实体、<a href> 与 [label](url) 链接记录、<br>/<p>
 *               与 Markdown 段落换行、**行内图片**（`<img src>` 与
 *               `![alt](url)`：资源经**资源提供者/内持文档的 loadResource
 *               链**解析，命中者在绘制路径按行内尺寸画出，占位符用
 *               U+FFFC OBJECT REPLACEMENT CHARACTER，行宽按图片显示宽
 *               计入）。完整 HTML/Markdown 渲染引擎不在范围内，注释中
 *               列明不支持项；
 *             - 文本绘制使用内置 8x16 等宽点阵字体（XPainter_drawText8x16
 *               系列），不依赖平台字体/资源，嵌入式可用；非 ASCII 用
 *               空心方框替换字形，因此不建议用于正文级中文显示；
 *             - 像素图按 alignment 在内容区内对齐，setScaledContents 时
 *               拉伸填满；绘图记录（XPicture）与影片（XMovie）语义一致；
 *             - 链接交互（LinksAccessibleByMouse）：悬停发 linkHovered、
 *               按下再释放于链接上发 linkActivated；openExternalLinks
 *               为 true 时链接激活交平台服务外开
 *               （XPlatformServices_openUrlOnce）并**不再发 linkActivated**
 *               （对标 Qt qwidgettextcontrol.cpp:2956-2962：openUrl 的返回
 *               值被忽略，外开失败同样不发信号）；无平台集成
 *               （XPLATFORMINTEGRATION_ON == 0，⇔ Qt 的
 *               QT_NO_DESKTOPSERVICES）时恒发 linkActivated；
 *             - 伙伴助记符（对齐 Qt QLabel::setBuddy 的 '&' 语义）：设置
 *               伙伴控件后，显示文本中的单个 '&' 作为助记符标记从显示
 *               文本移除（"&&" 折叠为一个字面 '&'），其后的字符绘制
 *               下划线；助记键经 XShortcut 全局表注册（窗口级上下文），
 *               激活时把焦点交给伙伴（伙伴为抽象按钮时改走
 *               animateClick），与 Qt 的 QLabelPrivate::updateShortcut /
 *               QLabel::event(Shortcut) 同构。登记范围对齐
 *               QKeySequence::mnemonic 的字符口径：任意可打印字符都登记
 *               （ASCII 标点/数字、CJK 码位；字母按平台按键归一为大写
 *               键码）。受限项：XShortcut 目前只承载单键键码、不承载
 *               修饰位，因此助记键不强制 Qt 的 Alt 前缀（由焦点控件
 *               ShortcutOverride 兜底文本输入），空格助记符不登记（Qt
 *               的 Alt+Space 在无修饰位承载时会被空格激活语义吞掉）；
 *             - 选择/链接交互承载（对齐迁移，2026-09-19 审计第四章）：
 *               对标 Qt QLabel 可交互时内持 QWidgetTextControl 的宿主
 *               形态，本控件内持 XTextControl（Src/XGui/Text/XTextControl.h）
 *               实例：光标/选区状态机（anchor/position 对）、键盘扩展
 *               选择、程序化选区、选中复制、键盘链接导航（Tab/回车）
 *               与悬停链接状态归控制器；壳保留内容选择/布局/绘制入口/
 *               focusPolicy 推导与 link 信号转发。控制器的文档与锚点
 *               注册表在显示文本重建时同步（setText 路径），选区以
 *               文档绝对 UTF-8 字节偏移承载，公开 API 仍维持 UTF-16
 *               码元契约（换算在壳适配层）；
 *             - 尺寸提示对标 QLabelPrivate::sizeForWidth：文本尺寸 =
 *               (文本宽高 + 2*margin +/- indent) + 边框 contentsMargins；
 *               wordWrap 时高度随宽度变化（hasHeightForWidth）。断行机会
 *               对齐 Qt QTextLayout 的 Unicode Line_Break 子集：词间空格、
 *               CJK 字符两侧（含与拉丁词相邻处）、句读/闭括号不落行首、
 *               开括号不落行尾；minimumSizeHint 宽因此是「最长不可断
 *               单元」（CJK 文本 = 单字宽，而不是整串宽）；
 *             - 默认属性与 Qt 一致：初始文本空、AutoText、Left|VCenter、
 *               margin=0、indent=-1、wordWrap=false、scaledContents=false、
 *               openExternalLinks=false、交互标志 LinksAccessibleByMouse、
 *               尺寸策略 Preferred/Preferred + ControlType=Label。
 *             本模块不依赖任何平台 API，嵌入式可用；绘制全部走 XPainter。
 * @note       模块总开关 XLABEL_ON 定义于 XGuiConfig.h；XLABEL_ON=0 时
 *             裁剪整个 XLabel 公共 API。XLabel 依赖 XWIDGET_ON 与
 *             XFRAME_ON（父类能力）以及 XSTRING_ON（文本存储）；XPixmap
 *             /XPicture/XMovie 为可选显示内容，均可用空对象表达；
 *             影片显示能力还受 XMOVIE_ON（XGuiConfig.h）独立裁剪，
 *             置 0 时 movie()/setMovie() 保留借用指针语义，影片分支
 *             退出尺寸计算与绘制（guard-review-0020 批次 2）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XLABEL_H
#define XLABEL_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XFrame.h"
#include "XString.h"
#include "XPixmap.h"
#include "XAlignment.h"
#include "XTextDocument.h" /* XTDResourceProviderFunc（资源提供者回调类型） */

#if XWIDGET_ON && XFRAME_ON && XLABEL_ON

/* ==================== 对象前向声明 ==================== */

/** @brief XPicture 绘图记录前向声明（XLabel 以指针持有；完整 API 见 XPicture.h）。 */
typedef struct XPicture XPicture;
/** @brief XMovie 影片前向声明（借用指针；完整 API 见 XMovie.h）。 */
typedef struct XMovie XMovie;
/** @brief XShortcut 快捷键前向声明（伙伴助记符绑定；完整 API 见 XShortcut.h）。 */
typedef struct XShortcut XShortcut;
/** @brief XLabel 标签控件前向声明（完整类型见后文）。 */
typedef struct XLabel XLabel;
/**
 * @brief XTextControl 文本控制器前向声明（选择/链接交互的宿主对象）。
 * @details 完整类型与 API 见 Src/XGui/Text/XTextControl.h（私有控制器，
 *          对标 Qt QWidgetTextControl）；XLabel 仅以不透明指针内持，
 *          公开头文件不暴露控制器细节。
 */
typedef struct XTextControl XTextControl;

/* ==================== 虚函数表（覆盖 XWidget 派生槽位） ==================== */

/**
 * @brief XLabel 虚函数表枚举。
 * @details 槽位数量与 XWidget 完全一致；XLabel 不新增槽位，仅重载
 *          XClass 的 Copy/Move/Deinit 与 XObject 的 Event、XWidget 的
 *          PaintEvent/ChangeEvent/Mouse*Event/Focus*Event。
 */
XCLASS_DEFINE_BEGING(XLabel)
XCLASS_DEFINE_EXTEND_END(XLabel, XFrame)

/* ==================== 文本格式（对标 Qt 6.8 Qt::TextFormat） ==================== */

/** @brief 文本解释格式（对标 Qt::TextFormat，数值完全一致）。 */
typedef enum XLabelTextFormat
{
    XLabelTextFormat_PlainText    = 0, /**< 纯文本：原样显示。 */
    XLabelTextFormat_RichText     = 1, /**< 富文本：HTML 子集（见文件头注释）。 */
    XLabelTextFormat_AutoText     = 2, /**< 自动检测（默认）：像 HTML 则按富文本，否则纯文本。 */
    XLabelTextFormat_MarkdownText = 3  /**< Markdown 子集（链接/强调标记/标题）。 */
} XLabelTextFormat;

/* ==================== 文本交互标志（对标 Qt 6.8 Qt::TextInteractionFlag） ==================== */

/** @brief 文本交互标志位（对标 Qt::TextInteractionFlag，数值完全一致）。 */
typedef enum XLabelTextInteractionFlag
{
    XLabelTextInteraction_NoTextInteraction          = 0x00, /**< 无交互。 */
    XLabelTextInteraction_TextSelectableByMouse      = 0x01, /**< 鼠标可选（拖选与双击选词）。 */
    XLabelTextInteraction_TextSelectableByKeyboard   = 0x02, /**< 键盘可选（方向键、Home/End、Ctrl+A）。 */
    XLabelTextInteraction_LinksAccessibleByMouse     = 0x04, /**< 鼠标可访问链接（默认）。 */
    XLabelTextInteraction_LinksAccessibleByKeyboard  = 0x08, /**< 键盘可访问链接（增量已实现：Tab/Shift+Tab 循环聚焦锚点、回车激活）。 */
    XLabelTextInteraction_TextEditable               = 0x10  /**< 可编辑（键盘编辑/剪贴板/IME 经控制器承载；编辑结果回写**显示文本**，`text()` 仍返回 setText 的原串——与 Qt 的 text 属性同义）。 */
} XLabelTextInteractionFlag;
/** @brief 文本交互标志组合类型（多个标志位按位或）。 */
typedef uint32_t XLabelTextInteractionFlags;

/* [resourceProvider 族 2026-11-18 落地 · 对齐缺口 51 收口]
   事实核对：Qt 6.8 确有
   `QTextDocument::ResourceProvider resourceProvider() const` /
   `setResourceProvider(const QTextDocument::ResourceProvider&)`
   （/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets/qlabel.h:61-62）——
   2026-10-25 以「Qt 无此 API」为由删除的理由不成立。
   本轮按 Qt 6.8 真语义接线（qlabel.cpp:1350-1354 取值 / :1363-1369 赋值 /
   :1533-1534 建控件时透传）：
   - 标签**自存**提供者（对标 QLabelPrivate::resourceProvider），并
     **透传**给内持 XTextControl 的文档（对标 d->control->document()->
     setResourceProvider）；**取值顺序照 Qt 原文**：控件文档存在时返回
     **文档侧**的 provider（文档才是真正参与资源解析的一方），文档缺失
     才回退标签自存值（[复核修正 2026-11-18] 此前恒返回标签自存值，
     与 Qt 取反，已改正）；
   - C 侧无可承接的函数对象值类型 ⇒ 回调收成**普通函数指针 + userData**
     （复用框架既有的 XTDResourceProviderFunc，见 XTextDocument.h:354-355），
     **不另造类型**；
   - 消费点真实存在：富文本 `<img src="URL">`（及 Markdown `![alt](URL)`）
     在**内容构建**（setText → 显示文本重建）时经**内持文档的
     XTextDocument_loadResource** 解析（文档链：文档级 provider → 进程级
     默认 provider → 抓取回调 → 本地文件），命中者在**绘制路径**按行内
     尺寸画出（占位符用 U+FFFC OBJECT REPLACEMENT CHARACTER，与 Qt
     QTextDocument 的对象占位字符同构）。
   ⇒ 原「存而不用」的死接口顾虑已消除（资源提供者真的被调用、产出的
   图像真的画到屏幕上）。 */

/**
 * @brief      富文本图片运行（内部记录单元；`<img src>` 解析产物）。
 * @details    字段含义：
 *             - m_offset：占位符（U+FFFC）在显示文本中的 UTF-8 字节偏移
 *               （占位符本身占 3 字节；助记符改写后同步重映射）；
 *             - m_url：图片 URL（拥有）；
 *             - m_image：按显示尺寸缩放后的图像（**拥有 XImage 对象**；
 *               其像素缓冲与提供者载荷是**引用计数共享（COW）**而非深
 *               拷贝——同尺寸时 XImage_scaled 走 XClassCopy 隐式共享，
 *               见 XImage.c:4591-4595；所有权安全，引用计数见
 *               XImage.c:584）；
 *             - m_width/m_height：显示尺寸（px；等比缩放到不超过行高）。
 *             调用方不得手工修改；由 XLabel 内部维护。
 */
typedef struct XLabelImageRun
{
    int      m_offset;  /**< 占位符在显示文本中的字节偏移。 */
    XString* m_url;     /**< 图片 URL（拥有）。 */
    XImage*  m_image;   /**< 缩放后的图像（拥有；NULL=未解析到）。 */
    int      m_width;   /**< 显示宽（px）。 */
    int      m_height;  /**< 显示高（px）。 */
} XLabelImageRun;

/**
 * @brief      链接范围（内部使用的记录单元）。
 * @details    字段为 UTF-8 字节偏移，位于显示文本（m_displayText）上；
 *             m_start 包含、m_end 排他；m_href 为链接目标（拥有）。
 *             调用方不得手工修改 XLabel 结构体内的链接数组。
 */
typedef struct XLabelLinkRange
{
    int      m_start;   /**< 显示文本起始字节偏移（UTF-8，含）。 */
    int      m_end;     /**< 显示文本结束字节偏移（UTF-8，排他）。 */
    XString* m_href;    /**< 链接目标（拥有）。 */
} XLabelLinkRange;

/**
 * @brief      XLabel 标签控件对象；m_base 必须是第一个成员（嵌 XFrame）。
 * @details    字段含义：
 *             - m_text：原始文本（拥有）；setText/setNum 写入；
 *             - m_textFormat / m_effectiveTextFormat：用户格式与生效格式
 *               （AutoText 检测后的结果），默认 AutoText/PlainText；
 *             - m_alignment：内容对齐（默认 Left|VCenter，读写经掩码）；
 *             - m_isTextLabel：文本模式标志（setText/setNum 置真，
 *               setPixmap/setPicture/setMovie/clear 置假）；
 *             - m_wordWrap/m_scaledContents/m_openExternalLinks：
 *               属性开关，默认全部 false；
 *             - m_indent：文本缩进（默认 -1，自动计算）；m_margin：
 *               内容边距（默认 0）；
 *             - m_textInteractionFlags：交互标志（默认
 *               LinksAccessibleByMouse=4）；
 *             - m_pixmap：像素图（值类型，隐式共享）；m_picture：
 *               绘图记录（拥有，setPicture 深拷贝入）；m_movie：
 *               影片（借用）；m_buddy：助记符伙伴控件（借用，destroyed
 *               连接自动置空）；m_buddyShortcut：伙伴助记符的快捷键
 *               绑定（拥有；无伙伴/文本无 '&' 时为 NULL，对标 Qt
 *               QLabelPrivate 的 shortcutId 生命周期）；
 *             - m_hasShortcut：显示文本存在助记符标记（伙伴非空且原始
 *               文本含 '&'，对标 QLabelPrivate::hasShortcut）；
 *               m_mnemonicStart/m_mnemonicLen：助记字符在显示文本中的
 *               UTF-8 字节位置（-1/0 表示无；绘制路径据此加下划线）；
 *             - m_textControl：文本控制器（拥有，XTextControl 实例）。
 *               对标 Qt QLabel 内持 QWidgetTextControl：光标/选区
 *               （anchor/position 对，文档绝对 UTF-8 字节偏移）、键盘
 *               扩展选择、程序化选区、选中复制与悬停链接状态归控制器；
 *               显示文本与链接区间在重建时同步进控制器的文档与锚点
 *               注册表；
 *             - m_displayText：显示文本（拥有，富文本剥离标记后重生成）；
 *             - m_links：链接范围数组（拥有）；m_linkCount/m_linkCapacity；
 *             - m_pressedLink/m_textSelecting 为壳级事件编排状态：
 *               m_pressedLink 记录鼠标按下的链接索引（-1 表示无，用于
 *               「按下与释放命中同一链接」的激活匹配，选区查询不读它）；
 *               m_textSelecting 标记鼠标拖选进行中（决定 move 事件走
 *               选区扩展还是链接悬停路径）；
 *             - m_imageRuns/m_imageRunCount/m_imageRunCapacity：富文本
 *               图片运行表（拥有；`<img src>` 解析产物，含缩放后的图像
 *               与显示尺寸）；m_resourceProvider/m_resourceProviderUserData：
 *               富文本资源提供者及其数据（借用；对标 QLabelPrivate 的
 *               resourceProvider，见下方 API 说明）。
 *             调用方不得手工修改任何字段；属性读写一律走公开 API。
 */
typedef struct XLabel
{
    XFrame                          m_base;      /**< 基类成员；必须是第一个。 */
    XString*                        m_text;      /**< 原始文本（拥有）。 */
    XLabelTextInteractionFlags      m_textInteractionFlags; /**< 交互标志。 */
    XPixmap                         m_pixmap;    /**< 像素图（值类型）。 */
    XPicture*                       m_picture;   /**< 绘图记录（拥有）。 */
    XMovie*                         m_movie;     /**< 影片（借用）。 */
    XWidget*                        m_buddy;     /**< 伙伴控件（借用）。 */
    XShortcut*                      m_buddyShortcut; /**< 伙伴助记符快捷键（拥有；NULL=无）。 */
    XString*                        m_displayText;/**< 显示文本（拥有）。 */
    XLabelLinkRange*                m_links;     /**< 链接范围数组（拥有）。 */
    XTextControl*                   m_textControl; /**< 文本控制器（拥有；选区/键盘/链接交互承载）。 */
    XAlignments                     m_alignment; /**< 内容对齐。 */
    /* [内存治理 2026-10-11] 标志位字（对标 XObject uint32_t 位域风格）：
       5 个 bool + 2 个格式枚举并入一个 uint32_t 字——原 5×bool + 2×enum
       分散占 13B（含对齐洞），合并后 1 字；短整型值（indent/margin/link
       系）以 int16_t 紧随其后填满字尾填充。 */
    uint32_t m_textFormat : 2;          /**< 用户文本格式。 */
    uint32_t m_effectiveTextFormat : 2; /**< 生效文本格式。 */
    uint32_t m_isTextLabel : 1;         /**< 是否文本标签。 */
    uint32_t m_wordWrap : 1;            /**< 自动换行。 */
    uint32_t m_scaledContents : 1;      /**< 内容缩放。 */
    uint32_t m_openExternalLinks : 1;   /**< 外链打开标志。 */
    uint32_t m_textSelecting : 1;       /**< 鼠标拖选进行中（壳级编排状态）。 */
    uint32_t m_hasShortcut : 1;         /**< 显示文本存在助记符标记（伙伴非空且原文含 '&'）。 */
    uint32_t m_labelFlagsUnused : 22;   /**< 保留位（对标 m_unused）。 */
    int16_t m_indent;                   /**< 文本缩进（-1 自动；Qt 允许任意负值）。 */
    int16_t m_margin;                   /**< 内容边距（px；Qt 允许负值向外扩）。 */
    int16_t m_linkCount;                /**< 链接数量。 */
    int16_t m_linkCapacity;             /**< 链接数组容量。 */
    int16_t m_pressedLink;              /**< 按下链接索引（-1 无；壳级编排状态）。 */
    int16_t m_mnemonicStart;            /**< 助记字符在显示文本中的字节偏移（-1 无）。 */
    int16_t m_mnemonicLen;              /**< 助记字符 UTF-8 字节长度（0 无字符）。 */
    /* [尾部追加 2026-11-18 · resourceProvider 族落地] 以下字段一律追加在
       结构体末尾（位置初值/位域不动，杜绝插位串位）。 */
    XLabelImageRun*          m_imageRuns; /**< 富文本图片运行表（拥有）。 */
    int                      m_imageRunCount;    /**< 图片运行数量。 */
    int                      m_imageRunCapacity; /**< 图片运行表容量。 */
#if XTEXTDOCUMENT_ON
    /* [开关保护 2026-11-18] 提供者回调类型 XTDResourceProviderFunc 只在
       XTextDocument.h 的 `#if XTEXTDOCUMENT_ON` 内声明 ⇒ 本组字段必须同
       开关保护，否则 XTEXTDOCUMENT_ON=0 的裁剪构建会在本头报
       「unknown type name」（先例：XTextEdit.h:76 的 m_textDoc 同款）。 */
    XTDResourceProviderFunc  m_resourceProvider; /**< 资源提供者（借用；NULL=无）。 */
    void*                    m_resourceProviderUserData; /**< 提供者数据（借用）。 */
#endif /* XTEXTDOCUMENT_ON */
} XLabel;

/* ==================== 生命周期（对标 QLabel 构造/析构） ==================== */

/** @brief XLabel 类虚函数表初始化（重载 Event/Paint/Change/Mouse/Focus/
 *         ContextMenu/InputMethod/Copy/Move/Deinit）。 */
XVtable* XLabel_class_init(void);

/**
 * @brief      初始化 XLabel（对标 QLabel(QWidget*) 构造）。
 * @details    先初始化 XFrame 基类（parent/flags 语义同 XFrame_init），
 *             再挂 XLabel 虚表并设置默认值：空文本、AutoText、Left|VCenter、
 *             margin=0、indent=-1、wordWrap=false、scaledContents=false、
 *             openExternalLinks=false、LinksAccessibleByMouse，
 *             尺寸策略 Preferred/Preferred + ControlType=Label；随后
 *             创建内持 XTextControl 控制器（选择/链接交互宿主，见
 *             m_textControl 说明）并同步交互标志与信号转发。
 * @param      self   待初始化对象；不可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志（可传 0 表示 Widget 类型）。
 */
void XLabel_init(XLabel* self, XWidget* parent, XWidgetFlags flags);

/**
 * @brief      带初始文本初始化标签（对标 QLabel(const QString&, QWidget*,
 *             Qt::WindowFlags)，qlabel.h:60）。
 * @details    等价于 XLabel_init 后立即 XLabel_setText_2(text)：默认值、
 *             内容模式（文本标签）与 setText 的助记符/尺寸刷新语义完全
 *             一致。utf8 为 NULL 视为空串（与 setText_2 同口径）。
 * @param      self   待初始化对象；不可为 NULL。
 * @param      utf8   初始文本（UTF-8）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志。
 */
void XLabel_init_2(XLabel* self, const char* utf8, XWidget* parent,
                   XWidgetFlags flags);

/** @brief 使用默认内存类型创建标签控件（语义同 XWidget_create）。 */
#define XLabel_create(parent, flags) XLabel_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      使用指定内存类型创建标签控件。
 * @param      memory 对象内存类型。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志。
 * @return     新对象指针；失败返回 NULL。
 */
XLabel* XLabel_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);
/** @brief 使用默认内存类型创建带初始文本的标签（对标 QLabel(text,parent,flags)）。 */
#define XLabel_create_2(utf8, parent, flags) XLabel_create_2_ex(XCLASS_DEFAULT_MEMORY_TYPE, (utf8), (parent), (flags))
/**
 * @brief      使用指定内存类型创建带初始文本的标签。
 * @param      memory 对象内存类型。
 * @param      utf8   初始文本（UTF-8；NULL 视为空串）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志。
 * @return     新对象指针；失败返回 NULL。
 */
XLabel* XLabel_create_2_ex(XMemoryType memory, const char* utf8,
                           XWidget* parent, XWidgetFlags flags);

/** @brief 通过 XClass 虚表释放 XLabel 资源（栈/外部存储对象使用）。 */
/** @brief 删除堆上的 XLabel 对象。 */

/* ==================== 文本（对标 QLabel text/setText/setNum） ==================== */

/** @brief 查询标签文本（对标 QLabel::text；返回借用指针，生命周期同对象）。 */
const XString* XLabel_text(const XLabel* self);
/**
 * @brief      设置标签文本（对标 QLabel::setText）。
 * @details    与当前文本相同则为无操作；否则清空旧内容进入文本模式，
 *             按 textFormat 解释（AutoText 自动检测 HTML）生成显示文本
 *             与链接表，随后刷新提示/几何并重绘。已设置伙伴控件时按
 *             QLabel 的助记符口径重建：单个 '&' 从显示文本移除并记下
 *             其后字符作为助记键（"&&" 折叠为字面 '&'），同时释放并
 *             重建助记符快捷键绑定（对标 qlabel.cpp:265-268 的
 *             updateShortcut + updateLabel）。
 * @param      text 新文本；NULL 视为空（**含早退判定**：NULL 与空串是
 *             同一文本，二者与已有空文本比较都命中无操作，与 Qt 的
 *             QString()/QString("") 同义）。
 */
void XLabel_setText(XLabel* self, const XString* text);
/** @brief 设置标签文本（UTF-8 C 字符串便利版本，含 '\0' 结尾）。 */
void XLabel_setText_2(XLabel* self, const char* utf8);

/** @brief 查询文本格式（对标 QLabel::textFormat，默认 AutoText）。 */
XLabelTextFormat XLabel_textFormat(const XLabel* self);
/**
 * @brief      设置文本格式（对标 QLabel::setTextFormat）。
 * @details    仅当格式变化时生效；已有文本重新按新格式解释。
 */
void XLabel_setTextFormat(XLabel* self, XLabelTextFormat format);

/** @brief 设置标签内容为整数文本（对标 QLabel::setNum(int)，十进制表示）。 */
void XLabel_setNum(XLabel* self, int num);
/** @brief 设置标签内容为浮点文本（对标 QLabel::setNum(double)，%g 表示）。 */
void XLabel_setNum_2(XLabel* self, double num);

/**
 * @brief      清空标签全部内容（对标 QLabel::clear）。
 * @details    文本、像素图、绘图记录、影片与链接全部释放，退出文本模式，
 *             然后刷新提示/几何并重绘。
 */
void XLabel_clear(XLabel* self);

/* ===== 富文本资源提供者（对标 QLabel resourceProvider/setResourceProvider，
   qlabel.h:61-62） ===== */

#if XTEXTDOCUMENT_ON
/**
 * @brief      设置富文本资源提供者（对标 QLabel::setResourceProvider，
 *             qlabel.cpp:1363-1369）。
 * @details    语义照 Qt 6.8：
 *             ① 标签**自存**提供者与 userData（对标
 *                QLabelPrivate::resourceProvider）；
 *             ② **透传**给内持 XTextControl 的文档（对标
 *                `d->control->document()->setResourceProvider(provider)`），
 *                富文本 `<img src>` / Markdown `![alt](url)` 的资源解析
 *                经该文档的 XTextDocument_loadResource 链路完成
 *                （文档级 provider → 进程级默认 provider → 抓取回调 →
 *                本地文件）；
 *             ③ 已有富文本中的图片**立即重新解析**（新提供者可能给出
 *                不同图像），并刷新提示/几何与重绘。
 * @note       回调类型复用框架既有的 XTDResourceProviderFunc（函数指针
 *             + userData；Qt 侧是 std::function），**不另造类型**；回调
 *             与 userData 均为**借用**，标签不拥有、不释放。
 * @param      self     目标标签；NULL 无操作。
 * @param      provider 资源提供者；NULL 卸载（此后资源按文档缺省链解析）。
 * @param      userData 提供者数据（原样回传；可为 NULL）。
 */
void XLabel_setResourceProvider(XLabel* self,
                                XTDResourceProviderFunc provider,
                                void* userData);

/**
 * @brief      查询富文本资源提供者（对标 QLabel::resourceProvider，
 *             qlabel.cpp:1350-1354）。
 * @details    取值顺序**照 Qt 原文**：控件文档存在时返回**文档侧**的
 *             provider（`d->control->document()->resourceProvider()`——
 *             文档才是真正参与资源解析的一方），文档缺失才回退标签
 *             自存值（`d->resourceProvider`）。未设置时返回 NULL。
 * @param      self        目标标签；可为 NULL。
 * @param      outUserData 输出提供者数据（可为 NULL）。
 * @return     资源提供者回调；未设置或 self 为 NULL 返回 NULL。
 */
XTDResourceProviderFunc XLabel_resourceProvider(const XLabel* self,
                                                void** outUserData);
#endif /* XTEXTDOCUMENT_ON */

/* ==================== 图像/绘图记录/影片（对标 QLabel） ==================== */

/** @brief 返回像素图（对标 QLabel::pixmap；按值返回共享数据，可再传入绘制）。 */
XPixmap XLabel_pixmap(const XLabel* self);
/**
 * @brief      设置像素图（对标 QLabel::setPixmap）。
 * @details    像素图数据指针相同则为无操作；否则清空旧内容（含文本）后
 *             存储共享副本（隐式共享）；pixmap 为 NULL 时仅清空。
 */
void XLabel_setPixmap(XLabel* self, const XPixmap* pixmap);

/** @brief 返回绘图记录（对标 QLabel::picture；借用指针，无记录返回 NULL）。 */
XPicture* XLabel_picture(const XLabel* self);
/**
 * @brief      设置绘图记录（对标 QLabel::setPicture）。
 * @details    深拷贝记录并由标签持有；picture 为 NULL 时仅清空。
 *             与 Qt 按值复制语义等价，调用方保留自己的对象所有权。
 */
void XLabel_setPicture(XLabel* self, const XPicture* picture);

/** @brief 返回影片（对标 QLabel::movie；借用指针，无影片返回 NULL）。
 *  @note  影片模块经 XMOVIE_ON（XGuiConfig.h）裁剪后本 API 保留：仅回
 *         读 setMovie 登记的借用指针，帧绘制与尺寸贡献随模块一起关闭。 */
XMovie* XLabel_movie(const XLabel* self);
/**
 * @brief      设置影片（对标 QLabel::setMovie；借用，标签不持有）。
 * @details    清空旧内容（含文本）；movie 为 NULL 时仅清空。
 *             影片当前帧像素图经 XMovie_currentPixmap 获取并绘制。
 * @note       XMOVIE_ON=0（影片模块裁剪）时本 API 保留借用指针登记
 *             语义（回退模式，参照 XBackingStore 的不透明指针处理）：
 *             无 XMovie 实现可创建，影片分支不参与尺寸计算与绘制。
 */
void XLabel_setMovie(XLabel* self, XMovie* movie);

/* [resourceProvider 族未提供 2026-11-11 · 对齐缺口 51] 与上方文件头
 * typedef 段同一裁定：Qt 6.8 qlabel.h:61-62 有此 API（此前「Qt 无此
 * API」的删除理由不成立），但 ResourceProvider 是
 * std::function<QVariant(const QUrl&)>（qtextdocument.h:207）且只被
 * 富文本资源加载调用；本实现无该子系统，恢复即为存而不用的死接口
 * ⇒ 登记 deferred，不伪造。 */

/* ==================== 布局属性（对标 QLabel） ==================== */

/** @brief 查询内容对齐（对标 QLabel::alignment，默认 Left|VCenter）。 */
XAlignments XLabel_alignment(const XLabel* self);
/** @brief 设置内容对齐（对标 QLabel::setAlignment；仅保留水平/垂直两组掩码位）。 */
void XLabel_setAlignment(XLabel* self, XAlignments alignment);

/** @brief 查询自动换行（对标 QLabel::wordWrap，默认 false）。 */
bool XLabel_wordWrap(const XLabel* self);
/** @brief 设置自动换行（对标 QLabel::setWordWrap；同步更新 hasHeightForWidth）。 */
void XLabel_setWordWrap(XLabel* self, bool on);

/** @brief 查询文本缩进（对标 QLabel::indent，默认 -1）。 */
int XLabel_indent(const XLabel* self);
/**
 * @brief      设置文本缩进（对标 QLabel::setIndent）。
 * @details    任意负值都表示自动计算（Qt 同口径，indent() 原样回读）；
 *             值按 int16 存储（越界钳位到 int16 范围）。
 */
void XLabel_setIndent(XLabel* self, int indent);

/** @brief 查询内容边距（对标 QLabel::margin，默认 0）。 */
int XLabel_margin(const XLabel* self);
/**
 * @brief      设置内容边距（对标 QLabel::setMargin）。
 * @details    Qt 允许负边距（内容区向外扩、尺寸提示相应收缩）；本实现
 *             同样保留负值，仅按 int16 存储范围钳位。
 */
void XLabel_setMargin(XLabel* self, int margin);

/**
 * @brief      返回标签当前字体像素高度（XinYueC 便携扩展）。
 * @details    读取控件当前 XFont 的像素高度。Qt QLabel 没有同名公共
 *             函数，严格 Qt 代码可改用 XWidget_font 查询字体对象。
 * @param      self 标签对象；NULL 返回 0。
 * @return     当前字体像素高度；无有效字体时返回 0。
 */
int XLabel_textPixelSize(const XLabel* self);

/**
 * @brief      设置标签字体像素高度（XinYueC 便携扩展）。
 * @details    更新当前 XFont 的像素高度，并触发布局提示和重绘；用于
 *             无字体数据库的嵌入式点阵渲染。Qt QLabel 通常通过
 *             QWidget::setFont 设置字体。
 * @param      self 标签对象；NULL 时忽略。
 * @param      pixelHeight 目标像素高度；小于等于 0 时恢复默认字号。
 */
void XLabel_setTextPixelSize(XLabel* self, int pixelHeight);

/** @brief 查询内容缩放（对标 QLabel::hasScaledContents，默认 false）。 */
bool XLabel_hasScaledContents(const XLabel* self);
/**
 * @brief      设置内容缩放（对标 QLabel::setScaledContents）。
 * @details    置真后像素图/绘图记录/影片按内容区尺寸拉伸填满
 *             （IgnoreAspectRatio，与 Qt QPixmap::scaled 缺省口径一致）。
 */
void XLabel_setScaledContents(XLabel* self, bool on);

/* ==================== 尺寸（对标 QLabel sizeHint/minimumSizeHint/heightForWidth） ==================== */

/* ==================== 父类 API 宏转发（对齐库内 XDial 惯例） ==================== */

/* 按类型名调用的别名；实际是 XWidget 虚分派入口（《api命名风格》*_base
 * 契约：业务在 VXLabel_sizeHint / VXLabel_minimumSizeHint 虚表默认槽，
 * 对外唯一入口是分派 `XWidget_sizeHint_base` / 
 * `XWidget_minimumSizeHint_base`）。sizeHint：文本标签按
 * sizeForWidth(-1) 计算（对标 QLabel::sizeHint）；minimumSizeHint：
 * 非文本标签 == sizeHint；文本标签高为一行的尺寸、宽为宽度 0 时的
 * 最长不可断单元（sizeForWidth(0)）：拉丁文本 = 最长单词，CJK 文本 =
 * 单字/句读粘前字后的组合宽（对齐 Qt 6.8 探针：CJK 换行标签
 * minimumSizeHint 宽 = 单字宽）。
 * @note  Qt 的 QLabel **不省略**文本（paintEvent 的 drawItemText/
 *         QWidgetTextControl::drawContents 均不带 elide 标志，qlabel.cpp:962-1074），
 *         本实现同样宁可绘制被控件矩形裁切也不做省略号；需要省略请用
 *         XCommonStyle_elideText 自行处理。 */
#define XLabel_sizeHint_base(self) XWidget_sizeHint_base((const XWidget*)(self))
#define XLabel_minimumSizeHint_base(self) \
    XWidget_minimumSizeHint_base((const XWidget*)(self))
/**
 * @brief      按宽度计算高度（对标 QLabel::heightForWidth）。
 * @details    文本标签返回 sizeForWidth(w).height()；非文本标签回退
 *             基类 XWidget_heightForWidth。w 传 -1 时按 sizeHint 语义。
 */
int XLabel_heightForWidth(const XLabel* self, int width);

/* ==================== 伙伴与链接（对标 QLabel） ==================== */

/** @brief 返回伙伴控件（对标 QLabel::buddy；借用指针，无返回 NULL；
 *         伙伴控件销毁时自动置空——QPointer 语义等价）。 */
XWidget* XLabel_buddy(const XLabel* self);
/**
 * @brief      设置伙伴控件（对标 QLabel::setBuddy）。
 * @details    存储借用指针，并与伙伴控件建立 destroyed 连接（对标 Qt
 *             QPointer<QWidget> 持有 + QLabelPrivate::buddyDeleted 自摘，
 *             qlabel.cpp:1126-1137）：伙伴先于标签销毁时 buddy() 自动
 *             返回 NULL，不产生悬垂指针。
 *             文本标签设置伙伴后启用助记符：显示文本按 Qt 口径去掉单个
 *             '&'（"&&" 为字面 '&'），其后字符加下划线并作为助记键登记
 *             到 XShortcut 全局表（窗口级上下文）；按键激活时焦点转交
 *             伙伴（伙伴为 XAbstractButton 派生时改走 animateClick），
 *             对标 QLabel::event(QEvent::Shortcut)，qlabel.cpp:922-940。
 *             助记键不强制 Alt 修饰：XShortcut 键码表只承载单键（修饰位
 *             不在本层，见 XShortcut.h 的匹配语义说明），实际输入由焦点
 *             控件的 ShortcutOverride 询问兜底。
 *             非文本标签（像素图/绘图记录/影片）只保留伙伴关系读写。
 */
void XLabel_setBuddy(XLabel* self, XWidget* buddy);

/** @brief 查询外链打开标志（对标 QLabel::openExternalLinks，默认 false）。 */
bool XLabel_openExternalLinks(const XLabel* self);
/**
 * @brief      设置外链打开标志（对标 QLabel::setOpenExternalLinks）。
 * @details    标志同步下发内持 XTextControl（数值一一对应）：true 时链接
 *             激活交平台服务外开（XPlatformServices_openUrlOnce）并**不再发
 *             linkActivated**——Qt 忽略 openUrl 的返回值，外开失败也不发
 *             （qwidgettextcontrol.cpp:2956-2962）；无平台集成
 *             （XPLATFORMINTEGRATION_ON == 0，⇔ QT_NO_DESKTOPSERVICES）时
 *             整段外开被裁掉、恒发 linkActivated。false 时直接发 linkActivated。
 */
void XLabel_setOpenExternalLinks(XLabel* self, bool open);

/** @brief 查询文本交互标志（对标 QLabel::textInteractionFlags）。 */
XLabelTextInteractionFlags XLabel_textInteractionFlags(const XLabel* self);
/**
 * @brief      设置文本交互标志（对标 QLabel::setTextInteractionFlags）。
 * @details    置 LinksAccessibleByKeyboard 时焦点策略自动置 StrongFocus，
 *             并启用键盘链接导航（Tab/Shift+Tab 循环聚焦锚点、回车激
 *             活，增量能力）；置可选中（Mouse/Keyboard）时置 ClickFocus；
 *             否则 NoFocus。标志位同步下发内持 XTextControl（数值与
 *             控制器交互标志一一对应）；置 TextEditable 时键盘/输入法
 *             编辑由控制器承载，编辑结果回写**显示文本**（m_displayText，
 *             绘制随之刷新；见 XLabel.c 的 label_pullEditedText）。
 * @note       编辑只改显示层：`XLabel_text()` 仍返回 setText 设过的原串
 *             （与 Qt 同——QLabel::text 是 text 属性，编辑落在内部
 *             QTextControl 文档上、不回写属性）；链接表在编辑后清空
 *             （纯文本无锚点）。
 */
void XLabel_setTextInteractionFlags(XLabel* self,
                                    XLabelTextInteractionFlags flags);

/* ==================== 选择（对标 QLabel；程序化子集） ==================== */

/**
 * @brief      设置文本选择范围（对标 QLabel::setSelection）。
 * @details    参数为显示文本（剥离富文本标记后的可见文本）的 UTF-16
 *             代码单元偏移：start 为起点、length 为长度。语义照 Qt
 *             QLabel::setSelection（qlabel.cpp:700-710）的两次
 *             QTextCursor::setPosition：每次调用各自判越界
 *             （qtextcursor.cpp:1121-1144，合法位置 [0, 文本长度]）——
 *             start 越界 ⇒ 光标不动的无操作；start 合法而 start+length
 *             越界 ⇒ 光标停在 start、无选区；两次都越界 ⇒ 整体无操作
 *             （既有选区保留）。**负参数不是「清除选择」**：旧文档所说
 *             "start/length 任一为 -1 清除选择" 与 Qt 原文相反，已订正。
 *             选择状态由内持 XTextControl 光标（anchor/position 对）承载，
 *             本函数换算为文档绝对 UTF-8 字节偏移后写入控制器。选择仅影响
 *             绘制（Highlight / HighlightedText 着色）；鼠标拖选、双击选词
 *             与键盘选择均更新同一控制器光标状态，可继续通过
 *             selectedText() 读取。
 * @param      start  起点（UTF-16 码元，从 0 开始）。
 * @param      length 长度（UTF-16 码元；负值按 Qt 的 KeepAnchor
 *             越界规则处理，可形成反向选区）。
 */
void XLabel_setSelection(XLabel* self, int start, int length);
/** @brief 查询是否已有选择（对标 QLabel::hasSelectedText；读控制器光标）。 */
bool XLabel_hasSelectedText(const XLabel* self);
/**
 * @brief      返回选中文本（对标 QLabel::selectedText）。
 * @return     新建 XString*（UTF-16 码元 slice），所有权转移给调用方；
 *             无选择时返回空字符串（同样需要释放）。
 */
XString* XLabel_selectedText(const XLabel* self);
/** @brief 查询选择起点（UTF-16 码元；无选择返回 -1，对标 QLabel::selectionStart）。 */
int XLabel_selectionStart(const XLabel* self);

/* ==================== 信号（对标 QLabel::linkActivated/linkHovered） ==================== */

/**
 * @brief      链接激活信号（对标 QLabel::linkActivated）。
 * @details    链接上按下并释放时发射；参数为链接目标（借用指针，发射
 *             期间有效）。self 为 NULL 时返回信号函数地址（用于连接）。
 */
void* XLabel_linkActivated_signal(XLabel* self, const XString* link);
/**
 * @brief      链接悬停信号（对标 QLabel::linkHovered）。
 * @details    鼠标在链接上移入/移出或切换链接时发射，发射空字符串表示
 *             离开所有链接。self 为 NULL 时返回信号函数地址（用于连接）。
 */
void* XLabel_linkHovered_signal(XLabel* self, const XString* link);

/* ==================== 离屏绘制（扩展入口） ==================== */

/**
 * @brief      把标签内容绘制到给定绘制器（XFrame_drawFrame 的对应扩展）。
 * @details    先按 XFrame 当前样式画边框，再在客户区（减 margin/indent）
 *             内绘制文本/像素图/绘图记录/影片。供离屏渲染与回归测试
 *             直接调用；与重绘事件中的绘制路径完全一致，经 XPainter
 *             软件光栅输出，不依赖平台 API。
 * @param      self    标签对象；不可为 NULL。
 * @param      painter 绘制器；NULL 或未绑定设备时为无操作。
 */
void XLabel_drawContents(XLabel* self, XPainter* painter);

#endif /* XWIDGET_ON && XFRAME_ON && XLABEL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XLABEL_H */
