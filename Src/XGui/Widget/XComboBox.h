/**
 * @file       XComboBox.h
 * @brief      XComboBox 下拉组合框控件（对标 Qt 6.8 QComboBox）。
 * @details    文本项下拉选择框：
 *             - 项管理：addItem/insertItem/insertItems/removeItem/
 *               setItemText/insertSeparator/clear、count/currentIndex/
 *               currentText/itemText、maxCount（超限丢弃）/maxVisibleItems/
 *               duplicatesEnabled；addItem/insertItem 提供
 *               (icon,text,userData) 与 (text,userData) 重载（对标
 *               QComboBox 同名重载）；insertSeparator 插 Qt 口径分隔条
 *               （空文本 + 不可选标记，弹层绘横线，见 isItemSeparator）；
 *               findText/findData 提供 Qt::MatchFlags 版本（_3 重载）；
 *             - 枚举：InsertPolicy（NoInsert=0..InsertAlphabetically=6，
 *               数值对齐 Qt）、SizeAdjustPolicy（AdjustToContents=0/
 *               AdjustToContentsOnFirstShow=1/AdjustToMinimumContents
 *               LengthWithIcon=2，数值对齐 Qt）——缺省
 *               AdjustToContentsOnFirstShow（Qt 同，qcombobox_p.h:396）：
 *               尺寸提示带缓存（P0-04 对标 Qt d->sizeHint），**首次显示
 *               后冻结**，内容变化不再自动变宽；sizeHint 与
 *               minimumSizeHint 按 Qt recomputeSizeHint 的**各自口径**
 *               分立（qcombobox.cpp:357——项宽只在 sizeHint 本体或
 *               mcl==0 时统计 ⇒ mcl>0 时 minimumSizeHint 不量项文本；
 *               与 README XComboBox 章 §B10 条目同口径）；运行期
 *               clear+重填条目的组合框应显式
 *               setSizeAdjustPolicy(AdjustToContents)（见
 *               setSizeAdjustPolicy 注记）；
 *             - 补全器：setCompleter 转发内嵌行编辑（对标 QComboBox::
 *               setCompleter，非可编辑直接忽略；补全器 activated 联动
 *               置当前项并发 activated 对）；completerMode 降级承载
 *               「无 completer 时的内建前缀过滤」（见 setCompleter/
 *               setCompleterMode 注记）；
 *             - 弹出：showPopup/hidePopup（对标 Qt public virtual；内部经
 *               独立顶层 XListView 弹层承载，行激活发射 activated 并收起）；
 *             - 可编辑：setEditable + 内嵌 XLineEdit（editText 路径），
 *               placeholder/frame 转发；validator 为**三入口**（§B10 双入口
 *               + §validator 扩展）：`setValidator(void*)` 是不透明承载
 *               （仅保存回读、零解引用、不过滤，兼容红线逐字保留），
 *               真接线走两个类型化入口——§B10 `setRegularExpressionValidator`
 *               （框架现成 XRegularExpressionValidator）与 §validator
 *               `setValidator_2`（收 XValidator 抽象基类，validate/fixup
 *               双虚槽）——编辑提交链按 validate/hasAcceptableInput 门禁
 *               决定是否提交（见各 setter 注记）；三入口互斥、共用
 *               validator() 单一读取面；
 *             - 补全（可编辑）：setCompleterMode/isCompleterMode——
 *               输入前缀自动过滤下拉弹层并高亮命中项（对标 QCompleter
 *               PopupCompletion 子集，复用下拉弹层承载，前缀匹配不
 *               区分大小写）；Enter 采纳高亮补全、Esc 收起弹层不改
 *               文本、Up/Down/PageUp/PageDown 在命中行间移动高亮；
 *             - 插入策略：insertPolicy/setInsertPolicy（枚举已对齐
 *               Qt 顺序）在可编辑文本编辑结束（Enter/失焦）时结算
 *               （对标 QComboBoxPrivate::returnPressed/editingFinished）：
 *               NoInsert 不插入；duplicates 关闭且文本已存在仅置当前
 *               项；InsertAtTop/InsertAtBottom/InsertAfterCurrent/
 *               InsertBeforeCurrent/InsertAlphabetically 按位插入新
 *               条目（AtCurrent/AfterCurrent/BeforeCurrent 无当前项
 *               时不动作，对标 Qt），InsertAtCurrent 以编辑文本替换
 *               当前项文本，InsertAlphabetically 大小写不敏感按
 *               UTF-8 字节序（等价码点序，中文参与排序）；用户
 *               激活路径（Enter）结算后发射 activated/textActivated；
 *             - 信号：activated(int)/textActivated(const char*)/
 *               highlighted(int)/currentIndexChanged(int)/
 *               currentTextChanged(const char*)/editTextChanged(
 *               const char*)。
 * @note       模块总开关 XCOMBOBOX_ON 定义于 XGuiConfig.h；=0 时裁剪
 *             全部公共 API。依赖 XWIDGET_ON、XLINEEDIT_ON。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XCOMBOBOX_H
#define XCOMBOBOX_H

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
#include "XLineEdit.h"
#include "XValidator.h"   /* §validator：XValidator 抽象基类（类型化校验入口）。 */
/** @brief XCompleter 前向声明（补全类见 Task 2.19）。 */
typedef struct XCompleter XCompleter;

#if XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON

/* ==================== 枚举（数值对齐 Qt） ==================== */

/** @brief 插入策略（对标 QComboBox::InsertPolicy）。 */
typedef enum XComboBoxInsertPolicy
{
    XComboBoxInsertPolicy_NoInsert = 0,              /**< 不插入。 */
    XComboBoxInsertPolicy_InsertAtTop = 1,           /**< 顶部插入。 */
    XComboBoxInsertPolicy_InsertAtCurrent = 2,       /**< 当前项处插入。 */
    XComboBoxInsertPolicy_InsertAtBottom = 3,        /**< 底部插入（默认）。 */
    XComboBoxInsertPolicy_InsertAfterCurrent = 4,    /**< 当前项之后。 */
    XComboBoxInsertPolicy_InsertBeforeCurrent = 5,   /**< 当前项之前。 */
    XComboBoxInsertPolicy_InsertAlphabetically = 6   /**< 按字母序插入。 */
} XComboBoxInsertPolicy;

/** @brief 尺寸自适应策略（对标 QComboBox::SizeAdjustPolicy）。 */
typedef enum XComboBoxSizeAdjustPolicy
{
    XComboBoxSizeAdjustPolicy_AdjustToContents = 0,  /**< 随内容调整。 */
    XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow = 1, /**< 首次显示时调整。 */
    XComboBoxSizeAdjustPolicy_AdjustToMinimumContentsLengthWithIcon = 2 /**< 按最小内容长度。 */
} XComboBoxSizeAdjustPolicy;

/**
 * @brief 查找匹配标志（对标 Qt 6.8 Qt::MatchFlag，数值逐位一致）。
 * @details 取值来源 /usr/include/x86_64-linux-gnu/qt6/QtCore/qnamespace.h
 *          :1530-1542（Qt 6.8.0 实测）。`XComboBox_findText_3` /
 *          `XComboBox_findData_3` 消费本组标志。
 *          **Qt 6.8 行为**（本机 Qt 6.8.0 + offscreen 探针；正则/通配维度
 *          另对齐 QAbstractItemModel::match 原文 qabstractitemmodel.cpp:
 *          2513-2600）：
 *          - `MatchExactly` 走 QVariant/QString 相等比较，**恒大小写敏感**
 *            （`Qt::MatchExactly` 不带 `MatchCaseSensitive` 时 "RED"
 *            仍不命中 "red"，探针 findData= -1）；
 *          - `MatchContains`/`MatchStartsWith`/`MatchEndsWith` 缺省
 *            大小写不敏感，带 `MatchCaseSensitive` 后敏感；
 *          - `MatchRegularExpression`：模式不自动锚定，等价 Qt 的
 *            `QString::contains(QRegularExpression)`（子串搜索）；缺省
 *            不敏感、带 `MatchCaseSensitive` 敏感；
 *          - `MatchWildcard`：等价 Qt 6.8 的
 *            `wildcardToRegularExpression(value, NonPathWildcardConversion)`
 *            （自带首尾锚点 ⇒ **整串匹配**），缺省不敏感、带
 *            `MatchCaseSensitive` 敏感。
 *          两个分支复用框架 `XRegularExpression`；模式无效（编译失败）
 *          时 fail-closed：findText/findData 返回 -1，不崩、不静默降级
 *          为字符串比较。
 */
typedef enum XComboBoxMatchFlag
{
    XComboBoxMatchExactly = 0,            /**< 完全相等（对标 MatchExactly）。 */
    XComboBoxMatchContains = 1,           /**< 包含（对标 MatchContains）。 */
    XComboBoxMatchStartsWith = 2,         /**< 前缀（对标 MatchStartsWith）。 */
    XComboBoxMatchEndsWith = 3,           /**< 后缀（对标 MatchEndsWith）。 */
    XComboBoxMatchRegularExpression = 4,  /**< 正则（XRegularExpression 引擎；对标 MatchRegularExpression）。 */
    XComboBoxMatchWildcard = 5,           /**< 通配（NonPath 整串匹配；对标 MatchWildcard）。 */
    XComboBoxMatchFixedString = 8,        /**< 固定字符串（对标 MatchFixedString）。 */
    XComboBoxMatchTypeMask = 0x0F,        /**< 匹配类型掩码（对标 MatchTypeMask）。 */
    XComboBoxMatchCaseSensitive = 16,     /**< 大小写敏感（对标 MatchCaseSensitive）。 */
    XComboBoxMatchWrap = 32,              /**< 环绕（对标 MatchWrap；findText/findData 不消费）。 */
    XComboBoxMatchRecursive = 64          /**< 递归（对标 MatchRecursive；平铺模型不消费）。 */
} XComboBoxMatchFlag;

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XComboBox)
/** @brief 弹出层宽度虚槽（对标 QFontComboBox 在 resizeEvent 里把容器宽
 *         设为 `min(width*5/3, 屏宽)` 的定制点，qfontcombobox.cpp:526-537）。
 *         Qt 无同名公共 API，C 侧以本类自有虚槽承载：XFontComboBox 在
 *         class_init 重载该槽即可改变弹层宽，其余组合框保持「宽同控件」。 */
