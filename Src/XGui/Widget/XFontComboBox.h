/**
 * @file       XFontComboBox.h
 * @brief      XFontComboBox 字体族选择下拉框（对标 Qt 6.8 QFontComboBox
 *             核心公共 API）。
 * @details    继承 XComboBox；构造时经 XPlatformFontDatabase 字体族
 *             列表填充条目；fontFilters（FontFilter 枚举位标志，数值
 *             对齐）按 FontFilter 位标志**重填字体族列表**（对标
 *             QFontComboBox::setFontFilters → updateModel）；
 *             writingSystem 为 Qt 全集枚举（数值逐值对齐
 *             QFontDatabase::WritingSystem），按书写系统**过滤字体族列表
 *             并重建条目**（对标
 *             QFontComboBox::setWritingSystem → updateModel →
 *             QFontDatabase::families(writingSystem)）：逐族标注两档
 *             构建都有真实数据源——Linux 桌面取 fontconfig 的 FC_LANG
 *             langset（与 Qt qfontconfigdatabase.cpp 同源同口径）；无
 *             fontconfig 的构建按框架字库的**真实字形覆盖**逐族探测
 *             （自有 face 判定 + 各书写系统代表码位字形存在性；覆盖面
 *             窄于 Qt 是登记的平台限制，口径差异见 setWritingSystem 的
 *             @details 与 openNotes）；
 *             currentFont 按 Qt 形状返回 XFont 值（[P1-35] Qt 名主入口），
 *             族名形态由次级入口 `XFontComboBox_currentFamily` 承担；
 *             displayFont 支持逐族登记（`setDisplayFont`/`displayFont`，
 *             [P1-36/37] Qt 名主入口；C 侧以 bool+出参表达 Qt 的 optional）；
 *             sizeHint 按 QFontComboBox::sizeHint（qfontcombobox.cpp:544-550）
 *             重载：高度取组合框口径，宽度固定为控件字体 'm' 宽的 14 倍
 *             ——不随最长族名变化；弹层宽按 qfontcombobox.cpp:526-537
 *             取 `min(控件宽×5/3, 屏宽)`（重载 XComboBox 的 PopupWidth
 *             虚槽；本机 Qt 6.8 探针 120 宽控件弹层 200）。
 *             信号 currentFontChanged(XFont*)。
 * @note       模块总开关 XFONTCOMBOBOX_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 */
#ifndef XFONTCOMBOBOX_H
#define XFONTCOMBOBOX_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XComboBox.h"

#if XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON

/** @brief 字体过滤器（对标 QFontComboBox::FontFilter，数值一致）。 */
typedef enum XFontComboBoxFilter
{
    XFontComboBoxFilter_AllFonts = 0x00,
    XFontComboBoxFilter_ScalableFonts = 0x01,
    XFontComboBoxFilter_NonScalableFonts = 0x02,
    XFontComboBoxFilter_MonospacedFonts = 0x04,
    XFontComboBoxFilter_ProportionalFonts = 0x08
} XFontComboBoxFilter;

/** @brief 书写系统（对标 QFontDatabase::WritingSystem **全集**，
 *         数值与 Qt 6.8 `qfontdatabase.h:22-63` 逐值一致）。
 * @note  Qt 原序：Any=0、Latin=1 … Vietnamese=29、Symbol=30、
 *        Ogham=31、Runic=32、Nko=33、WritingSystemsCount=34
 *        （`Other = Symbol` 是同值别名，qfontdatabase.h:56；本枚举以
 *        Symbol 一项承载，不另设别名——C 枚举别名会让 switch 出现
 *        重复 case）。`WritingSystemsCount(34)` 是计数哨兵，不是合法
 *        可设置值（setWritingSystem 按非法值忽略）。
 */