XCLASS_DEFINE_ENUM(XComboBox, PopupWidth) = XCLASS_VTABLE_GET_SIZE(XWidget),
XCLASS_DEFINE_END(XComboBox)

/**
 * @brief      XComboBox 组合框对象；m_base 必须是第一个成员。
 * @details    字段含义（对标 QComboBox 同名属性）：
 *             - m_items/m_itemCount：文本项数组（堆分配，上限
 *               XCOMBOBOX_MAX_ITEMS）；
 *             - m_currentIndex：当前项（-1 = 无）；
 *             - m_maxCount/m_maxVisibleItems：容量与弹出可见项数；
 *             - m_duplicatesEnabled：允许重复项；
 *             - m_editable/m_lineEdit：可编辑模式与内嵌编辑框；
 *             - m_insertPolicy/m_sizeAdjustPolicy：策略字段；
 *             - m_minimumContentsLength：最小内容字符数；
 *             - m_frame：边框开关；m_placeholderText：占位文本；
 *             - m_popupVisible：弹出状态（内部）。
 *             调用者不得手工修改字段；一律走公开 API。
 */
/** @brief XListView 前向声明（弹出列表视图）。 */
typedef struct XListView XListView;
/** @brief XAbstractItemModel 前向声明（弹出列表数据模型）。 */
typedef struct XAbstractItemModel XAbstractItemModel;

typedef struct XComboBox
{
    XWidget m_base;                    /**< 基类成员；必须是第一个。 */
    XString** m_items;                 /**< 项文本数组（每项 XString* 拥有）。 */
    XString** m_itemData;              /**< 项数据数组（平行；对象拥有）。 */
    XString** m_itemIcons;             /**< 项图标路径数组（平行；对象拥有）。 */
    XImage**  m_itemImages;            /**< 项图标解码缓存（平行；对象拥有；
                                            P3-56：按 iconSize 预缩放后的
                                            XImage，闭态/弹层装饰绘制消费；
                                            懒解码，路径/尺寸变化即失效。 */
    bool*    m_itemSeparators;         /**< 项分隔条标记数组（平行；对象拥有；
                                            对标 Qt 的
                                            `itemData(i, Qt::AccessibleDescriptionRole)
                                            == "separator"` 判据）。 */
    XLineEdit* m_lineEdit;             /**< 可编辑模式的内嵌编辑框（拥有）。 */
    XListView* m_popupView;            /**< 弹出列表视图（对象拥有；懒创建；对标 view）。 */
    XAbstractItemModel* m_model;       /**< 条目数据模型（内部懒创建的归本控件；外部
                                            setModel 安装的为借用）。 */
    XString* m_placeholderText;        /**< 字符串字段（对象拥有）。 */
    void*   m_validator;               /**< 校验器借用指针（借用，不拥有）；
                                            两入口共用同一读取面（validator()
                                            回读它）。setValidator(void*) 只保存、
                                            不解引用；setRegularExpressionValidator
                                            同时写 m_regexValidator 并接线。见
                                            §B10「为什么是两个入口」。 */
    XTimerId m_grabTimer;              /**< 弹出后延迟执行平台鼠标抓取的定时器；无效时为
                                            XTIMER_INVALID_ID，仅供内部使用。 */
    int     m_itemCount;               /**< 当前项数。 */
    int     m_itemCapacity;            /**< 数组容量。 */
    int     m_currentIndex;            /**< 当前项索引（-1 无）。 */
    int     m_maxCount;                /**< 最大项数（默认 2147483647 截为可用上限）。 */
    int     m_maxVisibleItems;         /**< 弹出最大可见项数（默认 10）。 */
    int     m_minimumContentsLength;   /**< 最小内容字符数。 */
    int     m_modelColumn;             /**< 模型显示列（对标 modelColumn；setter 原样保存）。 */
    int     m_rootRow;                 /**< 根索引行（Qt QModelIndex 的平铺简化承载）。 */
    int     m_rootCol;                 /**< 根索引列。 */
    int     m_savedHeight;             /**< 弹出前高度（展开/收起恢复）。 */
    int16_t m_completionRow;           /**< 补全弹层当前高亮行（内部；-1 无）。 */
    int16_t m_iconSize;                /**< 图标尺寸（方边像素；默认 16）。 */
    uint8_t m_insertPolicy;            /**< 插入策略（XComboBoxInsertPolicy 0..6）。 */
    uint8_t m_sizeAdjustPolicy;        /**< 尺寸自适应策略（XComboBoxSizeAdjustPolicy 0..2）。 */
    uint8_t m_duplicatesEnabled : 1;   /**< 允许重复项。 */
    uint8_t m_editable : 1;            /**< 可编辑模式。 */
    uint8_t m_completerMode : 1;       /**< 可编辑时启用前缀补全过滤（对标内建
                                            completer 的 PopupCompletion 子集）。 */
    uint8_t m_completionActive : 1;    /**< 弹层当前处于补全过滤态（内部）。 */
    uint8_t m_frame : 1;               /**< 边框开关（默认 true）。 */
    uint8_t m_popupVisible : 1;        /**< 弹出可见（内部）。 */
    uint8_t m_modelOwned : 1;          /**< m_model 归本控件拥有（内部懒创建＝真；
                                            外部 setModel 安装＝假，对标 Qt
                                            「仅删除 parent 为本控件的旧模型」）。 */
    uint8_t m_shownOnce : 1;           /**< 已首次显示（内部；对标 Qt d->shownOnce，
                                            qcombobox.cpp:3090-3099——
                                            AdjustToContentsOnFirstShow 档首显
                                            失效一次尺寸缓存后置位）。 */
    bool    m_sizeHintValid;           /**< 尺寸提示缓存有效（内部；对标 Qt
                                            d->sizeHint != QSize() 的缓存位，
                                            qcombobox.cpp:2508-2521；附
                                            m_hintFontProbe 字体指纹——X 的
                                            setFont 不发 ChangeEvent
                                            （XWidget.c XWidget_setFont 直改值
                                            + updateGeometry），Qt 靠 FontChange
                                            失效（qcombobox.cpp:3043），此处以
                                            探针宽度漂移补失效）。 */
    int     m_hintFontProbe;           /**< 缓存字体指纹（内部；缓存填充时的
                                            探针文本宽，见 m_sizeHintValid）。 */
    struct XRegularExpressionValidator* m_regexValidator; /**< 已接线的正则校验器
                                            （§B10 尾部追加；**借用**，不拥有）。
                                            由 setRegularExpressionValidator（类型化
                                            入口）落位；setValidator(void*) 每次调用
                                            都把它**置空**（不透明入口无法判断新载荷
                                            类型，留着旧接线会让两读取面分叉）；
                                            非 NULL 时其 validate 经适配钩子下发
                                            内嵌行编辑。见 XComboBox.c 的
                                            「为什么是两个入口」。 */
    XValidator* m_validatorObject;      /**< §validator 尾部追加（结构体新增
                                            字段一律尾部追加 + init 显式清零）：
                                            类型化校验器借用指针（NULL=无）。
                                            setValidator_2 落位，经内嵌行编辑的
                                            XLineEdit_setValidator_2 统一消费；
                                            同时也作为「只摘自己装的钩子」的
                                            身份判定基准（与 §B10 的
                                            xcombo_validatorFunc 身份判定同款，
                                            不解引用外部载荷）。借用，不拥有；
                                            三入口（不透明/正则/类型化）互斥
                                            ——任一入口落位都清另两接线，保证
                                            validator() 单一读取面与行编辑单一
                                            事实源不分叉。关闭可编辑/拷贝/移动/
                                            deinit 均清零（§B10 口径）。 */
    XValidator* m_validatorTypedInstalled; /**< §validator 尾部追加：本壳最近
                                            一次经 XLineEdit_setValidator_2
                                            装到内嵌行编辑的 XValidator* 身份
                                            快照（借用指针，不拥有、不解引用）。
                                            用于「只摘自己装的钩子」的身份判定
                                            （与 §B10 的 cur==xcombo_validatorFunc
                                            函数指针身份判定同款）：外部行编辑
                                            自设的类型化校验器与之不同 ⇒ 不碰，
                                            避免 setLineEdit 静默清掉外部配置。
                                            init 显式清零。 */
    uint32_t m_hoverSubControl;        /**< §B3 尾部追加（init 显式清零）：当前
                                            悬停子控件（XStyleSC_ComboBox* 位；
                                            0=无）。由悬停事件族
                                            （HoverEnter/Leave/Move，Qt
                                            QComboBox::event 同口径）经
                                            XComboBox_updateHoverControl 命中
                                            测试写入（ENTER/MOUSE_MOVE 为兜底
                                            路径）；绘制时原样落进
                                            XStyleOption::m_hoverSubControl
                                            （对标 QComboBox::initStyleOption 的
                                            `option->activeSubControls =
                                            d->hoverControl`，qcombobox.cpp:
                                            1248 + newHoverControl :306-316）。 */
    int m_completerActivatedRow;       /**< 尾部追加（init 显式清零）：补全器
                                             activatedIndex(QModelIndex) 到达时
                                             暂存的完成列表行；紧随的 activated
                                             (QString) 消费它并按源行映射当前项
                                             （对标 Qt QComboBoxPrivate::
                                             completerActivated 的
                                             proxy->mapToSource，qcombobox.cpp:
                                             207-229）。-1=本次无索引载荷，走
                                             文本回查回落。借用瞬态，不拥有。 */
    XString* m_lastCurrentText;        /**< 尾部追加（init 显式清零/拥有）：
                                             currentTextChanged 最近一次发射的
                                             文本（对标 Qt
                                             QComboBoxPrivate::currentText，
                                             updateCurrentText 等值早退，
                                             qcombobox.cpp:2920-2927）；
                                             可编辑态由行编辑 textChanged 直通，
                                             此字段仍随之更新以维持单一口径。 */
} XComboBox;

/* ==================== 生命周期 ==================== */

XVtable* XComboBox_class_init(void);
/** @brief XCombo盒init（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 无返回值。
 */
void XComboBox_init(XComboBox* self, XWidget* parent, XWidgetFlags flags);
#define XComboBox_create(parent, flags) XComboBox_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/** @brief XCombo盒createex（对标 Qt 同名接口）。
 * @param memory XMemoryType 参数。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 返回对象指针；无效时返回 NULL。
 */
XComboBox* XComboBox_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/* ==================== 悬停子控件（§B3；控件本地坐标） ==================== */

/**
 * @brief 按控件本地坐标刷新悬停子控件（enter/leave/move 的内部入口）。
 * @details 对标 QComboBoxPrivate::newHoverControl / updateHoverControl
 *          （qcombobox.cpp:288-316）：命中结果写 m_hoverSubControl，
 *          变化时标脏自矩形（Qt 的 `if (lastHoverControl !=
 *          newHoverControl(pos) && doesHover) { q->update(lastHoverRect);
 *          q->update(hoverRect); }`）。
 *          命中口径（与 xcs_drawComboBox 的实绘几何同源）：
 *          - 右端 16px 整列 ⇒ XStyleSC_ComboBoxArrow；
 *          - 其余区域（非可编辑）⇒ XStyleSC_ComboBoxEditField；可编辑
 *            组合框的编辑区由内嵌行编辑承载，Qt 的可编辑分支不画编辑区
 *            悬停 ⇒ 记 0；
 *          - 坐标越界 ⇒ 0。
 * @param self 组合框对象；NULL 时零操作。
 * @param x 控件本地 X。
 * @param y 控件本地 Y。
 * @return 无返回值。
 */
void XComboBox_updateHoverControl(XComboBox* self, int x, int y);
/**
 * @brief 当前悬停子控件（XStyleSC_ComboBox* 位；0=无）。
 * @details 由悬停事件族驱动（XComboBox_updateHoverControl 在
 *          HoverEnter/HoverLeave/HoverMove 上刷新；Qt QComboBox::event
 *          同口径，qcombobox.cpp:3121-3126）。**不再**借用内嵌行编辑的
 *          UnderMouse 作权宜闸：框架在指针移动派发路径上按 WA_Hover
 *          父链扇出 HoverMove（XWidget.c xwidget_dispatchHoverMove，
 *          对标 qapplication.cpp:2788-2806 的 ancestor 上溯），指针进入
 *          内嵌行编辑后组合框照样拿到悬停更新，故本查询恒返回真实
 *          命中位。
 * @param self 组合框对象；NULL 返回 0。
 * @return 悬停子控件位组合。
 */
uint32_t XComboBox_hoverControl(const XComboBox* self);

/* ==================== 项管理（对标 QComboBox public API） ==================== */

int XComboBox_count(const XComboBox* self);
/** @brief XCombo盒max数量（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XComboBox_maxCount(const XComboBox* self);
/** @brief XCombo盒setMax数量（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param max 最大值。
 * @return 无返回值。
 */
void XComboBox_setMaxCount(XComboBox* self, int max);
/** @brief XCombo盒max可见Items（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XComboBox_maxVisibleItems(const XComboBox* self);
/** @brief XCombo盒setMax可见Items（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param maxItems 最大项数。
 * @return 无返回值。
 */
void XComboBox_setMaxVisibleItems(XComboBox* self, int maxItems);
/** @brief XCombo盒duplicates启用（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XComboBox_duplicatesEnabled(const XComboBox* self);
/** @brief XCombo盒setDuplicates启用（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param enable bool 开关：true 启用。
 * @return 无返回值。
 */
void XComboBox_setDuplicatesEnabled(XComboBox* self, bool enable);
/** @brief XCombo盒set边框（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param on bool：true 开启。
 * @return 无返回值。
 */
void XComboBox_setFrame(XComboBox* self, bool on);
/** @brief XCombo盒has边框（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XComboBox_hasFrame(const XComboBox* self);
/** @brief XCombo盒insert策略（对标 Qt 同名接口）。
 * @details 只读非可编辑组合框无效果；可编辑组合框在编辑结束
 *          （Enter/失焦）时按本策略结算（各值语义见枚举与类型
 *          @details 说明）。
 *          `InsertAtCurrent` 的写回与 setItemText 同一条通道
 *          （Qt `QComboBoxPrivate::returnPressed`，qcombobox.cpp:1325-1391；
 *          InsertAtCurrent 分支 :1364-1365 直接
 *          `q->setItemText(q->currentIndex(), text)`，后者
 *          qcombobox.cpp:2434-2441）⇒ 设了根模型索引时落在
 *          `index(currentIndex, modelColumn, root)` 的子行；根下无该格则
 *          fail-closed 不写（见 setRootModelIndex 的有界差异 ⑤）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XComboBox_insertPolicy(const XComboBox* self);
/** @brief XCombo盒set插入策略（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param policy 策略枚举。
 * @return 无返回值。
 */
void XComboBox_setInsertPolicy(XComboBox* self, int policy);
/** @brief XCombo盒sizeAdjust策略（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XComboBox_sizeAdjustPolicy(const XComboBox* self);
/** @brief XCombo盒set尺寸Adjust策略（对标 Qt 同名接口）。
 * @details 缺省 AdjustToContentsOnFirstShow（Qt 同）：尺寸提示首次显示后
 *          冻结，此后 addItem/insertItem/removeItem/setItemText 等**内容
 *          变化不再自动变宽**（Qt qcombobox.cpp:1084-1161 仅 AdjustToContents
 *          档随内容失效）。运行期 clear+重填/改文本的组合框（数据驱动页
 *          的通道/筛选/策略下拉等）必须显式设 AdjustToContents，否则首显
 *          后重填的长项被省略号截断。本 setter 切换即重算一次尺寸（Qt
 *          qcombobox.cpp:1617-1625）。
 * @param self 目标控件指针。
 * @param policy 策略枚举。
 * @return 无返回值。
 */
void XComboBox_setSizeAdjustPolicy(XComboBox* self, int policy);
/** @brief XCombo盒minimum内容Length（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XComboBox_minimumContentsLength(const XComboBox* self);
/** @brief XCombo盒set最小内容Length（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param characters int 参数。
 * @return 无返回值。
 */
void XComboBox_setMinimumContentsLength(XComboBox* self, int characters);
/** @brief XCombo盒placeholder文本（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回 UTF-8 文本；无效时返回空串。
 */
/** @brief 读取占位文本（返回新建 XString*，调用方负责 delete_base；对标 QComboBox::placeholderText）。
 * @param self 目标控件指针。
 * @return 新建 XString*；self 为 NULL 或未设置时返回 NULL。
 */
XString* XComboBox_placeholderText(const XComboBox* self);
/** @brief 读取占位文本（UTF-8 借用，对标 QComboBox::placeholderText）。
 * @param self 目标控件指针。
 * @return 内部 UTF-8 借用指针；未设置时返回空串，不得释放或修改。
 */
const char* XComboBox_placeholderText_2(const XComboBox* self);
/** @brief 设置占位文本（XString 主版本；对标 QComboBox::setPlaceholderText）。
 * @param self 目标控件指针。
 * @param placeholderText 借用 XString*；可为 NULL（按空串处理）。
 * @return 无返回值。
 */
void XComboBox_setPlaceholderText(XComboBox* self, const XString* placeholderText);
/** @brief 设置占位文本（UTF-8 兼容重载，转发主版本；对标 QComboBox::setPlaceholderText）。
 * @param self 目标控件指针。
 * @param placeholderText UTF-8 文本；可为 NULL（按空串处理）。
 * @return 无返回值。
 */
void XComboBox_setPlaceholderText_2(XComboBox* self, const char* placeholderText);
/** @brief XCombo盒is可编辑（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XComboBox_isEditable(const XComboBox* self);
/** @brief XCombo盒set可编辑（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param editable bool 参数。
 * @return 无返回值。
 */
void XComboBox_setEditable(XComboBox* self, bool editable);
/** @brief XCombo盒lineEdit（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
XLineEdit* XComboBox_lineEdit(const XComboBox* self);
/**
 * @brief      安装自定义行编辑框（对标 QComboBox::setLineEdit）。
 * @details    组合框取得所有权：安装或组合框销毁时释放行编辑框；若组合
 *             框当前不可编辑，先隐式置为可编辑（对标 Qt 安装编辑框的
 *             可用性要求）。旧行编辑框被释放，调用方不得重复释放。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      edit 新行编辑框；不能为 NULL；可带任意父控件，安装后归
 *             组合框管理。
 * @return     无返回值。
 */
void XComboBox_setLineEdit(XComboBox* self, XLineEdit* edit);

/* ==================== 弹出列表部件化（对标 view/model/validator 族） ==================== */

/**
 * @brief      查询弹出列表视图（对标 QComboBox::view）。
 * @details    首次访问懒创建内置 XListView，并以组合框条目初始化其
 *             数据模型；视图由组合框拥有。
 * @param      self 目标控件指针；NULL 返回 NULL。
 * @return     借用指针，属于组合框内部存储，不能释放。
 */
XListView* XComboBox_view(XComboBox* self);
/**
 * @brief      安装自定义弹出列表视图（对标 QComboBox::setView）。
 * @details    组合框取得视图所有权：旧视图被释放；原数据模型自动
 *             设置到新视图。调用方之后不得重复释放传入的视图。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      view 新视图；不能为 NULL；可带任意父控件，安装后归
 *             组合框管理。
 * @return     无返回值。
 */
void XComboBox_setView(XComboBox* self, XListView* view);
/**
 * @brief      查询条目数据模型（对标 QComboBox::model）。
 * @details    首次访问懒创建内置模型并随组合框条目同步（增删改条目
 *             后再次访问时刷新）。
 * @param      self 目标控件指针；NULL 返回 NULL。
 * @return     借用指针，属于组合框内部存储，不能释放。
 */