typedef enum XFontComboBoxWritingSystem
{
    XFontComboBoxWritingSystem_Any = 0,                 /**< 任意（Qt Any=0；不过滤，默认）。 */
    XFontComboBoxWritingSystem_Latin = 1,               /**< 拉丁文（Qt Latin=1）。 */
    XFontComboBoxWritingSystem_Greek = 2,               /**< 希腊文（Qt Greek=2）。 */
    XFontComboBoxWritingSystem_Cyrillic = 3,            /**< 西里尔文（Qt Cyrillic=3）。 */
    XFontComboBoxWritingSystem_Armenian = 4,            /**< 亚美尼亚文（Qt Armenian=4）。 */
    XFontComboBoxWritingSystem_Hebrew = 5,              /**< 希伯来文（Qt Hebrew=5）。 */
    XFontComboBoxWritingSystem_Arabic = 6,              /**< 阿拉伯文（Qt Arabic=6）。 */
    XFontComboBoxWritingSystem_Syriac = 7,              /**< 叙利亚文（Qt Syriac=7）。 */
    XFontComboBoxWritingSystem_Thaana = 8,              /**< 塔安那文（Qt Thaana=8）。 */
    XFontComboBoxWritingSystem_Devanagari = 9,          /**< 天城文（Qt Devanagari=9）。 */
    XFontComboBoxWritingSystem_Bengali = 10,            /**< 孟加拉文（Qt Bengali=10）。 */
    XFontComboBoxWritingSystem_Gurmukhi = 11,           /**< 古木基文（Qt Gurmukhi=11）。 */
    XFontComboBoxWritingSystem_Gujarati = 12,           /**< 古吉拉特文（Qt Gujarati=12）。 */
    XFontComboBoxWritingSystem_Oriya = 13,              /**< 奥里亚文（Qt Oriya=13）。 */
    XFontComboBoxWritingSystem_Tamil = 14,              /**< 泰米尔文（Qt Tamil=14）。 */
    XFontComboBoxWritingSystem_Telugu = 15,             /**< 泰卢固文（Qt Telugu=15）。 */
    XFontComboBoxWritingSystem_Kannada = 16,            /**< 卡纳达文（Qt Kannada=16）。 */
    XFontComboBoxWritingSystem_Malayalam = 17,          /**< 马拉雅拉姆文（Qt Malayalam=17）。 */
    XFontComboBoxWritingSystem_Sinhala = 18,            /**< 僧伽罗文（Qt Sinhala=18）。 */
    XFontComboBoxWritingSystem_Thai = 19,               /**< 泰文（Qt Thai=19）。 */
    XFontComboBoxWritingSystem_Lao = 20,                /**< 老挝文（Qt Lao=20）。 */
    XFontComboBoxWritingSystem_Tibetan = 21,            /**< 藏文（Qt Tibetan=21）。 */
    XFontComboBoxWritingSystem_Myanmar = 22,            /**< 缅甸文（Qt Myanmar=22）。 */
    XFontComboBoxWritingSystem_Georgian = 23,           /**< 格鲁吉亚文（Qt Georgian=23）。 */
    XFontComboBoxWritingSystem_Khmer = 24,              /**< 高棉文（Qt Khmer=24）。 */
    XFontComboBoxWritingSystem_SimplifiedChinese = 25,  /**< 简体中文（Qt SimplifiedChinese=25）。 */
    XFontComboBoxWritingSystem_TraditionalChinese = 26, /**< 繁体中文（Qt TraditionalChinese=26）。 */
    XFontComboBoxWritingSystem_Japanese = 27,           /**< 日文（Qt Japanese=27）。 */
    XFontComboBoxWritingSystem_Korean = 28,             /**< 韩文（Qt Korean=28）。 */
    XFontComboBoxWritingSystem_Vietnamese = 29,         /**< 越南文（Qt Vietnamese=29）。 */
    XFontComboBoxWritingSystem_Symbol = 30,             /**< 符号（Qt Symbol=30；`Other = Symbol` 同值）。 */
    XFontComboBoxWritingSystem_Ogham = 31,              /**< 欧甘文（Qt Ogham=31）。 */
    XFontComboBoxWritingSystem_Runic = 32,              /**< 如尼文（Qt Runic=32）。 */
    XFontComboBoxWritingSystem_Nko = 33,                /**< 西非书面文字（Qt Nko=33）。 */
    XFontComboBoxWritingSystem_WritingSystemsCount = 34 /**< 计数哨兵（Qt WritingSystemsCount=34；非可设置值）。 */
} XFontComboBoxWritingSystem;

XCLASS_DEFINE_BEGING(XFontComboBox)
XCLASS_DEFINE_EXTEND_END(XFontComboBox, XComboBox)

typedef struct XFontComboBox
{
    XComboBox m_base;     /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    void* m_fontSamples;  /**< 族名样例文本表（内部条目数组；按需扩容；NULL=未分配）。 */
    void* m_systemSamples;/**< 书写系统样例文本表（内部条目数组；按需扩容；NULL=未分配）。 */
    void* m_displayFonts; /**< 逐族显示字体表（内部条目数组；按需扩容；NULL=未分配；
                              对标 QFontComboBox::setDisplayFont(family, font)）。 */
    /* ---- ≥64B 值类型成员（XFont ≈72B，须 8 字节对齐；按手册第 5 步不擅改） ---- */
    XFont m_displayFont;  /**< 显示字体值（保持 XClassCopy/Move/Deinit 值语义；
                              公开写读入口已按 P2-52/53 收敛为逐族版
                              setDisplayFont/displayFont）。 */
    /* ---- 4 字节组 ---- */
    int m_filters;        /**< 字体过滤位标志（默认 AllFonts；setFontFilters
                              *   原样存取外部值——getter 往返契约，保持 int）。 */
    int m_fontSampleCount;/**< 族名样例表已用条数（0=空）。 */
    int m_fontSampleCap;  /**< 族名样例表已分配容量（0=未分配）。 */
    int m_systemSampleCount; /**< 书写系统样例表已用条数（0=空）。 */
    int m_systemSampleCap;   /**< 书写系统样例表已分配容量（0=未分配）。 */
    int m_displayFontCount;  /**< 逐族显示字体表已用条数（0=空）。 */
    int m_displayFontCap;    /**< 逐族显示字体表已分配容量（0=未分配）。 */
    /* ---- 1 字节组 ---- */
    uint8_t m_writingSystem; /**< 书写系统（XFontComboBoxWritingSystem，最大
                              *   Nko=33；setWritingSystem 已按
                              *   xfcb_isValidWritingSystem 校验，默认 Any）。
                              *   [B11] 两档构建该值都参与族列表过滤：重建时
                              *   逐族经 xfcb_familyAllowedWithTable 判定
                              *   （fontconfig 档查 FC_LANG 标注表；无
                              *   fontconfig 档查字形覆盖探测表）。 */
    /* ---- currentFont 记忆（对标 QFontComboBoxPrivate::currentFont，
     *   值语义：NULL=未记。转发槽去重比对**记忆值**与新文本（Qt
     *   qfontcombobox.cpp `_q_currentChanged` 同口径），不比实时
     *   currentText()——后者随当前项已更新，比对恒等会吞掉首次
     *   currentFontChanged（2026-11-03 空→首插语义对齐后暴露）。 */
    XString* m_currentFont; /**< 已发 currentFontChanged 的族名（拥有）。 */
} XFontComboBox;

/** @brief X字体Combo盒classinit（对标 Qt 同名接口）。
 * @return 返回对象指针；无效时返回 NULL。
 */
XVtable* XFontComboBox_class_init(void);
void XFontComboBox_init(XFontComboBox* self, XWidget* parent,
                        XWidgetFlags flags);
#define XFontComboBox_create(parent, flags) XFontComboBox_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XFontComboBox* XFontComboBox_create_ex(XMemoryType memory, XWidget* parent,
                                       XWidgetFlags flags);