XAbstractItemModel* XComboBox_model(XComboBox* self);
/**
 * @brief      安装外部数据模型（对标 QComboBox::setModel）。
 * @details    所有权对齐 Qt 6.8（qcombobox.cpp:2038-2062）：组合框**不**
 *             取得新模型所有权——新模型为借用，本控件析构不释放它；仅当
 *             被替换的旧模型是组合框内部懒创建（m_modelOwned）时才释放，
 *             等价 Qt 的 `if (d->model && d->model->QObject::parent() ==
 *             this) delete d->model;`。
 *
 *             **模型是唯一数据源**（Qt 6.8 实测：setModel 后 count 随模型
 *             行数、itemText 取自 modelColumn 列；删除外部模型后 count=0、
 *             currentIndex=-1）。本实现的条目数组是模型的镜像：
 *             - setModel 立刻按模型行数/文本重建条目，并按 Qt 口径重设当前
 *               项（空模型 ⇒ -1；非空 ⇒ 0）；
 *             - 连接模型的 rowsInserted/rowsRemoved/dataChanged/destroyed，
 *               模型变化即同步（插入在当前项之前静默右移当前索引，移除当前
 *               项按 Qt rowsRemoved 口径改选，模型销毁 ⇒ 清空）；
 *             - addItem/insertItem/setItemText/removeItem/clear 在外部模型
 *               安装期间**写回模型**（insertRows/removeRows/setData），
 *               不再只改本地镜像；
 *             - 项图标/项数据走**模型角色**（[2026-11-26 角色单源]）：
 *               DecorationRole 与 UserRole 的事实源是模型角色表，组合框的
 *               m_itemIcons（图标缓存，绘制链取数处）/m_itemData（本地副本）
 *               由写入口同步、读侧模型优先。role 入口
 *               setItemData_3/itemData_3 与 setItemIcon/setItemData 写读
 *               同一格（Qt qcombobox.cpp:1772-1780/2273-2280/2446-2467），
 *               见 XComboBox_setItemIcon/setItemData 注记。
 *
 *             与 Qt 的差异：Qt 的条目**就是**模型行且 `view()` 直接展示模型；
 *             本库镜像一份文本用于闭态绘制与 findText 等便捷查询，外部直接改
 *             模型（setData）同样经 dataChanged 同步，故对外语义一致。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      model 新模型（借用）；NULL 为空操作（对标 Qt 对 0 模型告警
 *             并返回）。
 * @return     无返回值。
 */
void XComboBox_setModel(XComboBox* self, XAbstractItemModel* model);
/**
 * @brief      查询弹出层期望宽度（对标 QFontComboBox 的弹层宽度定制）。
 * @details    本虚槽对外唯一公开入口（2026-11-14 契约收口）：`_base` 只做
 *             空/虚表守卫 + 一次查槽分派，基类缺省（返回控件宽）在本类
 *             挂表的 static VXComboBox_popupWidth 承载；不再有无后缀同名
 *             公开入口，派生类槽内回落基类口径用
 *             XClass_Parent(XComboBox, EXComboBox_PopupWidth,
 *             int(*)(const XComboBox*))。
 *             Qt 6.8 实测：QComboBox 弹层宽 = 控件宽；QFontComboBox 在
 *             resizeEvent 里把弹层容器宽改为 `min(控件宽×5/3, 屏幕可用宽)`
 *             （qfontcombobox.cpp:526-537；本机探针 combo 120 宽 ⇒ 普通
 *             组合框 120、字体组合框 200）。本虚槽即该定制点。
 * @param      self 目标控件；NULL 返回 0。
 * @return     弹层期望宽度（px）。
 */
int XComboBox_popupWidth_base(const XComboBox* self);
/**
 * @brief      查询条目是否为分隔条（对标 Qt 的
 *             `itemData(index, Qt::AccessibleDescriptionRole) == "separator"`）。
 * @details    Qt 6.8 没有 isSeparator() 公共 API；分隔条在 Qt 里是模型行的
 *             AccessibleDescriptionRole 数据（本机 Qt 探针：insertSeparator
 *             后该行文本为空、角色="separator"、flags 去掉
 *             ItemIsEnabled/ItemIsSelectable）。本库模型无角色体系，故以
 *             平行标记数组承载并提供本查询；`ItemIsEnabled` 的对应语义由
 *             isTabEnabled 式的条目启用位之外的「不可选中」体现在弹层命中
 *             路径（分隔条不响应悬停高亮与激活）。
 * @param      self 目标控件；NULL 返回 false。
 * @param      index 条目索引。
 * @return     分隔条返回 true；越界或普通条目返回 false。
 */
bool XComboBox_isItemSeparator(const XComboBox* self, int index);
/**
 * @brief      查询模型显示列（对标 QComboBox::modelColumn）。 @param self 目标控件。 @return 列号（默认 0）。
 */
int XComboBox_modelColumn(const XComboBox* self);
/**
 * @brief      设置模型显示列（对标 QComboBox::setModelColumn）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      column 列号；越界由视图侧按模型列数钳制。
 * @return     无返回值。
 */
void XComboBox_setModelColumn(XComboBox* self, int column);
/**
 * @brief      设置根模型索引（对标 QComboBox::setRootModelIndex）。
 * @details    语义对齐 qcombobox.cpp:2125-2133：同值早退；保存根后转发
 *             弹层视图的 `view()->setRootIndex(index)`
 *             （XAbstractItemView_setRootIndex 虚槽），并按新根**重建**
 *             combo 的条目镜像（模型行数 = `rowCount(root)`，条目文本 =
 *             `index(i, modelColumn, root)`）。
 *             XGui 无 QModelIndex，以 (row, col) 平铺承载；(0,0) 与负值
 *             表示**全量根**（对应 Qt 的无效 QModelIndex，缺省口径）。
 *             其余 (row,col)：§B2 树节点表命中 ⇒ 该节点的子行；未命中
 *             但在模型坐标范围内 ⇒ 有效叶子根（Qt rowCount(leaf)==0，
 *             可见行数 0）；坐标越界 ⇒ Qt 的 QModelIndex 无效 ⇒ 仍按
 *             全量根。
 *             **有界差异**：① 树节点恰好位于 (0,0) 时无法被选作根（与
 *             全量根哨兵冲突）；② 未安装外部模型的本地条目数组没有根
 *             层级，setter 只转发视图、不改本地条目；③ 模型行插入/删除
 *             信号无 parent 载荷，根下子行的增量信号无法与顶层行区分
 *             （信号到达时按当前根整体重镜像）；④ **行结构**类写回
 *             （addItem/insertItem/insertItems/removeItem/clear）在外部
 *             模型安装期间仍按**顶层行**写回模型——XAbstractItemModel 的
 *             insertRows/removeRows 没有 parent 形参，根下子行的
 *             「插行/删行 parent 载荷桥」本库不做（有界差异，改模型接口
 *             才能补）；⑤ **条目内容**类写回一律按根解析，与镜像读同源
 *             `index(i, modelColumn, root)`：setItemText/_2、
 *             setItemData(DisplayRole/EditRole) 与可编辑提交的
 *             InsertAtCurrent（returnPressed/editingFinished 结算）都落在
 *             根的**第 i 个子行**；根下该格不存在（子行缺该列/有效叶子根）
 *             时按 Qt 无效 QModelIndex 口径 fail-closed **不写**（不回落
 *             盲写顶层第 i 行）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      row 根行号（row/col 任一为负、或恰为 (0,0) = 全量根）。
 * @param      col 根列号。
 * @return     无返回值。
 */
void XComboBox_setRootModelIndex(XComboBox* self, int row, int col);
/**
 * @brief      查询根模型索引（对标 QComboBox::rootModelIndex）。
 * @param      self 目标控件；NULL 时输出 0。
 * @param      row 输出根行号；可 NULL 忽略（调用方提供存储）。
 * @param      col 输出根列号；可 NULL 忽略。
 * @return     无返回值。
 */
void XComboBox_rootModelIndex(const XComboBox* self, int* row, int* col);
/**
 * @brief      设置输入校验器（对标 QComboBox::setValidator）。
 * @details    **不透明承载入口**：本库现已建立 `XValidator` 公共基类
 *             （§validator，见 XValidator.h），但本入口为兼容既有调用面与
 *             既有回归锁，仍保留「保存并回读」的**零解引用**语义——
 *             它不解引用该指针（调用方可传任意载荷，含非 XClass 对象；
 *             嗅探即越界读 UB），也**不**参与输入过滤。
 *             要真正接上校验，用两个类型化入口之一：
 *             `XComboBox_setValidator_2(XValidator*)`（§validator 统一
 *             消费）或 §B10 的
 *             `XComboBox_setRegularExpressionValidator()`（框架现成的
 *             `XRegularExpressionValidator`，经函数指针钩子接线）。
 *             关闭可编辑态（setEditable(false)）时校验器随之清除且不恢复
 *             ——对标 Qt（qcombobox.cpp:1740 note「When disabling the
 *             editable state, the validator and completer are removed」；
 *             本机 Qt 6.8.3 探针：setEditable(false) 后 validator()==nullptr，
 *             再 setEditable(true) 仍为 nullptr）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      validator 校验器指针；NULL 清除。**借用**，组合框不取得
 *             所有权；调用方须保证其生命周期覆盖使用期。
 * @return     无返回值。
 * @warning    本入口不校验指针类型、不解引用——传错类型不会当场报错，
 *             只是不生效。需要生效请用类型化入口。
 * @see        XComboBox_setRegularExpressionValidator
 */
void XComboBox_setValidator(XComboBox* self, void* validator);
/**
 * @brief      查询输入校验器（对标 QComboBox::validator）。
 * @details    对标 `return d->lineEdit ? d->lineEdit->validator() : nullptr;`
 *             （qcombobox.cpp:1927-1930）。本实现读**保存的指针**（两入口
 *             共用同一读取面），与 Qt 有一处**有意偏差**（2026-11-15 复核①
 *             订正文档，此前误称「非可编辑返回 NULL」）：
 *             - **非可编辑时仍回读已保存指针**——Qt 无行编辑恒 NULL；
 *               本实现的设置入口在非可编辑态也落位（类型化入口在
 *               setEditable(true) 时补挂），读取面随之保持可回读。
 *               既有回归锁（xgui_demo_apitest_input.c 的不透明承载往返、
 *               QtAlign validatorAppliesWhenBecomingEditable）锁定该口径；
 *             - setEditable(false) 已把两字段清空 ⇒ 此时自然返回 NULL
 *               （与 Qt「editable 变 false 校验器被移除」同效）；
 *             - 未设置返回 NULL（与 Qt 同）。
 * @param      self 目标控件；NULL 返回 NULL。
 * @return     借用指针；未设置返回 NULL。
 */
void* XComboBox_validator(const XComboBox* self);
/**
 * @brief      设置类型化校验器（对标 QComboBox::setValidator(const
 *             QValidator*)，§validator 统一消费入口）。
 * @details    与 Qt 的 `const QValidator*` 同义：入参是 XValidator 公共基类
 *             指针（validate/fixup 双虚槽），校验经内嵌行编辑的
 *             XLineEdit_setValidator_2 → XValidator_validate_base/fixup_base
 *             统一消费（编辑期 Invalid 回滚 + inputRejected、Enter/失焦
 *             hasAcceptableInput||fixup 门禁）。
 *             **兼容红线**：`XComboBox_setValidator(void*)` 的「零解引用、
 *             仅承载、可回读」契约与既有回归锁逐字保留（该入口不能嗅探
 *             载荷类型，故留作不透明承载）；本 `_2` 入口按类型把关，是
 *             真正接线的类型化入口。命名与 XLineEdit/XAbstractSpinBox 的
 *             `setValidator_2` 一致（本仓 `_2` 重载拆分约定）。
 *             三入口互斥：任一入口落位都清掉另两口的接线，保证
 *             `validator()` 的单一读取面（`m_validator`）与行编辑的单一
 *             事实源不分叉。类型化校验器为**借用**指针，组合框不取得
 *             所有权；生命周期由调用方覆盖使用期（或先以 NULL 解绑）。
 *             仅在可编辑态（有内嵌编辑框）时立即生效；不可编辑时先保存，
 *             转可编辑时补挂（同 §B10 有意偏差口径）。
 * @param      self 目标控件；可为 NULL。
 * @param      validator XValidator 借用指针；NULL 清除类型化校验器。
 * @return     无返回值。
 * @see        XComboBox_validatorObject, XComboBox_setValidator,
 *             XComboBox_setRegularExpressionValidator
 */
void XComboBox_setValidator_2(XComboBox* self, XValidator* validator);
/**
 * @brief      查询类型化校验器（借用；未设置为 NULL）。
 * @details    与 `XComboBox_validator` 读同一 `m_validator` 面，但按类型收窄
 *             返回；未通过 setValidator_2 设置时返回 NULL（即使不透明入口
 *             承载了任意载荷，也不把非 XValidator 载荷冒充类型化校验器）。
 * @param      self 目标控件；NULL 返回 NULL。
 * @return     XValidator 借用指针，不得释放；NULL=无类型化校验器。
 */
XValidator* XComboBox_validatorObject(const XComboBox* self);
#if XRegularExpression_ON
/**
 * @brief      设置正则校验器并接入编辑提交链（类型化入口，§B10）。
 * @details    把框架现成的 `XRegularExpressionValidator`（XCore/XCode/
 *             XRegularExpression/，对标 Qt QRegularExpressionValidator）
 *             接到内嵌行编辑的 validate 钩子上：
 *             - **编辑期**：非法编辑由控制器回滚并发射 inputRejected
 *               （qwidgetlinecontrol.cpp:1600-1650 的 validate 消费点）；
 *             - **Enter/失焦提交**：过 `hasAcceptableInput() || fixup()`
 *               门禁（qwidgetlinecontrol.cpp:1649-1657、qlineedit.cpp:1958）
 *               ⇒ 非法输入**不提交**（不入条目、不改当前项）；
 *             - **fixup**：Qt 的 QRegularExpressionValidator 不重写 fixup
 *               （qvalidator.cpp:250 缺省空实现），本入口同样不提供修复
 *               回调 ⇒ 非法文本失焦后原样留在编辑框里（本机 Qt 探针
 *               v1：text='zzz' count 不变、editingFinished 不发射）。
 *             语义口径：空表达式恒 Acceptable；整串匹配⇒Acceptable；
 *             空串/前缀可续⇒Intermediate；否则 Invalid
 *             （qvalidator.cpp:994-1013 / XRegularExpressionValidator.c）。
 *             与 `setValidator(void*)` 共用 `m_validator` 读取面：本入口
 *             同时写 `m_validator`（供 `validator()` 回读同一指针）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      validator 校验器；NULL 清除。**借用**（不取得所有权），
 *             调用方须保证其生命周期覆盖使用期。
 * @return     无返回值。
 * @warning    仅在可编辑态（有内嵌编辑框）时立即生效；不可编辑时先保存，
 *             转可编辑（setEditable(true)/setLineEdit）时补挂。
 * @note       这是本项目对 Qt 的**有意增强**：Qt 在无行编辑时
 *             setValidator 是空操作、配置直接丢失（qcombobox.cpp:1914-1918
 *             的 `if (d->lineEdit)` 无 else），本实现把配置留住并在装框时
 *             补挂。
 */
void XComboBox_setRegularExpressionValidator(
        XComboBox* self, struct XRegularExpressionValidator* validator);
/**
 * @brief      查询已接入编辑提交链的正则校验器（借用；未设置为 NULL）。
 * @param      self 目标控件；NULL 返回 NULL。
 * @return     借用指针，不得释放；与 `XComboBox_validator` 读同一指针。
 */
struct XRegularExpressionValidator*
XComboBox_regularExpressionValidator(const XComboBox* self);
#endif /* XRegularExpression_ON */
/**
 * @brief      设置条目委托（对标 QComboBox::setItemDelegate）。
 * @details    对标 Qt 语义转发给弹层视图：等价
 *             `view()->setItemDelegate(delegate)`（XAbstractItemView_
 *             setItemDelegate，qcombobox.cpp:2000-2019）——委托参与弹层
 *             视图的**编辑路径**（行级→列级→本指针→内建默认委托的解析
 *             顺序，见 XAbstractItemView.h 委托节）；委托绘制/sizeHint
 *             钩子是否消费由弹层视图的 paintEvent 决定（基类只保证编辑
 *             路径）。委托为**借用**语义，组合框与视图都不取得所有权，
 *             调用方负责其生命周期；传入非 XItemDelegate 指针并在开启
 *             弹层编辑后使用为未定义行为（视图按 XItemDelegate* 虚表
 *             分派）。
 *             **NULL 语义（与 Qt 逐点一致）**：拒绝并告警。Qt 原文
 *             qcombobox.cpp:2006-2013 —— `if (Q_UNLIKELY(!delegate))` 先
 *             `qWarning("QComboBox::setItemDelegate: cannot set a 0
 *             delegate")` 再 `return;`（无异常、不改委托）。本入口对 NULL
 *             只以 XPrintf 留痕后返回，**不动**已生效的委托
 *             （itemDelegate() 仍返回原委托：自定义的仍是自定义、默认的
 *             仍是默认）。Qt 不提供「NULL 卸回默认」的复位语义，本库同
 *             ——要换回默认委托请显式装一个默认委托实例。此前本入口把
 *             NULL 当「卸下显式委托」（有界差异）已收口删除。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param delegate 委托对象指针（XItemDelegate* 或其派生）；NULL 被拒绝
 *             （保留原委托）。
 * @return     无返回值。
 * @warning    组合框不接管 delegate 的所有权（借用）；默认委托归弹层
 *             视图所有，随组合框析构释放。
 */
void XComboBox_setItemDelegate(XComboBox* self, void* delegate);
/**
 * @brief      查询条目委托（对标 QComboBox::itemDelegate）。
 * @details    对标 Qt 读弹层视图（qcombobox.cpp:1986-1990）：返回
 *             `view()->itemDelegate()`。Qt 的视图构造即持有默认委托，故
 *             本查询**恒返回非 NULL**（组合框存在且视图创建成功时）：
 *             - 已 setItemDelegate 自定义委托 ⇒ 返回该借用指针；
 *             - 未设置过委托（或 setItemDelegate(NULL) 被拒）⇒ 懒创建并
 *               返回视图默认委托
 *               （XAbstractItemView_resolveDelegate 的 m_defaultDelegate），
 *               该对象归**弹层视图**所有，视图由本组合框拥有并在
 *               VXComboBox_deinit 释放 ⇒ 默认委托生命周期闭合于组合框。
 *             首次调用会懒创建弹层视图（同 Qt view()）。
 * @param      self 目标控件；NULL 返回 NULL。
 * @return     借用指针（显式委托或默认委托）；不得释放。
 */
void* XComboBox_itemDelegate(const XComboBox* self);
/**
 * @brief      输入法查询（对标 QComboBox::inputMethodQuery，简化承载）。
 * @details    当前仅支持返回编辑文本类查询：可编辑模式返回行编辑框
 *             内容，只读模式返回当前项文本；其余查询返回空文本。
 *             注：Qt 口径的强类型版本见 `XComboBox_inputMethodQuery_2`；
 *             本函数是项目既有的 XString 简化入口（调用点在
 *             Test/XGuiDemo），保留不动。
 * @param      self 目标控件；NULL 返回 NULL。
 * @param      query 查询类别（Qt::InputMethodQuery 数值）。
 * @return     新建 XString*（空文本也返回对象）；调用方负责
 *             XClassDelete 释放。
 */
XString* XComboBox_inputMethodQuery(XComboBox* self, int query);
/**
 * @brief      输入法查询（双参重载；对标 QComboBox::inputMethodQuery(
 *             Qt::InputMethodQuery, const QVariant&)，qcombobox.h:161）。
 * @details    Qt 6.8 本机探针实测（QComboBox 只读与可编辑两态）：
 *             - 可编辑 ⇒ 除下述外一律取**内嵌行编辑框**的查询结果：
 *               ImCursorRectangle = 光标矩形（QRect，探针
 *               QRect(66,0 9x19)）、ImSurroundingText = 编辑文本、
 *               ImCursorPosition = 光标字符位置；
 *             - 只读 ⇒ 走 QWidget 缺省：ImCursorRectangle =
 *               (width/2, 0, 1, height)（探针 QRect(40,0 1x30)），
 *               ImSurroundingText/ImCursorPosition 为**无效变体**；
 *             - argument 不改变结果（Qt 对 ImCursorRectangle 才转发
 *               lineEdit，行编辑的双参实现忽略 argument；探针带
 *               QPointF 参数结果一致）。
 *             本实现与 Qt 同构：可编辑时把 ImCursorRectangle/
 *             ImSurroundingText/ImCursorPosition 交给行编辑框
 *             （XWidget_inputMethodQuery_base 虚槽），其余回落基类
 *             XWidget_inputMethodQuery_base（含 ImInputItemClipRectangle/
 *             ImHints/ImEnabled/ImAnchorPosition/ImAnchorRectangle）。
 * @param      self 目标控件；NULL 返回 NULL。
 * @param      query 查询项（Qt::InputMethodQuery 数值）。
 * @param      argument 备用参数（Qt 的 QVariant；本库以 XVariant 借用
 *             承载，可 NULL）。仅随转发下行，当前无查询项消费。
 * @return     新建 XVariant（调用方 XClassDelete 释放）；不支持的查询项
 *             返回 NULL（等价 Qt 无效 QVariant）。
 */