/**
 * @brief      设置字体过滤器（对标 QFontComboBox::setFontFilters）。
 * @details    按位标志过滤字体族并**重填条目列表**（Qt
 *             QFontComboBoxPrivate::updateModel，qfontcombobox.cpp:286-355）：
 *             - AllFonts：不过滤；
 *             - MonospacedFonts / ProportionalFonts：按平台字体元数据判等宽
 *               （`XPlatformFontDatabase_isFixedPitch`：Linux fontconfig
 *               FC_SPACING >= FC_MONO / Windows GDI TMPF_FIXED_PITCH，对齐
 *               Qt 6.8 QFontDatabase::isFixedPitch）；元数据缺失时回落
 *               'i'/'W' 度量探测，未知族保守判为非等宽；
 *             - ScalableFonts / NonScalableFonts：按解析出的字库 face 种类
 *               （XFontFace_kind == Outline ⇒ 可缩放）；
 *             - **掩码语义**（Qt 原文 `(filters & mask) && (filters &
 *               mask) != mask`）：Scalable/NonScalable 构成一对互斥掩码，
 *               **恰好置一位**才按该位过滤，两位同置互相抵消（不过滤）；
 *               Monospaced/Proportional 同理。跨掩码对之间为「与」。
 *             书写系统条件（setWritingSystem）**先于**本过滤器生效（Qt
 *             侧它是 `QFontDatabase::families(system)` 的入参），两者为
 *             与关系；该条件两档构建都参与（fontconfig 档查 FC_LANG
 *             标注表，无 fontconfig 档查字形覆盖探测表，见
 *             setWritingSystem 的 @details）。重建时当前项按 Qt
 *             updateModel 口径收敛（保持/回落/空列表口径与信号序列同
 *             setWritingSystem 的 @details）。
 * @param self 目标控件；NULL 无操作。
 * @param filters FontFilter 位组合。
 * @return 无返回值。
 */
void XFontComboBox_setFontFilters(XFontComboBox* self, int filters);
/**
 * @brief      获取字体过滤器。
 */
int XFontComboBox_fontFilters(const XFontComboBox* self);
/** @brief 设置书写系统（对标 QFontComboBox::setWritingSystem）。
 * @details [B11] 写入后立即按书写系统过滤并重建族列表（对标
 *          QFontComboBox::setWritingSystem → QFontComboBoxPrivate::updateModel
 *          → QFontDatabase::families(system)，qfontcombobox.cpp:442-449 /
 *          :286-355）。**两档构建都重建**，逐族标注各取各的真实数据源：
 *
 *          **fontconfig 档（Linux 桌面，`__linux__` +
 *          `XINYUE_C_HAS_FONTCONFIG`，与平台字库库收集族列表同判据）**：
 *          逐族标注读 `FC_LANG` langset 判语言标签，语言表
 *          逐值对齐 Qt 6.8 `qfontconfigdatabase.cpp:264-300` 的
 *          `languageForWritingSystem`（Latin="en"/Cyrillic="ru"/Arabic=
 *          "ar"/SC="zh-cn"/…）；判定谓词同 Qt
 *          （`FcLangSetHasLang(...) != FcLangDifferentLang`）。`Symbol`
 *          取 Qt 的 `Other` 集合（qfontdatabase.h:56 `Other = Symbol`）
 *          ＝ langset 里无任何已知标签的族。
 *
 *          **无 fontconfig 档（Windows/嵌入式/裁剪构建）**：按框架字库
 *          的**真实字形覆盖**逐族判定（B11 返工落地，替换早前「仅存取值
 *          不过滤」的门控）——① 自有 face 判定：XFont_face 解析出的
 *          face 其自有族名（m_family）必须与查询族名一致，不一致即
 *          「解析器回落替身」（XFontFace.c:384），替身族视同无标注；
 *          ② 自有 face 逐受理系统探测代表码位字形（判定原语与渲染路径
 *          同一：FT 槽 FT_Get_Char_Index==0 ⇒ 不可绘制）。`Symbol`＝
 *          自有 face 在全部 33 个系统（0..33）上全不中（fc 档 Other 的
 *          子集级近似）。
 *          **覆盖面窄于 Qt 是登记的平台限制（勿当 bug）**：Qt 的 FT 后
 *          端从 OS/2 ulUnicodeRange 位集换算、fc 后端从 FC_LANG 换算，
 *          本框架两者皆无，代表码位每系统 1 个且 CJK 三系统近似区分
 *          （中/漢/あ）；等 Qt 口径需「族名 → 系统字体文件路径」的
 *          平台映射专项（Win32 GDI / Android Typeface），见
 *          DomainResult openNotes。fontconfig 档与降级档之间迁移配置
 *          的设置读写往返两档都有效。
 *
 *          **与 Qt 的口径差异（已知，勿当 bug）**：
 *          ① fontconfig 档不实现 Qt 的 `FC_CAPABILITY` OpenType 二次
 *             过滤（qfontconfigdatabase.cpp:296-341 + :447-453）——该过滤
 *             只在 fontconfig ≥ 2.11.7 对少数脚本生效，缺失时本实现**多**
 *             收录几条族（偏宽而非偏窄），清单见 openNotes。
 *
 *          **当前项与信号收敛**（同 Qt updateModel，qfontcombobox.cpp
 *          :339-355，本机 Qt 6.8 探针实测序列）：重建全程至多一组当前项
 *          信号——重建中间态（clear/populate）全部信号被挡（Qt
 *          `QSignalBlocker` 同款），挡外只做一次 `setCurrentIndex(offset)`
 *          （offset=当前族在新列表的行号，未命中回落 0）；当前族名未变时
 *          `currentFontChanged` 零发、`currentIndexChanged` 恰一次。
 *          过滤后列表为空则当前项归 -1、记忆族名清空并发一次空族名
 *          `currentFontChanged`（对标 :347-352 的 `currentFont = QFont()`
 *          分支；不掺入任何假条目），可编辑框残留文本一并收敛为空
 *          （QComboBox::clear 的 clearEditText 口径——否则 currentText
 *          走分叉态返回残留族名，访问器与空族名载荷自相矛盾）。
 *          `Any`（缺省）不过滤。
 *
 * @param self 目标控件；NULL 无操作。
 * @param writingSystem XFontComboBoxWritingSystem 成员；非法值忽略（保持原值）。
 * @return 无返回值。
 * @warning 重建会释放原条目（`XComboBox_itemText_2` 返回的借用指针随之
 *          失效），调用方不得跨本调用持有条目文本指针。
 */
/**
 * @brief      设置书写系统。
 */
void XFontComboBox_setWritingSystem(XFontComboBox* self, int writingSystem);
/**
 * @brief      获取书写系统。
 */
int XFontComboBox_writingSystem(const XFontComboBox* self);
/**
 * @brief      获取当前字体族（对标 currentFont().family()）。
 * @details    取自当前条目文本。setCurrentFont 的请求族名经解析命中后，
 *             当前条目即**解析后的真实族**（QFontInfo 口径），故本入口
 *             返回的是解析族而非请求原文——与 Qt `currentChanged` 把
 *             `currentFont.setFamilies({text})`（qfontcombobox.cpp:352-359）
 *             同源：请求值只用于解析，对外可见的 currentFont/currentFamily
 *             一律是收敛后的真实族名。
 */