XVariant* XComboBox_inputMethodQuery_2(XComboBox* self, int query,
                                       const XVariant* argument);
/** @brief XCombo盒current索引（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XComboBox_currentIndex(const XComboBox* self);
/** @brief 读取当前文本（返回新建 XString*，调用方负责 delete_base；对标 QComboBox::currentText）。
 * @details 对标 Qt 6.8 文档：可编辑时 current text 即行编辑显示值——
 *          编辑框文本与当前项文本分叉（用户编辑中/程序化 setEditText
 *          未命中项）时返回编辑框文本；同步态或不可编辑时返回当前项
 *          文本（无当前项返回空文本）。
 * @param self 目标控件指针。
 * @return 新建 XString*；无当前项时返回空 XString*。
 */
XString* XComboBox_currentText(const XComboBox* self);
/** @brief 读取当前文本（UTF-8 借用；对标 QComboBox::currentText）。
 * @details 分叉语义同 XComboBox_currentText；分叉态借用的是行编辑框
 *          内部缓冲（行编辑文本变更后失效），同步态借用项文本存储。
 * @param self 目标控件指针。
 * @return 内部 UTF-8 借用指针；无当前项时返回空串，不得释放或修改。
 */
const char* XComboBox_currentText_2(const XComboBox* self);
/** @brief 读取指定项文本（返回新建 XString*，调用方负责 delete_base；对标 QComboBox::itemText）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 新建 XString*；参数无效时返回 NULL。
 */
XString* XComboBox_itemText(const XComboBox* self, int index);
/** @brief 读取指定项文本（UTF-8 借用；对标 QComboBox::itemText）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 内部 UTF-8 借用指针；参数无效时返回空串，不得释放或修改。
 */
const char* XComboBox_itemText_2(const XComboBox* self, int index);
/** @brief 查找文本所在项（XString 主版本；对标 QComboBox::findText）。
 * @param self 目标控件指针。
 * @param text 借用 XString*；不能为 NULL。
 * @return 匹配项索引；未命中或参数无效时返回 -1。
 */
int XComboBox_findText(const XComboBox* self, const XString* text);
/** @brief 查找文本所在项（UTF-8 兼容重载；对标 QComboBox::findText）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 匹配项索引；未命中或参数无效时返回 -1。
 */
int XComboBox_findText_2(const XComboBox* self, const char* text);
/**
 * @brief      按 Qt::MatchFlags 查找文本所在项（对标
 *             QComboBox::findText(text, flags)，qcombobox.h:61-65）。
 * @details    匹配口径（Qt 6.8 本机探针 + QAbstractItemModel::match 原文，
 *             见 XComboBoxMatchFlag）：MatchExactly 恒大小写敏感；
 *             Contains/StartsWith/EndsWith 缺省不敏感、带
 *             MatchCaseSensitive 后敏感；MatchRegularExpression 做
 *             未锚定的正则子串搜索、MatchWildcard 做 NonPath 整串通配，
 *             两者缺省不敏感；模式无效时 fail-closed 返回 -1。
 * @param      self 目标控件；NULL 返回 -1。
 * @param      text UTF-8 文本；NULL 或空串返回 -1。
 * @param      flags XComboBoxMatchFlag 位组合。
 * @return     首个命中项索引；未命中 -1。
 */
int XComboBox_findText_3(const XComboBox* self, const char* text,
                         unsigned flags);
/** @brief 在指定索引插入项（XString 主版本；对标 QComboBox::insertItem）。
 * @param self 目标控件指针。
 * @param index 索引（0 起，负数插最前、超出追加）。
 * @param text 借用 XString*；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_insertItem(XComboBox* self, int index, const XString* text);
/** @brief 在指定索引插入项（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param index 索引（0 起，负数插最前、超出追加）。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_insertItem_2(XComboBox* self, int index, const char* text);
/** @brief 在指定索引插入带图标与用户数据的项（对标
 *         `QComboBox::insertItem(int, const QIcon&, const QString&,
 *         const QVariant& userData = {})`，qcombobox.h:132-141）。
 * @details 图标以路径承载（本库无 QIcon 值参数；与 setItemIcon 同源），
 *          用户数据以字符串承载（本库 setItemData 同源）。等价于
 *          insertItem_2 + setItemIcon_2 + setItemData_2 的组合，单次接线
 *          避免中间态（插入瞬间条目既无图标也无数据）。图标/数据为 NULL
 *          表示该字段为空。
 * @param self 目标控件指针。
 * @param index 索引（0 起，负数插最前、超出追加）。
 * @param iconPath 图标路径（UTF-8）；可为 NULL。
 * @param text UTF-8 文本；不能为 NULL。
 * @param userData 用户数据（UTF-8）；可为 NULL。
 * @return 无返回值。
 */
void XComboBox_insertItem_3(XComboBox* self, int index, const char* iconPath,
                            const char* text, const char* userData);
/** @brief 在指定索引插入带用户数据的项（对标
 *         `QComboBox::insertItem(int, const QString&, const QVariant&)`）。
 * @param self 目标控件指针。
 * @param index 索引（0 起，负数插最前、超出追加）。
 * @param text UTF-8 文本；不能为 NULL。
 * @param userData 用户数据（UTF-8）；可为 NULL。
 * @return 无返回值。
 */
void XComboBox_insertItem_4(XComboBox* self, int index, const char* text,
                            const char* userData);
/** @brief 在指定索引批量插入项（XStringList 主版本；对标 QComboBox::insertItems）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param texts 借用 XStringList*（元素为 XString*）；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_insertItems(XComboBox* self, int index, const XStringList* texts);
/** @brief 在指定索引批量插入项（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param texts NULL 结尾的 UTF-8 字符串数组；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_insertItems_2(XComboBox* self, int index, const char* const* texts);
/** @brief 尾部追加项（XString 主版本；对标 QComboBox::addItem）。
 * @param self 目标控件指针。
 * @param text 借用 XString*；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_addItem(XComboBox* self, const XString* text);
/** @brief 尾部追加项（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_addItem_2(XComboBox* self, const char* text);
/** @brief 追加带图标与用户数据的项（对标
 *         `QComboBox::addItem(const QIcon&, const QString&,
 *         const QVariant& userData = {})`，qcombobox.h:132-141）。
 * @details 等价 insertItem_3(count(), ...)（Qt addItem 即插到尾部）。
 * @param self 目标控件指针。
 * @param iconPath 图标路径（UTF-8）；可为 NULL。
 * @param text UTF-8 文本；不能为 NULL。
 * @param userData 用户数据（UTF-8）；可为 NULL。
 * @return 无返回值。
 */
void XComboBox_addItem_3(XComboBox* self, const char* iconPath,
                         const char* text, const char* userData);
/** @brief 追加带用户数据的项（对标
 *         `QComboBox::addItem(const QString&, const QVariant& userData)`）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；不能为 NULL。
 * @param userData 用户数据（UTF-8）；可为 NULL。
 * @return 无返回值。
 */
void XComboBox_addItem_4(XComboBox* self, const char* text,
                         const char* userData);
/** @brief 批量追加项（XStringList 主版本；对标 QComboBox::addItems）。
 * @param self 目标控件指针。
 * @param texts 借用 XStringList*（元素为 XString*）；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_addItems(XComboBox* self, const XStringList* texts);
/** @brief 批量追加项（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param texts NULL 结尾的 UTF-8 字符串数组；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_addItems_2(XComboBox* self, const char* const* texts);
/** @brief XCombo盒insertSeparator（对标 Qt 同名接口）。
 * @details 插入**不可选分隔条**（Qt 6.8 实测：条目文本为空、
 *          `itemData(i, Qt::AccessibleDescriptionRole) == "separator"`、
 *          flags 去掉 ItemIsEnabled/ItemIsSelectable；索引越界口径同
 *          insertItem——负数插最前、超出追加）。弹层对该行绘制横线，
 *          悬停/激活/补全命中均跳过。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 无返回值。
 */
void XComboBox_insertSeparator(XComboBox* self, int index);
/** @brief XCombo盒remove项（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 无返回值。
 */
void XComboBox_removeItem(XComboBox* self, int index);
/** @brief 设置指定项文本（XString 主版本；对标 QComboBox::setItemText）。
 * @details [2026-11-26 根口径] 外部模型安装期间回写模型的格与镜像**读**的
 *          格逐点同源（Qt `d->model->setData(d->model->index(index,
 *          d->modelColumn, d->root), value)`）：设了真实树根时落在根的
 *          **第 index 个子行**；根下该格不存在（子行缺该列等）时按 Qt 无效
 *          QModelIndex 口径不写（fail-closed）。未装外部模型时改本地条目
 *          文本（镜像行；内部模型的单元格文本由 syncModel 从条目回填）。
 * @param self 目标控件指针。
 * @param index 索引（0 起；根之下按镜像行计）。
 * @param text 借用 XString*；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_setItemText(XComboBox* self, int index, const XString* text);
/** @brief 设置指定项文本（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_setItemText_2(XComboBox* self, int index, const char* text);
/** @brief XCombo盒clear（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XComboBox_clear(XComboBox* self);

/* ==================== 弹出与选择 ==================== */