const char* XFontComboBox_currentFamily(const XFontComboBox* self);
/** @brief 按族名选中条目（对标 setCurrentFont(QFont(family))）。
 * @details 按 Qt 6.8 `QFontComboBoxPrivate::updateModel`（qfontcombobox.cpp:
 *          286-349）的族名解析判据一次匹配：
 *          ① 请求族名先经平台字体库解析为**真实族**（对标 QFontInfo::family
 *             的「未知族→真实族」，qfont.cpp:3102-3106）：Linux 桌面走
 *             fontconfig FcFontMatch，Windows 走 GDI GetTextFaceW；未知族
 *             收敛到应用缺省族（探针里即列表中的 "思源黑体"，不是首项），
 *             解析失败回退请求族原文，不臆造族名。
 *             `XPlatformFontDatabase_resolveFamily` 是单一事实源。
 *          ② 逐条比对解析族（**解析成功档区分大小写**：Qt 的
 *             `family == fi.family()` / `startsWith` 缺省 CaseSensitive，
 *             qfontcombobox.cpp:321；大小写归一由 QFontInfo 解析负责，
 *             探针 setCurrentFont(QFont("dejavu serif")) 选中
 *             "DejaVu Serif"。平台解析失败的回退档沿用既有大小写不敏感
 *             形状——Qt 侧 QFontInfo 恒有解析结果，该档无对应物）
 *             及 foundry 子串 `startsWith(family + " [")`（:321-322，形态
 *             "族 [foundry]" 由 qfontdatabase.cpp:478-479 产出）——按 Qt
 *             updateModel 的 offset 逐条覆盖语义，末次命中为准。
 *          ③ 都未命中且**有候选行** ⇒ 选中首项 0（Qt `offset` 初值 0，
 *             :305/:322/:347，查找全失败不滞留原索引/-1）；列表为空时 Qt
 *             走 `result.isEmpty()` 分支（:341-345）——不设索引且记忆字体
 *             非缺省时收敛 currentFont=QFont() 并显式发一次
 *             currentFontChanged；本实现同形（记忆族名清空 + 发一次空族名
 *             载荷；currentIndex 停 -1、不臆造条目）。空模型上 Qt 的外层
 *             闸 `font != d->currentFont`（:508）恒过 ⇒ 每次非空族名调用
 *             都发一次、无去重（:511 的二次发射闸恒假）。
 *          命中后经 currentTextChanged → _q_currentChanged 发射
 *          currentFontChanged（同族重复 set 去重）。
 */
void XFontComboBox_setCurrentFamily(XFontComboBox* self, const char* family);

/**
 * @brief 查询当前字体（XFont 值返回；对标 QFontComboBox::currentFont，
 *        qfontcombobox.h:44）。
 * @details [P1-35] Qt 名主入口（原 `XFontComboBox_currentFont_2`；本族
 *          此前的 `XFontComboBox_currentFont` 宏别名按 P2-51 已删，Qt 名
 *          随之归还值版）。Qt 返回 QFont（可能带解析后的族名）；本函数
 *          以当前族名新建 XFont（缺省字号/粗细），返回值由调用方拥有，
 *          须 `XClassDeinit((XClass*)&font)` 释放内部字符串。
 *          族名形态（UTF-8 借用、零分配）由次级入口
 *          `XFontComboBox_currentFamily` 承担。
 * @param self 目标控件；NULL 返回默认构造字体。
 * @return XFont 值。
 */
XFont XFontComboBox_currentFont(const XFontComboBox* self);
/** @brief 按字体族名选中条目（对标 QFontComboBox::setCurrentFont；
 *         以 UTF-8 族名承载 QFont；转发 setCurrentFamily）。 */
void XFontComboBox_setCurrentFont(XFontComboBox* self, const char* family);

/* ==================== 显示字体与样例文本（状态承载） ==================== */

/**
 * @brief      登记指定族的显示字体（对标
 *             `QFontComboBox::setDisplayFont(const QString&, const QFont&)`，
 *             qfontcombobox.h:53）。
 * @details [P1-36] Qt 名主入口（原 `XFontComboBox_setDisplayFont_2` 让名
 *          后由本入口接管）。[P2-52] 原无族名单值版
 *          `XFontComboBox_setDisplayFont(self,font)` 已删（Qt 6.8 只有
 *          逐族版，且单值状态无任何消费者）。
 *          逐族登记（同一族重复登记为替换；NULL 字体=清除该族登记）。
 *          显示字体只影响该族在列表中的展示样式，不改当前项、不发信号。
 * @param self 目标控件；NULL 无操作。
 * @param family 字体族名（UTF-8；NULL/空串忽略）。
 * @param font 显示字体（借用，函数内深拷贝）；NULL 清除该族登记。
 * @return 无返回值。
 */
void XFontComboBox_setDisplayFont(XFontComboBox* self, const char* family,
                                   const XFont* font);