/**
 * @brief      弹出条目列表（对标 QComboBox::showPopup，public virtual）。
 * @details    对标 Qt 6.8 qcombobox.cpp:2621-2625：无条目（count()<=0）
 *             时为空操作、不建弹层；已有弹层时为空操作（幂等）。子类经
 *             虚表重载 `showPopup` 名称的公共入口即本函数，内部实现挂在
 *             XComboBox_showPopup_base 供基类链调用。
 * @param      self 目标控件指针；NULL 时函数不执行任何操作。
 * @return     无返回值。
 */
void XComboBox_showPopup(XComboBox* self);
/**
 * @brief      收起条目列表（对标 QComboBox::hidePopup，public virtual）。
 * @details    对标 Qt 6.8 qcombobox.cpp:2866-2871：未弹出时为空操作；
 *             收起时解除弹层模态抓取并把焦点交回宿主顶层窗口。
 * @param      self 目标控件指针；NULL 时函数不执行任何操作。
 * @return     无返回值。
 */
void XComboBox_hidePopup(XComboBox* self);
/** @brief 弹出条目列表的基类实现（子类重载后的父类链入口；语义同
 *         XComboBox_showPopup）。 @param self 目标控件。 */
void XComboBox_showPopup_base(XComboBox* self);
/** @brief 收起条目列表的基类实现（子类重载后的父类链入口；语义同
 *         XComboBox_hidePopup）。 @param self 目标控件。 */
void XComboBox_hidePopup_base(XComboBox* self);
/** @brief XCombo盒popup可见（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XComboBox_popupVisible(const XComboBox* self);
/** @brief XCombo盒set当前索引（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 无返回值。
 */
void XComboBox_setCurrentIndex(XComboBox* self, int index);
/** @brief 设置当前文本（XString 主版本；对标 QComboBox::setCurrentText）。
 * @param self 目标控件指针。
 * @param text 借用 XString*；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_setCurrentText(XComboBox* self, const XString* text);
/** @brief 设置当前文本（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_setCurrentText_2(XComboBox* self, const char* text);
/** @brief XCombo盒clearEdit文本（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XComboBox_clearEditText(XComboBox* self);
/** @brief 设置可编辑框文本（XString 主版本；对标 QComboBox::setEditText）。
 * @param self 目标控件指针。
 * @param text 借用 XString*；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_setEditText(XComboBox* self, const XString* text);
/** @brief 设置可编辑框文本（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 无返回值。
 */
void XComboBox_setEditText_2(XComboBox* self, const char* text);
/** @brief 设置项图标路径（XString 主版本；对标 QComboBox::setItemIcon 的路径简化）。
 * @details 图标参与渲染（P3-56）：闭态当前项图标、弹层 DecorationRole
 *          逐行装饰（按 iconSize 预缩放，解码图像由组合框自持）与
 *          sizeHint 的 iconSize+4 宽度计入（Qt CE_ComboBoxLabel/
 *          recomputeSizeHint 口径）；路径解码失败该条目按无图标画。
 * @note  与 `setItemData_3(i, DecorationRole, path)` 是**同一条通道**
 *        （[2026-11-26 角色单源]）：Qt 的 setItemIcon 就是
 *        `model->setData(mi, icon, Qt::DecorationRole)`
 *        （qcombobox.cpp:2446-2453），itemIcon 就是 `model->data(mi,
 *        DecorationRole)`（:1772-1780）。本库按对齐矩阵 §2 形状差异第 7
 *        类把 QIcon 窄化为图标路径：**模型角色表是该值的事实源**，本控件
 *        的图标平行数组 m_itemIcons 降为它的内部缓存（绘制链取数处）。
 *        因此本入口 / setItemData(DecorationRole) 都会写模型同一格；
 *        外部模型直接供 DecorationRole 时镜像会把它同步进图标缓存。
 *        **外部模型拒写**（只读派生模型）时该角色落不进模型（Qt
 *        setData 返回 false 同口径）：本地图标缓存保留到下一次镜像，
 *        此后按模型值（无值 ⇒ 无图标）收敛。
 * @param self 目标控件。
 * @param index 项索引。
 * @param path 借用 XString*；可为 NULL（清除，模型角色条目一并擦除）。
 * @return 无返回值。
 */
void XComboBox_setItemIcon(XComboBox* self, int index, const XString* path);
/** @brief 设置项图标路径（UTF-8 兼容重载）。 */
void XComboBox_setItemIcon_2(XComboBox* self, int index, const char* path);
/** @brief 读取项图标路径（内部借用 XString*；不得释放）。 */
const XString* XComboBox_itemIcon(const XComboBox* self, int index);
/** @brief 读取项图标路径（UTF-8 借用）。 */
const char* XComboBox_itemIcon_2(const XComboBox* self, int index);
/** @brief 设置项数据（XString 主版本；对标 QComboBox::setItemData 的字符串简化）。
 * @details 等价于 `setItemData_3(index, Qt::UserRole, data)`——Qt 缺省
 *          role 为 UserRole（qcombobox.h:130）。
 *          [2026-11-26 角色单源] 写入口径同 Qt：值落到
 *          `model->setData(model->index(index, modelColumn, root),
 *          Qt::UserRole)`（qcombobox.cpp:2459-2467）——内部懒建模型/外部
 *          借用模型的角色表都会被写。组合框本地平行数组 m_itemData 保留为
 *          **本地副本**：模型不可写或该条目无模型格可映射时，读侧回落到它
 *          ⇒ 单参入口（currentData/findData）语义不丢。
 * @param self 目标控件。
 * @param index 项索引。
 * @param data 借用 XString*；可为 NULL（清除，模型角色条目一并擦除）。
 * @return 无返回值。
 */
void XComboBox_setItemData(XComboBox* self, int index, const XString* data);
/** @brief 设置项数据（UTF-8 兼容重载）。 */
void XComboBox_setItemData_2(XComboBox* self, int index, const char* data);
/** @brief 设置指定角色的项数据（XString 主版本；对标 QComboBox::setItemData
 *         的 role 形参，qcombobox.h:130 / qcombobox.cpp:2459-2467）。
 * @details 写入口径（Qt：`model->setData(model->index(index, modelColumn,
 *          root), value, role)`）按角色分四路：
 *          - **UserRole**：本入口转发单参 setItemData（同一格写模型角色表
 *            **并**更新本地副本 m_itemData；currentData/findData/既有调用
 *            点语义逐点不变——读侧模型优先、副本回落）；
 *          - **DisplayRole/EditRole**：改写条目文本（等价 setItemText；
 *            Qt 的 itemRole() 就是这两个角色，qcombobox.cpp:1435-1437；
 *            外部模型时回写模型列——坐标即镜像读的
 *            `index(index, modelColumn, root)`：设了真实树根时落在根的第
 *            index 个子行）。NULL 不落盘——与 setItemText 的 NULL 守卫同
 *            口径，Qt 侧无效变体 setData 亦为 false；
 *          - **DecorationRole**：与 setItemIcon 是**同一条通道**（Qt
 *            qcombobox.cpp:2446-2453 的 setItemIcon 就是写该角色）：值
 *            落模型角色表并同步本控件图标缓存（对齐矩阵 §2 第 7 类
 *            「QIcon→图标路径」）。图标**真进绘制链**：闭态当前项经 XIcon
 *            解码绘制、弹层视图 DecorationRole 逐行装饰（P3-56 段）。
 *            NULL 清除图标（等价 Qt 空 QIcon，模型角色条目一并擦除）。
 *            外部模型为借用时该角色写进借用模型（Qt 同口径）；
 *          - **其余角色**：走 XAbstractItemModel 的逐角色通道（GAP-05
 *            m_roleCells）。坐标即 Qt 的 `index(index, modelColumn, root)`：
 *            全量根取 (index, modelColumn)，真实树根经 indexTree 解析子格。
 *            值为 NULL 擦除该角色条目（模型侧同口径）。
 *          越界索引 / 负 role / 超出模型打包边界的 role 一律 fail-closed
 *          静默 no-op（不崩、不落盘）。
 * @param self 目标控件。
 * @param index 项索引（对标 Qt 的**已解析**行：根之下按镜像行计）。
 * @param role 角色编号（XItemDataRole；UserRole=256 起为用户角色）。
 * @param data 借用 XString*；可为 NULL（DecorationRole 为清除图标；
 *             其余角色为擦除该角色）。
 * @return 无返回值。
 */
void XComboBox_setItemData_3(XComboBox* self, int index, int role,
                             const XString* data);
/** @brief 设置指定角色的项数据（UTF-8 兼容重载）。 */
void XComboBox_setItemData_4(XComboBox* self, int index, int role,
                             const char* data);
/** @brief 读取项数据（内部借用 XString*；不得释放）。
 * @details 等价于 `itemData_3(index, Qt::UserRole)`（Qt 缺省 role）。
 *          [2026-11-26 角色单源] **模型优先**（Qt `model->data(mi,
 *          Qt::UserRole)`，qcombobox.cpp:2273-2280）：外部模型直接提供的
 *          UserRole 也读得到；模型侧无值（未写过/模型不可写）回落本地副本
 *          m_itemData。
 * @param self 目标控件。
 * @param index 项索引。
 * @return 借用 XString*；未设置返回 NULL。模型命中时借用的是模型角色表里
 *         的对象（重设该角色后失效），未命中回落本地副本（寿命同组合框）。
 */
const XString* XComboBox_itemData(const XComboBox* self, int index);
/** @brief 读取项数据（UTF-8 借用）。 */
const char* XComboBox_itemData_2(const XComboBox* self, int index);
/** @brief 读取指定角色的项数据（XString 主版本；对标 QComboBox::itemData
 *         的 role 形参，qcombobox.h:130 / qcombobox.cpp:2273-2280）。
 * @details 读入口径（Qt：`model->data(model->index(index, modelColumn,
 *          root), role)`）按角色分四路：
 *          - **UserRole**：**模型优先**、本地副本回落（见单参 itemData
 *            注记；外部模型直接给的 UserRole 也读得到）；
 *          - **DisplayRole/EditRole**：返回条目文本，即
 *            `itemData(i, DisplayRole) == itemText(i)`（qcombobox.cpp:
 *            1435-1437 的 itemRole() 口径）；空文本项返回空 XString
 *            （非 NULL，等价 Qt 的空 QString）；
 *          - **DecorationRole**：**模型优先**（== Qt `model->data(mi,
 *            DecorationRole)`，qcombobox.cpp:1772-1780），模型无值回落
 *            本控件图标缓存（== `itemIcon(i)`）；返回图标**路径**（Qt 侧
 *            是 QIcon，本库按 §2 第 7 类窄化为路径）；未设图标返回 NULL
 *            （等价 Qt 空 QIcon）；
 *          - **其余角色**：查 XAbstractItemModel 的逐角色通道（未写过
 *            返回 NULL，等价 Qt 无效 QVariant）；坐标解析同
 *            setItemData_3（全量根 / 真实树根 / 越界坐标回退全量根）。
 *          越界索引 / 负 role / 无模型 ⇒ NULL（fail-closed，不崩）。
 * @param self 目标控件。
 * @param index 项索引（对标 Qt 的**已解析**行：根之下按镜像行计）。
 * @param role 角色编号（XItemDataRole；UserRole=256 起为用户角色）。
 * @return 借用 XString*；无该角色数据返回 NULL；禁止释放。模型命中时借用
 *         的是模型角色表里的对象（重设该角色后失效）。
 */
const XString* XComboBox_itemData_3(const XComboBox* self, int index,
                                    int role);
/** @brief 读取指定角色的项数据（UTF-8 借用；无数据返回 ""）。 */
const char* XComboBox_itemData_4(const XComboBox* self, int index, int role);
/** @brief 读取当前项数据（对标 QComboBox::currentData）。
 * @details 等价于 itemData(currentIndex())。
 * @param self 目标控件；传入 NULL 时返回 NULL。
 * @return 借用内部 XString 指针；未设置或当前项无效返回 NULL；
 *         禁止释放或修改。**模型优先** ⇒ UserRole 命中时借用的是模型
 *         角色表里的对象，重设该角色（setItemData）后指针即失效——需跨
 *         写保留请自行 XString_create_copy。
 */
const XString* XComboBox_currentData(const XComboBox* self);
/** @brief 按数据查找项（XString 主版本；对标 QComboBox::findData）。
 * @param self 目标控件。
 * @param data 借用 XString*；不能为 NULL。
 * @return 项索引；未命中 -1。
 */
int XComboBox_findData(const XComboBox* self, const XString* data);
/** @brief 按数据查找项（UTF-8 兼容重载）。 */
int XComboBox_findData_2(const XComboBox* self, const char* data);
/**
 * @brief      按 Qt::MatchFlags 查找数据所在项（对标
 *             QComboBox::findData(data, role, flags) 的 flags 维度）。
 * @details    role 恒为 UserRole（Qt 缺省），等价于
 *             `XComboBox_findData_4(self, data, XItemDataRole_UserRole,
 *             flags)`；保留本入口兼容既有调用面。匹配口径同
 *             XComboBox_findText_3（Qt 6.8 探针 +
 *             QAbstractItemModel::match 原文：MatchExactly 恒大小写敏感；
 *             Contains/StartsWith/EndsWith 缺省不敏感；正则做未锚定
 *             子串搜索、通配做 NonPath 整串匹配，缺省不敏感；无效模式
 *             fail-closed 返回 -1）。
 * @param      self 目标控件；NULL 返回 -1。
 * @param      data UTF-8 数据；NULL 或空串返回 -1。
 * @param      flags XComboBoxMatchFlag 位组合。
 * @return     首个命中项索引；未命中 -1。
 */
int XComboBox_findData_3(const XComboBox* self, const char* data,
                         unsigned flags);
/**
 * @brief      按指定角色 + Qt::MatchFlags 查找数据所在项（对标
 *             QComboBox::findData(data, role, flags)，qcombobox.cpp:
 *             1569-1577 `model->match(start, role, data, 1, flags)`）。
 * @details    逐项走 `itemData_3(index, role)`（模型角色表优先、本地副本
 *             回落），与 itemData/setItemData 的 role 维度同源；匹配口径
 *             与 findText_3/findData_3 共用 XComboMatchCtx（正则/通配一次
 *             编译，无效模式 fail-closed 返回 -1）。role 为负或数据缺失
 *             的条目跳过，不误命中。
 * @param      self 目标控件；NULL 返回 -1。
 * @param      data UTF-8 数据；NULL 或空串返回 -1。
 * @param      role XItemDataRole 角色编号（Qt::UserRole=256）。
 * @param      flags XComboBoxMatchFlag 位组合。
 * @return     首个命中项索引；未命中 -1。
 */
int XComboBox_findData_4(const XComboBox* self, const char* data, int role,
                         unsigned flags);
/**
 * @brief      设置补全器（对标 QComboBox::setCompleter；借用，不拥有）。
 * @details    对标 Qt 6.8（qcombobox.cpp:1950-1963）转发**内嵌行编辑**：
 *             等价 `lineEdit()->setCompleter(c)`，行编辑的输入控制随之
 *             驱动该补全器（前缀过滤/弹层/键导航由 XLineEdit 补全链路
 *             承载，见 XLineEdit_setCompleter）；同时连接补全器
 *             activated → 「置当前项 + 发射 activated/textActivated 对」
 *             （对标 QComboBoxPrivate::completerActivated），安装后补全
 *             弹层锚到组合框（Qt 末尾 c->setWidget(this) 同口径）。
 *             - 非可编辑/无行编辑：直接忽略（Qt qWarning 的静默等价）；
 *             - **不改补全器模型**（Qt setCompleter 不做 setModel；只有
 *               setEditable 创建的默认补全器才以 d->model 构造）；
 *             - activated(index) 优先映射完成列表行回源模型行，
 *               activated(text) 作文本回落并按补全器的 caseSensitivity
 *               匹配（对标 QComboBox::matchFlags / completerActivated）；
 *             - 替换/解除时摘除旧补全器的 activated 联动并清其对本组合
 *               框的关联位（借用卫生；连接不去重，先断后连）；
 *             - 安装非空补全器即置 completerMode（降级承载语义：无
 *               completer 时 completerMode 为内建前缀过滤弹层开关，
 *               见 setCompleterMode；completer 在装期间内建前缀过滤
 *               停用，避免双层弹层）。
 *             生存期：组合框不取得补全器所有权，调用方保证不悬空。
 * @param      self 目标控件。
 * @param      completer 补全器借用指针；可为 NULL（解除）。
 * @return     无返回值。
 */
void XComboBox_setCompleter(XComboBox* self, XCompleter* completer);
/** @brief 查询补全器（对标 QComboBox::completer：读内嵌行编辑；
 *         借用指针；未安装返回 NULL）。 */
XCompleter* XComboBox_completer(const XComboBox* self);
/**
 * @brief      设置前缀补全过滤开关（对标 QComboBox 可编辑内建 completer
 *             的 PopupCompletion 子集；本子集仅此一种补全模式）。
 * @details    可编辑模式下输入前缀时，下拉弹层自动按前缀过滤条目并
 *             高亮命中项（大小写不敏感，对标 QCompleter 默认
 *             CaseInsensitive）：Enter 采纳高亮补全并发射既有
 *             activated/textActivated；Esc 收起弹层且不改变编辑文本；
 *             Up/Down/PageUp/PageDown 在命中行间移动高亮。无匹配时不
 *             弹层（空列表同）。对非可编辑组合框仅保存开关，转为可编
 *             辑后生效；关闭开关时存活的补全弹层立即收起（不改文本）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      enable bool 开关：true 启用前缀补全过滤。
 * @return     无返回值。
 */
void XComboBox_setCompleterMode(XComboBox* self, bool enable);
/**
 * @brief      查询前缀补全过滤开关（对标 completer 存在性语义）。
 * @param      self 目标控件指针。
 * @return     已启用返回 true；self 为 NULL 或未启用返回 false。
 */
bool XComboBox_isCompleterMode(const XComboBox* self);
/** @brief 设置图标尺寸（对标 setIconSize 的方边简化）。
 * @details 尺寸参与渲染与几何（P3-56）：闭态/弹层按本尺寸解码绘制，
 *          sizeHint 计 iconSize+4 宽与 iconSize+2 最小高（Qt
 *          qcombobox.cpp:1685-1691 缓存失效同口径）；变更即重算尺寸。
 * @param self 目标控件。
 * @param size 方边像素（>0）。
 * @return 无返回值。
 */
void XComboBox_setIconSize(XComboBox* self, int size);
/** @brief 查询图标尺寸。 @param self 目标控件。 @return 方边像素。 */
int XComboBox_iconSize(const XComboBox* self);

/* ==================== 信号 ==================== */

void* XComboBox_activated_signal(XComboBox* self, int index);
/** @brief XCombo盒text激活 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_textActivated_signal(XComboBox* self, const char* text);
/** @brief XCombo盒highlighted 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_highlighted_signal(XComboBox* self, int index);
/** @brief XCombo盒textHighlighted 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_textHighlighted_signal(XComboBox* self, const char* text);
/** @brief XCombo盒current索引变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_currentIndexChanged_signal(XComboBox* self, int index);
/** @brief XCombo盒current文本变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_currentTextChanged_signal(XComboBox* self, const char* text);
/** @brief XCombo盒edit文本变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_editTextChanged_signal(XComboBox* self, const char* text);
/** @brief XCombo盒popupShown 信号地址（发射经 XObject_emitSignal）。
 * @note  X 扩展信号：Qt 6.8 QComboBox 信号表只有 7 个
 *        （editTextChanged/activated/textActivated/highlighted/
 *        textHighlighted/currentIndexChanged/currentTextChanged，
 *        qcombobox.h:170-177），无 popupShown/popupHidden。本库保留它们
 *        作弹层显隐的内部诊断扩展——仓库既有测试依赖
 *        （Test/XGuiDemo/xgui_demo_apitest_input.c:468/470 连接、
 *        :2441-2445 断言），故不按「Qt 无对应」删除。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_popupShown_signal(XComboBox* self);
/** @brief XCombo盒popupHidden 信号地址（发射经 XObject_emitSignal）。
 * @note  X 扩展信号（Qt 无对应），见 popupShown 注记。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XComboBox_popupHidden_signal(XComboBox* self);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON */

#endif /* XGUI_ON */

#endif /* XCOMBOBOX_H */