/**
 * @brief      查询指定族的显示字体（对标
 *             `std::optional<QFont> QFontComboBox::displayFont(const QString&)`
 *             const，qfontcombobox.h:54）。
 * @details [P1-37] Qt 名主入口（原 `XFontComboBox_displayFont_2` 让名后
 *          由本入口接管）；`bool + 出参` 是 C 的 optional 等价物，保留。
 *          [P2-53] 原无族名单值版 `XFontComboBox_displayFont(self)` 已删
 *          （Qt 6.8 只有逐族版；单值状态无消费者）。
 *          Qt 原文（`return d->displayFontForFontFamily.value(fontFamily, {})`，
 *          qfontcombobox.cpp:617-620）：`QHash<QString, QFont>::value` 的
 *          缺省值是**缺省构造 QFont**，隐式转成 **engaged** optional ⇒
 *          **未登记族也返回有值**（不是 std::nullopt）。Qt 6.8.3 本机
 *          offscreen 探针实测：未登记族 `has_value == 1`、返回字体
 *          family="Sans Serif"、pointSizeF=9（QFont() 的解析结果）。
 *          本实现以 `bool + 出参` 表达 optional：
 *          - 已登记 ⇒ 深拷贝登记字体写 *out（out 非 NULL 时），返回 true；
 *          - 未登记（含空族名 `""`——Qt 的同一查询键）⇒ 写**缺省构造
 *            XFont**（等价 QFont()）并返回 true（engaged optional 的
 *            C 等价物）；
 *          - self/family 为 **NULL 指针** ⇒ 返回 false（C 空指针无 QString
 *            对应物，属入参校验，登记为有界差异）。
 * @param self 目标控件；NULL 返回 false。
 * @param family 字体族名（UTF-8；NULL 返回 false）。
 * @param out 输出字体（深拷贝/缺省构造；调用方负责 XClassDeinit）；
 *            NULL 时仅查询是否已登记（不分配）。
 * @return 成功（含未登记返回缺省字体）返回 true；NULL 指针入参返回 false。
 */
bool XFontComboBox_displayFont(const XFontComboBox* self, const char* family,
                                XFont* out);
/**
 * @brief 查询字体族样例文本（新建 XString 返回；调用方持有并负责
 *        XClassDelete 释放）。
 *
 *        Qt 原文 `d->sampleTextForFontFamily.value(fontFamily)`
 *        （qfontcombobox.cpp:595-599）：未设置返回**空串**（QHash 缺省
 *        QString）。本实现同口径：已用 setSampleTextForFont 登记该族
 *        返回自定义文本；未登记返回空 XString（不是 NULL——对象仍由
 *        调用方释放）。零分配借用入口见
 *        `XFontComboBox_sampleTextForFont_2`（未设置返回 `""`，永不为
 *        NULL）。
 *
 * @param self 目标控件。
 * @param family 字体族名（UTF-8；NULL 视为非法返回 NULL）。
 * @return 新建样例文本 XString（未设置时为空串对象）；self 为空或参数
 *         非法返回 NULL。
 */
XString* XFontComboBox_sampleTextForFont(const XFontComboBox* self,
                                         const char* family);
/**
 * @brief 查询字体族样例文本（UTF-8 **借用**入口；零分配）。
 *
 *        与 `XFontComboBox_sampleTextForFont` 同数据源，返回内部 XString
 *        的 UTF-8 借用指针（随 setSampleTextForFont/析构失效，禁止释放）。
 *        未设置、非法参数（self/family 为 NULL）一律返回 `""` 而非
 *        NULL——Qt `sampleTextForFont` 返回空 QString 而非 null
 *        （qfontcombobox.cpp:595-599）；同时规避 `XString_toUtf8` 对空串
 *        返回 NULL 的既有语义（XToolBox_itemText 同款归一化先例）。
 * @param self 目标控件。
 * @param family 字体族名（UTF-8）。
 * @return 样例文本借用指针；未设置/非法参数为 `""`。
 */
const char* XFontComboBox_sampleTextForFont_2(const XFontComboBox* self,
                                              const char* family);
/**
 * @brief 查询书写系统样例文本（新建 XString 返回；调用方持有并负责
 *        XClassDelete 释放）。
 *
 *        Qt 原文 `d->sampleTextForWritingSystem.value(writingSystem)`
 *        （qfontcombobox.cpp:571-575）：未设置返回**空串**。本实现同
 *        口径：已用 setSampleTextForSystem 登记该系统返回自定义文本；
 *        未登记返回空 XString。零分配借用入口见
 *        `XFontComboBox_sampleTextForSystem_2`（未设置返回 `""`，永不
 *        为 NULL）。
 *
 * @param self 目标控件。
 * @param system 书写系统（XFontComboBoxWritingSystem 成员；非法值
 *               返回 NULL）。
 * @return 新建样例文本 XString（未设置时为空串对象）；self 为空或参数
 *         非法返回 NULL。
 *
 * @note Qt 的 getter 同样只回自定义登记（qfontcombobox.cpp:571-575，
 *       内建回退只发生在弹层委托 :260）；本库弹层组装
 *       `xfcb_popupRowText` 已落同款回退——内建逐系统样例表
 *       `xfcb_builtinSystemSamples` 逐值照抄
 *       `QFontDatabase::writingSystemSample`（qfontdatabase.cpp:2068-2143，
 *       Any/Symbol=AaBbzZ、Latin=AaÀáZz 等），链序：族级 → 系统级 →
 *       内建 → 纯族名（系统为 Any 时取 Any 的样例）。本入口未登记即
 *       空串（查询口径与 Qt getter 一致，不掺内建表）。
 */
XString* XFontComboBox_sampleTextForSystem(const XFontComboBox* self,
                                           int system);
/**
 * @brief 查询书写系统样例文本（UTF-8 **借用**入口；零分配）。
 *
 *        与 `XFontComboBox_sampleTextForSystem` 同数据源；未设置、非法
 *        系统值、self 为 NULL 一律返回 `""` 而非 NULL（Qt
 *        `sampleTextForSystem` 返回空 QString，qfontcombobox.cpp:571-575；
 *        `XString_toUtf8` 空串归一化同 XToolBox_itemText）。借用指针随
 *        setSampleTextForSystem/析构失效，禁止释放。
 * @param self 目标控件。
 * @param system 书写系统（XFontComboBoxWritingSystem 成员）。
 * @return 样例文本借用指针；未设置/非法参数为 `""`。
 */
const char* XFontComboBox_sampleTextForSystem_2(const XFontComboBox* self,
                                                int system);
/**
 * @brief 设置字体族样例文本（状态承载）。
 *
 * @param self 目标控件。
 * @param family 字体族名（UTF-8；NULL/空串忽略）。
 * @param sample 样例文本（UTF-8；内部深拷贝；NULL=移除该族自定义，
 *               回退默认行为）。
 * @return 无返回值。
 */
void XFontComboBox_setSampleTextForFont(XFontComboBox* self,
                                        const char* family,
                                        const char* sample);
/**
 * @brief 设置书写系统样例文本（状态承载）。
 *
 * @param self 目标控件。
 * @param system 书写系统（XFontComboBoxWritingSystem 成员；非法值忽略）。
 * @param sample 样例文本（UTF-8；内部深拷贝；NULL=移除该系统自定义）。
 * @return 无返回值。
 */
void XFontComboBox_setSampleTextForSystem(XFontComboBox* self, int system,
                                          const char* sample);

/** @brief currentFontChanged(const char*) 信号（对标 QFontComboBox::currentFontChanged；
 *         载荷：字体家族 UTF-8）。 */
void* XFontComboBox_currentFontChanged_signal(XFontComboBox* self,
                                              const char* family);

#endif /* XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON */
/* ==================== 信号 ==================== */

#endif /* XGUI_ON */

#endif /* XFONTCOMBOBOX_H */
