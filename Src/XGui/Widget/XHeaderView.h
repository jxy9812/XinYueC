/**
 * @file       XHeaderView.h
 * @brief      XHeaderView 表头视图（对标 Qt 6.8 QHeaderView）。
 * @details    管理水平（列）或垂直（行）表头区间的尺寸布局；表头文本由
 *             关联模型（XAbstractItemModel）提供。表头带由 XTableView/
 *             XTableWidget 自绘（表头子件被隐藏）；[§B3 2026-11-15] 本类
 *             另覆写 PaintEvent 按视觉序逐段调用 paintSection_base 虚槽，
 *             使**独立摆放**的 XHeaderView 也可见（对标 Qt
 *             QHeaderView::paintEvent/paintSection）。派生表头可覆写
 *             PaintSection / SectionSizeFromContents 两虚槽自绘/自测内容。
 *             几何：count/sectionSize/sectionPosition/sectionViewportPosition。
 * @note       模块总开关 XTABLEWIDGET_ON；XHeaderView 为 XWidget 派生。
 * @note       视口归属：Qt 中表头视口（viewport）由 QAbstractScrollArea
 *             基类承载；本项目表头渲染由 XTableView 统一完成，本类不持有
 *             视口，视口相关接口以 @note 收敛（见 sectionViewportPosition
 *             与 offset——K-64 2026-11-15 起 offset **参与**位置计算：
 *             sectionViewportPosition = sectionPosition − offset，两坐标系
 *             不再恒等，仅在 offset 缺省 0 时重合）；viewport()
 *             查询（XHeaderView_viewport）收敛为返回自身。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XHEADERVIEW_H
#define XHEADERVIEW_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XAlignment.h"
#if XByteArray_ON
#include "XByteArray.h"
#endif

#if XWIDGET_ON && XTABLEWIDGET_ON
/* 选择模型（借用指针 API）：Qt 中 QHeaderView 继承 QAbstractItemView 自带
 * selectionModel；本类为 XWidget 派生故以借用字段承载。按约束放在特性
 * 开关内 include，避免 XTABLEWIDGET_ON=0 的构建被无谓拉入 item-model 依赖。 */
#include "XItemSelectionModel.h"

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XHeaderView)
/** @brief 绘制单个表头段的虚槽（对标 QHeaderView::paintSection，
 *         qheaderview.cpp:2958-2982；派生类可覆写以自绘某段）。
 *  @note  公开入口为 XHeaderView_paintSection_base（_base 契约：函数体
 *         自身做空/虚表守卫 + 一次 XClassGetVirtualFunc 查槽分派），
 *         本枚举只登记槽位；默认实现落在 VXHeaderView_paintSection。 */
XCLASS_DEFINE_ENUM(XHeaderView, PaintSection) =
    XCLASS_VTABLE_GET_SIZE(XWidget),
/** @brief 按段内容测算尺寸的虚槽（对标
 *         QHeaderView::sectionSizeFromContents，qheaderview.cpp:2995-3020；
 *         派生类可覆写以接入模型内容/装饰/排序指示器）。
 *  @note  公开入口为 XHeaderView_sectionSizeFromContents_base。 */
XCLASS_DEFINE_ENUM(XHeaderView, SectionSizeFromContents),
/** @brief 设置模型的虚槽（对标 QAbstractItemView::setModel 虚函数
 *         qabstractitemview.h:97 / QHeaderView::setModel override
 *         qheaderview.h:51）。**尾部追加**（第六波 HEADER lane）：旧版
 *         XHeaderView_setModel 是普通 C 函数，派生表头无法经框架分派覆写；
 *         现按 _base 契约登记槽位——公开入口 XHeaderView_setModel 为
 *         XHeaderView_setModel_base 的薄封装，默认实现落在
 *         VXHeaderView_setModel，派生类 XVTABLE_OVERLOAD_DEFAULT 本槽即可。 */
XCLASS_DEFINE_ENUM(XHeaderView, SetModel),
/** @brief 布局拍的虚槽（对标 QAbstractItemView::doItemsLayout 虚函数
 *         qabstractitemview.h:207 / QHeaderView::doItemsLayout override
 *         qheaderview.h:134；实现 qheaderview.cpp:1665-1669 =
 *         initializeSections + 基类布局）。**尾部追加**：公开入口
 *         XHeaderView_doItemsLayout 为 XHeaderView_doItemsLayout_base 的
 *         薄封装，默认实现 VXHeaderView_doItemsLayout 复用原函数体。 */
XCLASS_DEFINE_ENUM(XHeaderView, DoItemsLayout),
XCLASS_DEFINE_END(XHeaderView)

/** @brief 表头视图对象；m_base 必须是第一个成员（嵌 XWidget）。 */
typedef struct XHeaderView
{
    XWidget   m_base;      /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    XVector*  m_sections;  /**< 区间尺寸表（int；**按逻辑段号**索引，对象拥有）。 */
    XVector*  m_hidden;    /**< 区间隐藏表（bool；与 m_sections 平行等长；对象拥有）。 */
    XVector*  m_sectionModes; /**< 单段调整模式表（int；-1=跟随全局模式；与 m_sections 平行等长；对象拥有）。 */
    XVector*  m_visualToLogical; /**< 视觉序 → 逻辑段号映射（int；对象拥有）。
                                  *   对标 Qt QHeaderViewPrivate::logicalIndices：
                                  *   未发生移动时为空表（visualIndex 恒等返回）；
                                  *   首次 moveSection/swapSections 时建表并维护。
                                  *   尺寸/隐藏/模式表始终按**逻辑**段号存放——
                                  *   移动只改本映射，尺寸随逻辑段走（Qt 实测：
                                  *   moveSection 后 sectionSize(logical) 不变）。 */
    void*     m_model;     /**< 关联模型不透明承载指针（借用；表头不拥有、不依赖）。 */
    /* ---- 4 字节组 ---- */
    int       m_count;     /**< 区间数。 */
    int       m_hiddenCount; /**< 隐藏区间数（≤ m_count）。 */
    int       m_minimumSectionSize; /**< 最小区间尺寸存储值；**-1 = 未显式设置**（Qt
                                         *   QHeaderViewPrivate 构造初值 minimumSectionSize(-1)，
                                         *   qheaderview_p.h:68），getter 落字体度量口径；显式值
                                         *   经 setMinimumSectionSize 落库，可被抬到 1048575。 */
    int       m_maximumSectionSize; /**< 最大区间尺寸（默认 1048575；对标 maximumSectionSize）。 */
    int       m_offset;    /**< 表头滚动偏移（像素；K-64 2026-11-15 接入：参与 sectionViewportPosition/visualIndexAt/resizeHandleSectionAt 位置计算，见 .c）。 */
    int       m_defaultAlignment;   /**< 缺省文本对齐（XAlignment 位标志组合）。 */
    /* ---- 2 字节组 ---- */
    int16_t   m_defaultSize; /**< 默认区间尺寸（缺省按方向：水平 100 / 垂直 30，
                              *   Qt 6.8.0 实测 defaultSectionSize）。 */
    int16_t   m_sectionMovedFrom; /**< moveSection 记录（预留；-1=无）。 */
    int16_t   m_sortIndicatorSection; /**< 排序指示器区间（-1 无）。 */
    int32_t   m_resizeContentsPrecision; /**< ResizeToContents 测算精度（默认 1000；
                                          *   -1=全部、0=仅可见区、>0=参与测算的段数上限；
                                          *   对标 Qt resizeContentsPrecision（int，可为 -1）。
                                          *   2026-11-18 B10 由 uint16_t 拓宽为 int32_t：
                                          *   旧 uint16_t 把 -1 截断成 65535，导致「全部」
                                          *   语义丢失；此处为真消费该值（尺寸测算采样上限）。 */
    /* ---- 1 字节组 ---- */
    uint8_t   m_orientation; /**< 方向（0=水平列头，1=垂直行头；init 钳位 0/1）。 */
    uint8_t   m_sortIndicatorOrder;   /**< 排序方向（0=升序，1=降序）。 */
    uint8_t   m_resizeMode;         /**< 全局调整模式（XHeaderViewResizeMode；默认 Interactive）。 */
    uint8_t   m_sectionsMovedFlag;  /**< 是否发生过段移动（对标 Qt 6.8
                                     *   QHeaderView::sectionsMoved 的
                                     *   `!visualIndices.isEmpty()`；首次
                                     *   moveSection/swapSections 置 1，此后
                                     *   恒真）。 */
    /* ---- 位域组（8 个布尔打包 1 字节） ---- */
    uint8_t   m_stretchLast : 1; /**< 末尾拉伸（默认 false）。 */
    uint8_t   m_sectionsClickable : 1; /**< 区间可点击（对标 sectionsClickable）。 */
    uint8_t   m_sectionsMovable : 1;   /**< 区间可拖动（对标 sectionsMovable）。 */
    uint8_t   m_sortIndicatorShown : 1; /**< 排序指示器可见（默认 false）。 */
    uint8_t   m_sortIndicatorClearable : 1; /**< 排序指示器可点击清除（对标 sortIndicatorClearable；缺省 false）。 */
    uint8_t   m_firstSectionMovable : 1; /**< 首段可动状态（实际生效还需 m_sectionsMovable）。 */
    uint8_t   m_highlightSections : 1;  /**< 选中段高亮开关（默认 false）。 */
    uint8_t   m_cascadingResizes : 1;   /**< 级联调整开关（默认 false；级联行为未接）。 */
    /* ---- 双击段跟踪（2026-11-09 接入 sectionDoubleClicked）---- */
    int32_t   m_lastDblSection;   /**< 上次按压的段号（-1=无）。 */
    int32_t   m_lastEnteredSection; /**< 上次悬停进入的段号（-1=无）。 */
    uint64_t  m_lastDblPressMs;   /**< 上次按压时刻（单调毫秒；0=无）。 */
    /* ---- 双击发射跟踪（2026-11-10）----
     * [为什么] 应用侧（HSF 表格）用 sectionDoubleClicked 驱动三态排序，
     * 而释放处理器里还有"同段点击翻转指示器"的单击口径——一个双击周期
     * 里 DBL 排序(降)后紧跟着 RELEASE 翻转(升) ⇒ 指示器与页面排序态错位。
     * 发射 sectionDoubleClicked 时盖章，释放处理器在窗口内同段不再翻转。 */
    uint64_t  m_lastDblEmitMs;    /**< 上次发射 sectionDoubleClicked 时刻（0=无）。 */
    int32_t   m_lastDblEmitSection; /**< 上次发射双击的段号（-1=无）。 */
    /* ---- stretchLastSection 引擎态（2026-11-14 K-73；**尾部追加**）----
     * 对标 Qt QHeaderViewPrivate 的 lastSectionSize / lastSectionLogicalIdx
     * 快照（qheaderview.cpp:3480-3498 restoreSizeOnPrevLastSection/
     * setNewLastSection）与视口可用长。可用长由宿主视图经
     * XHeaderView_setStretchViewportLength（XHeaderView_Protected.h，
     * 框架内部入口）推送——Qt 中 QHeaderView 自持 QAbstractScrollArea
     * 视口（qheaderview.cpp:2817-2827 Resize 事件即重排）；本表头为
     * 隐藏子件、视口在表格侧，故以推送承载同一事实。 */
    int32_t   m_lastSectionSize;    /**< 末段快照宽（qheaderview.cpp:3495；-1=无）。 */
    int32_t   m_lastSectionLogical; /**< 末段逻辑号（qheaderview.cpp:3494；-1=无）。 */
    int32_t   m_stretchViewportLen; /**< 视图推送的内容区可用长（-1=未推送；引擎不跑）。 */
    /* ---- offset 联动 / sectionSizeFromContents 承载（2026-11-15 §B3；**尾部追加**）----
     * Qt 的 QHeaderView 经 QAbstractScrollArea 基类自持视口，offset 与
     * sectionViewportPosition / setOffsetToLastSection 都按 viewport 宽算
     * （qheaderview.cpp:401-421/:446-452/:645-656）；本表头为隐藏子件，
     * 视口宽由宿主经 XHeaderView_Protected.h 入口推送，<0=未推送：
     *  - setOffsetToLastSection 取 length − max(0, 视口宽)，旧口径按 0 退化；
     *  - visualIndexAt 把 position 先加 offset 再反查（Qt :563-571），
     *    未推送视口时仍按无滚动/无偏移的旧语义，不破既有回归锁。
     * m_offsetViewportLen 与 m_stretchViewportLen 是同一「内容区可用长」
     * 事实的两个用途：stretch 引擎只消费 stretchLast 分支；offset 分支
     * 消费它做视口宽。两者由同一推送入口落地（见 .c 引擎块）。 */
    int32_t   m_offsetViewportLen; /**< 视图推送的视口宽（像素；-1=未推送；offset 联动用）。 */
    /* ---- K-74 级联调整快照（§B3 2026-11-15；**尾部追加**）----
     * 对标 QHeaderViewPrivate::cascadingSectionSize
     * （qheaderview_p.h:246，视觉序号 → 被级联收缩前的原宽）。按**视觉
     * 序号**索引的 int 表：-1=该段无快照（未被级联收缩过），>=0=原宽。
     * 交互式分隔线拖拽开启 cascadingSectionResizes 时，拉大某段会把后续
     * 可见 Interactive 段逐一压到 minimumSectionSize，此处记下压前的原宽，
     * 供反向拖回时按 Qt :3747-3763/:3790-3803 的「restore old section
     * sizes」回路归还。对象拥有（deinit 释放、copy 深拷贝、move 转移），
     * 长度按需增长（懒同步到 m_count）。放在结构体末尾避免位置初值串位。 */
    XVector*  m_cascadingSizes; /**< 级联快照表（int；按视觉序号；对象拥有）。 */
    /* ---- 选择模型借用指针（2026-11-23 §B25 高亮消费收口；**尾部追加**）----
     * 对标 Qt：QHeaderView 继承 QAbstractItemView，paintSection 经
     * initStyleOptionForIndex 读**自身** selectionModel() 的
     * sectionIntersectsSelection/isSectionSelected（qheaderview.cpp:
     * 2860-2878/:3439-3442）。本框架表头是 XWidget 派生（不继承视图），
     * 故以借用指针承载同一事实：由宿主视图在
     * XTableView::setSelectionModel/init 时下发（qtableview.cpp:
     * 1318-1329 的 `header->setSelectionModel(selectionModel)`）。
     * 表头不拥有、不释放；NULL（独立摆放表头）= Qt 无选择模型口径
     * ⇒ 不补 State_On/State_Sunken。 */
    XItemSelectionModel* m_selectionModel; /**< 借用选择模型（不拥有；可为 NULL）。 */
    /* ---- 视口长来源标记（2026-11-23 C6；**尾部追加**）----
     * 0 = 尚无宿主推送 ⇒ 独立表头在 resize 时以自身宽作池可用长
     *     （等价 Qt QHeaderView 自持视口、Resize→resizeSections）；
     * 1 = 宿主已推送真实可用长（XTableView/XTableWidget 扣行号列后的
     *     视口宽）⇒ resize 事件不再用自身宽覆盖。
     * 拷贝件不继承（运行期事实）、移动件随引擎态转移。 */
    uint8_t   m_viewportLenFromHost; /**< 视口长是否来自宿主推送（0/1）。 */
    /* ---- restoreState 静默闸（HV5 2026-12-08；**尾部追加**）----
     * 对标 XItemSelectionModel 的 m_quiet 批量迁移闸：restoreState 应用期
     * 置位，抑制由几何变化触发的自动钳制/重排（xhv_stretchMaybe、
     * xhv_resizeContentsSections、setMinimumSectionSize 的抬升循环）——
     * Qt QHeaderViewPrivate::read 全程**直写**字段与 sectionItems、中途
     * 不触发 resizeSections（qheaderview.cpp:4150-4176），其 stretchLast
     * 的补重排在 read 尾部显式做（:4204-4209 doDelayedResizeSections）。
     * restore 返回前清零 ⇒ restore 完成后才允许正常钳制。 */
    uint8_t   m_stateRestoring; /**< restoreState 应用期静默闸（0/1）。 */
} XHeaderView;

/** @brief 排序方向（对标 Qt::SortOrder，数值一致）。 */
typedef enum XHeaderViewSortOrder
{
    XHeaderViewSortOrder_Ascending = 0,  /**< 升序。 */
    XHeaderViewSortOrder_Descending = 1  /**< 降序。 */
} XHeaderViewSortOrder;

/** @brief 区间调整模式（对标 QHeaderView::ResizeMode，数值逐项一致：
 *         Interactive=0、Stretch=1、Fixed=2、ResizeToContents=3；
 *         qheaderview.h:38-45，`Custom = Fixed`）。 */
typedef enum XHeaderViewResizeMode
{
    XHeaderViewResizeMode_Interactive = 0,      /**< 用户可交互调整（缺省）。 */
    XHeaderViewResizeMode_Stretch = 1,          /**< 随可用空间自动拉伸均分。 */
    XHeaderViewResizeMode_Fixed = 2,            /**< 固定尺寸，用户不可调整
                                                     （对标 Qt `Custom = Fixed`）。 */
    XHeaderViewResizeMode_ResizeToContents = 3  /**< 按内容自适应
                                                     （resizeSections 批量路径
                                                     逐段按内容测算应用，
                                                     2026-11-18 接通）。 */
} XHeaderViewResizeMode;

/* ==================== 生命周期 ==================== */

XVtable* XHeaderView_class_init(void);
/** @brief 初始化表头。
 * @param self 目标表头；不可为 NULL。
 * @param parent 父控件借用指针；可为 NULL。
 * @param flags 窗口标志。
 * @param orientation 方向（0=水平，1=垂直）。
 * @return 无返回值。
 */
void XHeaderView_init(XHeaderView* self, XWidget* parent, XWidgetFlags flags,
                      int orientation);
/** @brief 使用指定内存类型创建表头。
 * @param memory 内存类型。
 * @param parent 父控件借用指针。
 * @param flags 窗口标志。
 * @param orientation 方向（0=水平，1=垂直）。
 * @return 新建对象；失败 NULL。
 */
XHeaderView* XHeaderView_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags, int orientation);
#define XHeaderView_create(parent, flags, orientation) \
    XHeaderView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags), \
                          (orientation))

/* ==================== 几何 ==================== */

/** @brief 查询方向。 @param self 目标表头。 @return 0=水平，1=垂直。 */
int XHeaderView_orientation(const XHeaderView* self);
/** @brief 查询区间数。 @param self 目标表头。 @return 区间数。 */
int XHeaderView_count(const XHeaderView* self);
/** @brief 设置区间数（新增用默认尺寸；缩小编排尾部）。
 * @param self 目标表头。
 * @param count 区间数（>=0）。
 * @return 无返回值。
 * @note 段数实际变化时发射 sectionCountChanged 与 geometriesChanged。
 */
void XHeaderView_setCount(XHeaderView* self, int count);
/** @brief 读取区间尺寸。
 * @param self 目标表头。
 * @param section 区间号。
 * @return 区间尺寸（像素）；隐藏区间与**越界区间**均返回 0（对齐
 *         QHeaderView::sectionSize：`if (isSectionHidden(...)) return 0;`
 *         `if (logicalIndex < 0 || logicalIndex >= count()) return 0;`，
 *         qheaderview.cpp:600-614；本机 Qt 6.8.0 实测 sectionSize(9)==0。
 *         旧实现对越界段回落 defaultSectionSize，gap 156 已修）。
 */
int XHeaderView_sectionSize(const XHeaderView* self, int section);
/**
 * @brief 调整区间尺寸（对标 QHeaderView::resizeSection；程序化调整入口）。
 *
 *        @note 与 setSectionSize 的分工：resizeSection 预先按
 *        minimumSectionSize/maximumSectionSize 钳制目标尺寸（Qt 亦同），
 *        随后转发 setSectionSize，由后者发射 sectionResized 与
 *        geometriesChanged。对齐 Qt 6.8 resizeSection（qheaderview.cpp:
 *        822-830）：size < 0 与 size > 1048575 拒绝；**size == 0 原样存储**
 *        （Qt 文档建议改用 hideSection，但不拒绝；本机实测
 *        resizeSection(0,0) ⇒ sectionSize()==0、sectionPosition(1)==0），
 *        仅 size > 0 才钳制到 [min,max]。隐藏段写尺寸表项，show 后恢复。
 *        Qt 中 Stretch 模式触发的重分配与级联调整未接入（同 setSectionSize
 *        的简化说明）。
 *
 * @param self 目标表头。
 * @param logicalIndex 区间号（越界忽略）。
 * @param size 尺寸（像素；<0 或 >1048575 忽略；>0 先钳制到 [min,max]；0 原样存储）。
 * @return 无返回值。
 */
void XHeaderView_resizeSection(XHeaderView* self, int logicalIndex, int size);
/**
 * @brief 直接设置区间尺寸（Qt setSectionSize 同名语义，不做 min/max 钳制）。
 *
 *        @note 与 resizeSection 的分工见上条注释：resizeSection 先按
 *        minimumSectionSize/maximumSectionSize 钳制再转发到本函数，本函数
 *        只做越界/负值防护并改写尺寸表项（0 合法）。
 *
 * @param self 目标表头。
 * @param section 区间号（越界忽略）。
 * @param size 尺寸（像素；<0 忽略；0 允许）。
 * @return 无返回值。
 */
void XHeaderView_setSectionSize(XHeaderView* self, int section, int size);
/** @brief 查询默认区间尺寸。 @param self 目标表头。 @return 默认尺寸。 */
int XHeaderView_defaultSectionSize(const XHeaderView* self);
/** @brief 设置默认区间尺寸。 @param self 目标表头。 @param size 尺寸（像素）。 */
void XHeaderView_setDefaultSectionSize(XHeaderView* self, int size);
/**
 * @brief 恢复默认区间尺寸缺省值（对标 QHeaderView::resetDefaultSectionSize）。
 *
 *        @note Qt 恢复为样式/字体测算的缺省值；本库按**方向**取 Qt 6.8.0
 *        实测常量（水平 100 / 垂直 30，见 XHEADERVIEW_DEFAULT_SECTION_SIZE_H/V），
 *        本函数将 defaultSectionSize 复位为该值。已有段尺寸不受影响。
 *
 * @param self 目标表头；NULL 忽略。
 * @return 无返回值。
 */
void XHeaderView_resetDefaultSectionSize(XHeaderView* self);
/** @brief 查询区间起始位置（对标 sectionPosition）。
 * @param self 目标表头。
 * @param section 区间号。
 * @return 起始坐标（像素）；段号无效/越界返回 -1。**隐藏段返回累加
 *         起始位**（2026-12-10 订正，对齐 Qt 6.8 实现：qheaderview.cpp
 *         :625-635 仅 visualIndex==-1 才返回 -1，隐藏段经
 *         headerSectionPosition :3915-3923 取逐段累加的起始位——隐藏段
 *         size=0 计入累加基；其文档注释 :616-617「or -1 if the section
 *         is hidden」与实现不符，按实现口径。Qt 自家用例
 *         task248050_hideRow 实证 hideSection(1) 后
 *         sectionPosition(2)==17）。
 */
int XHeaderView_sectionPosition(const XHeaderView* self, int section);
/**
 * @brief 查询区间在视口中的像素位置（对标 QHeaderView::sectionViewportPosition）。
 *
 *        @note [K-64 2026-11-15 接线] 对齐 Qt 6.8
 *        sectionViewportPosition（qheaderview.cpp:645-657）：
 *        `sectionPosition(logicalIndex) − offset()`；offset 现在经
 *        setOffset / setOffsetToSectionPosition / setOffsetToLastSection
 *        参与位置计算（旧口径「offset 仅存储、恒等返回」已作废）。
 *        越界（logicalIndex >= count）返回 -1；sectionPosition 为负
 *        （无效段号 -1）时原样回传（Qt :651-652 分支；隐藏段
 *        2026-12-10 起返回累加起始位，不再落该分支）。
 *
 * @param self 目标表头。
 * @param section 区间号。
 * @return 起始坐标（像素）；越界/无效段号返回 -1（隐藏段返回累加
 *         起始位 − offset）。
 */
int XHeaderView_sectionViewportPosition(const XHeaderView* self, int section);
/** @brief 末尾拉伸开关。
 * @param self 目标表头。
 * @param stretch true 拉伸。
 * @return 无返回值。
 */
void XHeaderView_setStretchLastSection(XHeaderView* self, bool stretch);
/** @brief 查询末尾拉伸开关（对标 QHeaderView::stretchLastSection，qheaderview.h:116）。 @param self 目标表头。 @return 拉伸返回 true。
 *  @note  is 前缀别名 isStretchLastSection 已删（2026-11-13 P2-40）：
 *         Qt 6.8 该属性读取器名就是 stretchLastSection()，别名无存在必要。 */
bool XHeaderView_stretchLastSection(const XHeaderView* self);

/* ==================== 段管理（对标 QHeaderView 段族） ==================== */

/**
 * @brief 设置区间隐藏状态（对标 QHeaderView::setSectionHidden）。
 *
 *        @note Qt 中 setSectionHidden 为原始入口，hideSection/showSection
 *        是其便捷内联封装；本实现相反——本函数转发 hideSection(true) 或
 *        showSection(false)，信号发射语义与二者完全一致。
 *
 * @param self 目标表头。
 * @param section 区间号（越界忽略）。
 * @param hide true 隐藏，false 显示。
 * @return 无返回值。
 */
void XHeaderView_setSectionHidden(XHeaderView* self, int section, bool hide);
/** @brief 隐藏区间（对标 hideSection；状态实际变化时发射 geometriesChanged）。 @param self 目标表头。 @param section 区间号（越界忽略）。 @return 无返回值。 */
void XHeaderView_hideSection(XHeaderView* self, int section);
/** @brief 显示区间（对标 showSection；状态实际变化时发射 geometriesChanged）。 @param self 目标表头。 @param section 区间号（越界忽略）。 @return 无返回值。 */
void XHeaderView_showSection(XHeaderView* self, int section);
/** @brief 查询区间是否隐藏（对标 isSectionHidden）。 @param self 目标表头。 @param section 区间号。 @return 隐藏返回 true；越界返回 false。 */
bool XHeaderView_isSectionHidden(const XHeaderView* self, int section);
/** @brief 查询隐藏区间数（对标 hiddenSectionCount）。 @param self 目标表头。 @return 隐藏数。 */
int XHeaderView_hiddenSectionCount(const XHeaderView* self);
/** @brief 设置区间可点击（对标 setSectionsClickable）。 @param self 目标表头。 @param clickable true 可点击。 @return 无返回值。 */
void XHeaderView_setSectionsClickable(XHeaderView* self, bool clickable);
/** @brief 查询区间可点击（对标 sectionsClickable）。 @param self 目标表头。 @return 可点击返回 true。 */
bool XHeaderView_sectionsClickable(const XHeaderView* self);
/** @brief 设置区间可拖动（对标 setSectionsMovable）。 @param self 目标表头。 @param movable true 可拖动。 @return 无返回值。 */
void XHeaderView_setSectionsMovable(XHeaderView* self, bool movable);
/** @brief 查询区间可拖动（对标 sectionsMovable）。 @param self 目标表头。 @return 可拖动返回 true。 */
bool XHeaderView_sectionsMovable(const XHeaderView* self);
/**
 * @brief 移动区间（对标 moveSection；**参数为视觉序号**）。
 * @param self 目标表头。
 * @param from 源**视觉**序号。
 * @param to 目标**视觉**序号。
 * @return 无返回值。
 * @note 对齐 Qt 6.8 moveSection（qheaderview.cpp:699-759，文档
 *       "Moves the section at visual index from to occupy visual index to"）：
 *       尺寸/隐藏/模式始终按**逻辑**段号存放，移动只改视觉序映射
 *       （m_visualToLogical）——移动后 sectionSize(logical) 不变
 *       （本机 Qt 实测）；实际移动时发射
 *       sectionMoved(该段逻辑号, from, to) 与 geometriesChanged。
 */
void XHeaderView_moveSection(XHeaderView* self, int from, int to);
/**
 * @brief 交换两个区间（对标 swapSections；**参数为视觉序号**）。
 * @param self 目标表头。
 * @param first 视觉序号。
 * @param second 视觉序号。
 * @return 无返回值。
 * @note 对齐 Qt 6.8 swapSections（qheaderview.cpp:761-807）：按视觉槽互换，
 *       发射两次 sectionMoved——(交换前 first 槽的逻辑号, first, second)
 *       与 (交换前 second 槽的逻辑号, second, first)，再加 geometriesChanged
 *       （本机 Qt 实测：映射 [1,2,0] 上 swap(0,1) ⇒ 载荷 (1,0,1)/(2,1,0)）。
 */
void XHeaderView_swapSections(XHeaderView* self, int first, int second);
/** @brief 设置排序指示器（对标 setSortIndicator；发射 sortIndicatorChanged）。
 * @param self 目标表头。 @param section 区间号。 @param order 排序方向。 @return 无返回值。 */
void XHeaderView_setSortIndicator(XHeaderView* self, int section, int order);
/** @brief 查询排序指示器区间（对标 sortIndicatorSection）。 @param self 目标表头。 @return 区间号（-1 无）。 */
int XHeaderView_sortIndicatorSection(const XHeaderView* self);
/** @brief 查询排序方向（对标 sortIndicatorOrder）。 @param self 目标表头。 @return 排序方向。 */
int XHeaderView_sortIndicatorOrder(const XHeaderView* self);
/** @brief 设置排序指示器可见（对标 setSortIndicatorShown）。 @param self 目标表头。 @param shown true 显示。 @return 无返回值。 */
void XHeaderView_setSortIndicatorShown(XHeaderView* self, bool shown);
/** @brief 查询排序指示器可见（对标 isSortIndicatorShown）。 @param self 目标表头。 @return 显示返回 true。 */
bool XHeaderView_isSortIndicatorShown(const XHeaderView* self);
/**
 * @brief 设置排序指示器可点击清除（对标 setSortIndicatorClearable；Qt 6.1 起）。
 *
 *        @note [2026-11-18 接通清除交互] 开启后表头点击链按 Qt
 *        QHeaderViewPrivate::flipSortIndicator（qheaderview.cpp:3707-3727）
 *        推进：点击同段时，若当前排序方向 == 该段缺省序（模型
 *        InitialSortOrderRole；本库模型无该 role ⇒ Qt 回落升序）⇒ 翻转，
 *        否则**清除指示器**（区间置 -1、方向回升序，经 setSortIndicator
 *        发射 sortIndicatorChanged(-1, AscendingOrder)）；关闭时同段点击
 *        一律翻转（旧行为）。状态实际变化时发射
 *        sortIndicatorClearableChanged（对标 Qt NOTIFY 语义）。
 *
 * @param self 目标表头。 @param clearable true 允许点击清除。 @return 无返回值。
 */
void XHeaderView_setSortIndicatorClearable(XHeaderView* self, bool clearable);
/** @brief 查询排序指示器可点击清除（对标 isSortIndicatorClearable；缺省 false）。 @param self 目标表头。 @return 可清除返回 true。 */
bool XHeaderView_isSortIndicatorClearable(const XHeaderView* self);

/* ==================== 尺寸上下限/模式与状态（对标 QHeaderView min/max/resizeMode 族） ==================== */

/**
 * @brief 设置最大区间尺寸（对标 setMaximumSectionSize）。
 *
 *        @note 设置时对超出上限的既有段立即钳制（Qt 亦同；差异点：
 *        Qt 跳过隐藏段，本实现统一钳制全部段，保证 show 后仍合规）。
 *        传入 -1 表示重置为硬上限 1048575（Qt 语义）。
 *
 * @param self 目标表头。
 * @param size 最大尺寸（像素；-1 重置为上限；其余 <0 或超上限值忽略）。
 * @return 无返回值。
 */
void XHeaderView_setMaximumSectionSize(XHeaderView* self, int size);
/** @brief 查询最大区间尺寸（对标 maximumSectionSize）。 @param self 目标表头。 @return 最大尺寸（像素；缺省 1048575）。 */
int XHeaderView_maximumSectionSize(const XHeaderView* self);
/**
 * @brief 设置最小区间尺寸（对标 setMinimumSectionSize；Qt 6.8
 *        qheaderview.cpp:1561-1585）。
 *
 *        @note **-1 合法**：语义为「回到字体度量口径」（存储哨兵 -1，
 *        getter 落度量计算；Qt 文档「If the minimum section size is set
 *        to -1, QHeaderView will use the font metrics size」）；小于 -1
 *        与超上限忽略。新值**大于已存储下限**（Qt :1567 比较存储原值：
 *        哨兵 -1 时任何非负新值都满足）时检查既有段：
 *        `hasAutoResizeSections`（全局或任一段单段模式为
 *        Stretch/ResizeToContents，或 stretchLastSection 为真；
 *        qheaderview_p.h:164-166）为真 ⇒ 同步重排（等价 Qt
 *        doDelayedResizeSections → `resizeSections(Interactive, false)`
 *        的 useGlobalMode=false 口径：全局 Stretch 走全局池，其余逐段按
 *        自身模式——ResizeToContents 按内容重设、Stretch/末段交末段池引擎；
 *        本库收敛为同步调用）；否则逐**可见**段（**视觉序**遍历、逻辑段
 *        落值）把不足下限的段经 resizeSection 抬到新下限（发
 *        sectionResized；隐藏段跳过，Qt :1571-1585 同款）。
 *
 * @param self 目标表头。
 * @param size 最小尺寸（像素；-1 复位度量口径；< -1 或超上限忽略）。
 * @return 无返回值。
 */
void XHeaderView_setMinimumSectionSize(XHeaderView* self, int size);
/** @brief 查询最小区间尺寸（对标 minimumSectionSize；qheaderview.cpp:1549-1559）。
 *  @param self 目标表头。
 *  @return 最小尺寸（像素）。未显式设置（存储哨兵 -1）时按**当前控件字体**
 *          度量计算：margin = 2 × PM_HeaderMargin；水平 = maxWidth +
 *          margin、垂直 = height + margin——字体变化（字号/家族）结果随之
 *          变化，同 Qt 口径。水平支的 maxWidth 自 2026-11-26 起走
 *          `XPainter_maxCharAdvance`（Qt `QFontMetrics::maxWidth()` 的引擎
 *          通道：FT `face->size->metrics.max_advance`，即 hhea
 *          advanceWidthMax 缩放值；旧「ASCII/CJK 样本近似」在捆绑 3em 字体
 *          上小 3 倍，已删除。实测口径见 XPainter.h / XFontFt.h 头注）。 */
int XHeaderView_minimumSectionSize(const XHeaderView* self);
/**
 * @brief 设置全局区间调整模式（对标 setSectionResizeMode 全局重载）。
 *
 *        @note 对标 Qt 6.8：该重载设置全局模式后，当模式为 Stretch 或
 *        ResizeToContents（hasAutoResizeSections）时调度
 *        doDelayedResizeSections（等效 resizeSections(mode)）；本实现
 *        收敛为同步调用 resizeSections(mode)——Stretch 模式以当前
 *        length 充当可用空间在可见段间均分、ResizeToContents 逐段按
 *        内容测算应用（发射点见 resizeSections @note），其余模式内部
 *        仅调度全量重绘。
 *        @note 对标 Qt setGlobalHeaderResizeMode：全局模式会覆写全部段
 *        的单段模式；本实现以清除全部单段覆写（复位为跟随全局）达成
 *        等价语义。
 *
 * @param self 目标表头。
 * @param mode 调整模式（XHeaderViewResizeMode 取值；越界值忽略）。
 * @return 无返回值。
 */
void XHeaderView_setSectionResizeMode(XHeaderView* self, int mode);
/** @brief 查询全局区间调整模式（对标 sectionResizeMode 全局语义）。 @param self 目标表头。 @return 调整模式（缺省 Interactive）。 */
int XHeaderView_sectionResizeMode(const XHeaderView* self);
/**
 * @brief 按给定模式批量重设全部区间尺寸（对标 QHeaderView::resizeSections）。
 *
 *        @note [2026-11-15 §B3] Stretch 模式对齐 Qt
 *        QHeaderViewPrivate::resizeSections 的全局 Stretch 池口径
 *        （qheaderview.cpp:3529 函数体，池计算 :3588-3632）：可用长取
 *        **宿主推送的视口内容区宽**（`m_stretchViewportLen`，由
 *        setStretchViewportLength/syncViewportLength 落地；未推送 <0 才
 *        回落可见段现宽和，供纯表头独立用法），
 *        `stretchLen = qMax(余量/可见段数, minimumSectionSize)`，
 *        **余数按视觉序前置分摊**（逐可见段 +1，:3624-3626），末段再
 *        qMax 末段快照宽（:3619-3623，快照仅 stretchLastSection 开启
 *        时受信任）；余量 <= 0 整体跳过、各段保现宽（:3591 门）；
 *        逐段钳制到 [min,max]。与 K-73 引擎、XTableWidget 视图侧分摊
 *        器（xtw_stretchColumnsToViewport）**取同一视口事实源** ⇒ 切模式
 *        即填满视口，m_colWidths 与表头段不再暂歧（批量路径逐段发
 *        sectionResized，视图侧槽即时镜像列宽）。几何有实际
 *        变化时发射一次 geometriesChanged；本函数不修改全局/单段模式
 *        存储（Qt 亦同）。ResizeToContents（2026-11-18 接通）逐**可见**
 *        段按内容测算应用：段宽 = sectionSizeHint（内容测算虚槽 +
 *        [min,max] 钳制；**无模型时保现尺寸、不发信号**——Qt 无模型
 *        count()==0，池循环不执行），实际变化逐段发
 *        sectionResized、几何真变补发一次 geometriesChanged——对标 Qt
 *        QHeaderViewPrivate::resizeSections 的 ResizeToContents 分支
 *        （qheaderview.cpp:3575-3583，viewSectionSizeHint 收敛为
 *        sectionSizeHint 同值，表头可独立于视图使用、无宿主内容测量
 *        通道）。Interactive/Fixed 保现尺寸、仅调度全量重绘。
 *
 * @param self 目标表头；NULL 忽略。
 * @param mode 批量重设采用的调整模式（XHeaderViewResizeMode 取值；越界值忽略）。
 * @return 无返回值。
 */
void XHeaderView_resizeSections(XHeaderView* self, int mode);
/**
 * @brief 设置单段区间调整模式（对标 setSectionResizeMode(int,int) 单段
 *        重载；C 无重载，以 At 后缀区分）。
 *
 *        @note 对齐 Qt 尾部的 doDelayedResizeSections
 *        （qheaderview.cpp:1210-1218）：mode 改成 ResizeToContents 时
 *        **立即按内容重测该段（及其它已处于 RTC 的段）并写回段宽**，
 *        尺寸真变经 resizeSection 发 sectionResized/geometriesChanged
 *        （2026-12-10 HV6 起；旧口径「仅存状态、不驱动重排」已作废）。
 *        其余模式只存状态 + 末段池随动（stretchLastSection 引擎）。
 *        -1 哨兵表示清除覆写、恢复跟随全局模式。Qt 中
 *        stretchLastSection 为真时末段模式被布局忽略，本实现照常存储。
 *
 * @param self 目标表头。
 * @param section 区间号（越界忽略）。
 * @param mode 调整模式（XHeaderViewResizeMode 取值；越界值忽略）。
 * @return 无返回值。
 */
void XHeaderView_setSectionResizeModeAt(XHeaderView* self, int section,
                                        int mode);
/**
 * @brief 查询单段生效的区间调整模式（对标 sectionResizeMode(int) 单段
 *        重载）。
 * @param self 目标表头。
 * @param logicalIndex 区间号。
 * @return 该段显式设置的模式；有效段无覆写（或单段模式表缺失）时返回
 *         全局模式；**count==0 或段号越界时返回 Fixed**——对齐 Qt
 *         「visualIndex == -1 ⇒ 返回 Fixed（the default value）」
 *         （qheaderview.cpp:1230-1237；3 段表 sectionResizeMode(5)=2 为
 *         本机既有实测；count==0 时 visualIndex 恒 -1（:1024-1039）⇒
 *         同样落 Fixed）。
 *         注意 count==0 时**任何**段号（含 0）都落 Fixed，不回落全局模式。
 *         self 为 NULL 时返回 Interactive（本库空对象防御，无 Qt 对应）。
 */
int XHeaderView_sectionResizeModeAt(const XHeaderView* self, int logicalIndex);
/**
 * @brief 设置首段可动（对标 setFirstSectionMovable）。
 *
 *        @note 存储语义同 Qt：标志本身独立保存，实际可拖动还需
 *        setSectionsMovable(true) 配合（qheaderview.cpp:1108-1118）。
 *
 * @param self 目标表头。 @param movable true 允许首段拖动。 @return 无返回值。
 */
void XHeaderView_setFirstSectionMovable(XHeaderView* self, bool movable);
/** @brief 查询首段可动标志（对标 isFirstSectionMovable；返回**存储值**
 *         本身，缺省 true，不要求 sectionsMovable 同时为真——
 *         qheaderview.cpp:1120-1124；Qt 6.8.0 实测 QTableView 水平表头
 *         缺省为 true）。
 * @param self 目标表头。 @return 标志为真返回 true。 */
bool XHeaderView_isFirstSectionMovable(const XHeaderView* self);
/**
 * @brief 按模型重建表头段（对标 Qt 6.8 QHeaderView::reset）。
 *
 *        Qt 6.8.3 原文（qheaderview.cpp:1761-1770）：
 *        @code
 *        QAbstractItemView::reset();
 *        // it would be correct to call clear, but some apps rely
 *        // on the header keeping the sections, even after calling reset
 *        //d->clear();
 *        initializeSections();
 *        d->invalidateCachedSizeHint();
 *        @endcode
 *        即：**保留段数**（Qt 原文注释在案，明确不清段），**段数据按模型
 *        重建**（initializeSections：模型段数与表头段数不一致时按模型增删
 *        段——新增段取 defaultSectionSize + 全局调整模式，模型为空则清空
 *        全部段），并**作废尺寸提示缓存**。
 *
 *        @note Qt **不做**的事（本机 Qt 6.8.0 offscreen 探针实测）：
 *        不恢复缺省尺寸、不取消隐藏、不复位单段调整模式、不清排序指示器、
 *        不复位视觉序（moveSection 后的映射保持）。本实现与之一致。
 *
 *        @note 无模型（未挂模型）时 reset 清空段：Qt 的 view model 恒为
 *        staticEmptyModel 而非空指针（qabstractitemview.cpp:45，setModel
 *        (nullptr) 也回落 staticEmptyModel，:724）⇒ modelSectionCount()==0
 *        ⇒ initializeSections 走 newCount<=0 ⇒ d->clear()（qheaderview.cpp:
 *        2224-2234）⇒ count 0（本机 Qt 6.8.0 offscreen 探针：3 段表
 *        setModel(nullptr) ⇒ count==0）。本库同口径（[2026-12-10 翻正]，
 *        旧「无模型保持段数」的纯几何表头扩展已收口）。
 *
 *        @note 信号纪律（Qt 口径）：段数未变 ⇒ 无信号；段数随模型变化 ⇒
 *        只发 sectionCountChanged，**不发 geometriesChanged**（Qt 的
 *        geometriesChanged 仅在事件处理里发，qheaderview.cpp:2827；
 *        initializeSections :2249-2310 只发 sectionCountChanged）。
 *
 *        @note 视图级复位（选区/当前项/编辑器释放，Qt 的
 *        QAbstractItemView::reset 部分）在本库无对应面：XHeaderView 是
 *        独立控件，不承载选区/当前项/编辑器状态。
 *
 * @param self 目标表头。 @return 无返回值。
 */
void XHeaderView_reset(XHeaderView* self);
/**
 * @brief 设置表头文本缺省对齐（对标 setDefaultAlignment）。
 * @param self 目标表头。
 * @param alignment 对齐位标志（取值域同 XAlignment/Qt::Alignment；
 *        缺省水平头为 XAlignment_Center，垂直头为 Left|VCenter）。
 * @return 无返回值。
 */
void XHeaderView_setDefaultAlignment(XHeaderView* self, int alignment);
/** @brief 查询表头文本缺省对齐（对标 defaultAlignment）。 @param self 目标表头。 @return 对齐位标志（XAlignment 组合；NULL 返回 0）。 */
int XHeaderView_defaultAlignment(const XHeaderView* self);
/**
 * @brief 查询参与拉伸的区间数（对标 stretchSectionCount）。
 *
 *        Qt 口径（qheaderview.cpp:1291-1295）：返回**生效模式为 Stretch
 *        的段数**——全局模式为 Stretch 时即 count()，逐段设置时按
 *        setSectionResizeMode(logicalIndex, …) 增减（:1178/:1209/:1213），
 *        段数变化时跟随（:1899/:2304）。**不含** stretchLastSection。
 *
 *        @note 2026-11-12 P0-77 订正：此前实现返回
 *        `stretchLastSection ? 1 : 0`，与本注的原口径正好相反（全局
 *        Stretch 的表返回 0，Qt 返回列数）。现按段生效模式统计。
 *
 * @param self 目标表头。 @return 拉伸段数（0..count()）。
 */
int XHeaderView_stretchSectionCount(const XHeaderView* self);
/** @brief 查询是否存在隐藏区间（对标 sectionsHidden）。 @param self 目标表头。 @return 任一区间隐藏返回 true。 */
bool XHeaderView_sectionsHidden(const XHeaderView* self);
/**
 * @brief 查询是否发生过段移动（对标 QHeaderView::sectionsMoved，Qt 6.2+；
 *        qheaderview.h:120）。
 *
 *        @note Qt 实现为 `!d->visualIndices.isEmpty()`（qheaderview.cpp:
 *        1677-1681）——只要发生过一次实际移动就恒为 true，此后不再复位
 *        （reset 与 restoreState 会按映射重算）。本实现以一次性标志位承载
 *        同一语义：moveSection/swapSections 实际生效时置位、init 后为
 *        false，reset 清位，restoreState 按映射是否为恒等重算。
 *
 * @param self 目标表头；NULL 返回 false。
 * @return 发生过段移动返回 true。
 */
bool XHeaderView_sectionsMoved(const XHeaderView* self);
/** @brief 设置选中段高亮开关（对标 setHighlightSections）。 @param self 目标表头。 @param highlight true 高亮。 @return 无返回值。 */
void XHeaderView_setHighlightSections(XHeaderView* self, bool highlight);
/** @brief 查询选中段高亮开关（对标 highlightSections）。
 *         **独立表头缺省 false**（Qt 6.8.0 实测；QHeaderViewPrivate::
 *         setDefaultValues 的 highlightSelected 初值 false）；
 *         QTableView/QTableWidget 的自建表头由 XTableView_init 显式
 *         setHighlightSections(true)（Qt qtableview.cpp:583/588）。
 * @param self 目标表头。 @return 高亮返回 true。 */
bool XHeaderView_highlightSections(const XHeaderView* self);
/**
 * @brief 设置选择模型（借用；对标 QHeaderView 经 QAbstractItemView 自带的
 *        selectionModel()，qabstractitemview.h:99）。
 *
 *        @details 该指针只服务 `paintSection` 的状态位构造——与 Qt
 *        QHeaderView::initStyleOptionForIndex（qheaderview.cpp:2860-2878）
 *        同一消费口径：`sectionsClickable` 为真且 `highlightSections` 开启时，
 *        段内与选区**相交** ⇒ State_On、**整段选中**再补 State_Sunken
 *        （水平取 columnIntersectsSelection/isColumnSelected，垂直取
 *        rowIntersectsSelection/isRowSelected，qheaderview_p.h:115-117 /
 *        qheaderview.cpp:3439-3442）。
 *
 *        **所有权**：借用，表头不释放、不接管；宿主视图（XTableView）
 *        在自建表头上自动下发同一选择模型（qtableview.cpp:1318-1329）。
 *        独立摆放表头缺省 NULL ⇒ 与 Qt 无选择模型的表头等价（不补位）。
 *
 * @param self 目标表头；NULL 无操作。
 * @param selectionModel 借用选择模型；可为 NULL（解除关联）。
 * @return 无返回值。
 */
void XHeaderView_setSelectionModel(XHeaderView* self,
                                   XItemSelectionModel* selectionModel);
/** @brief 查询借用选择模型（对标 selectionModel()）。
 *  @param self 目标表头；NULL 返回 NULL。
 *  @return 借用指针（不释放；未设置 NULL）。 */
XItemSelectionModel* XHeaderView_selectionModel(const XHeaderView* self);
/**
 * @brief 设置级联调整开关（对标 setCascadingSectionResizes）。
 *
 *        @note [K-74 2026-11-15 接线] 交互调整分隔线手柄时（鼠标拖拽
 *        调宽路径）按 Qt QHeaderViewPrivate::cascadingResize
 *        （qheaderview.cpp:3737-3842）级联：拉大某段时向后续可见段依次
 *        收缩让出宽度（触底 minimumSectionSize 后停止并记快照）；缩回时
 *        优先把空间归还曾收缩过的段。仅作用于交互式段落调整，与
 *        setSectionResizeMode 切换全局模式触发的批量重排无关（Qt 同款
 *        作用域，:2571 只在 state==ResizeSection 时走级联）。关闭时
 *        拖拽退化为普通 resizeSection（旧行为）。
 *
 * @param self 目标表头。 @param enable true 级联。 @return 无返回值。
 */
void XHeaderView_setCascadingSectionResizes(XHeaderView* self, bool enable);
/** @brief 查询级联调整开关（对标 cascadingSectionResizes；缺省 false）。 @param self 目标表头。 @return 级联返回 true。 */
bool XHeaderView_cascadingSectionResizes(const XHeaderView* self);
/**
 * @brief 设置 ResizeToContents 测算精度（对标 setResizeContentsPrecision）。
 *
 *        @note [2026-11-18 B10 接通] 对标 Qt 6.8
 *        QHeaderView::setResizeContentsPrecision（qheaderview.cpp:1261-1265）
 *        与 QTableView::sizeHintForColumn 的 sampling 上限语义
 *        （qtableview.cpp:2505-2565；precision=0 仅可见区、-1 全部、>0
 *        最多扫描 N 项）。本库无「逐单元格列宽贡献」的测算通道，内容测算
 *        集中在 sectionSizeFromContents 虚槽（表头文本 + 排序指示器 +
 *        样式 sizeFromContents），故 precision 落地为
 *        XHeaderView_resizeSections(ResizeToContents) 单次扫描的**段数上限**：
 *        以可见区为起点，precision 限制参与内容测算的可见段数，避免长表
 *        全量测算（Qt 同款「少算更快、多算更准」口径）。测算公式本身
 *        （sectionSizeHint / sectionSizeFromContents）不变。
 *
 * @param self 目标表头。
 * @param precision 参与测算的段数上限（0=仅可见区，-1=全部；缺省 1000）。
 *                  内部以 int32_t 承载，-1 不再被截断。
 * @return 无返回值。
 */
void XHeaderView_setResizeContentsPrecision(XHeaderView* self, int precision);
/** @brief 查询 ResizeToContents 测算精度（对标 resizeContentsPrecision；缺省 1000）。 @param self 目标表头。 @return 精度值。 */
int XHeaderView_resizeContentsPrecision(const XHeaderView* self);

/* ==================== 布局与状态持久化（对标 doItemsLayout/saveState/restoreState） ==================== */

/**
 * @brief 触发一次全量布局更新（对标 QHeaderView::doItemsLayout）。
 *
 *        @note [2026-11-22 对齐] Qt 6.8 原文（qheaderview.cpp:1665-1669）：
 *        @code
 *        void QHeaderView::doItemsLayout()
 *        {
 *            initializeSections();
 *            QAbstractItemView::doItemsLayout();
 *        }
 *        @endcode
 *        本实现先调段重建（等价 initializeSections：按模型增删段，无模型/
 *        模型为空清空段、段数未变自动早退——Qt 无模型即 staticEmptyModel
 *        口径），再调度整控件全量重绘（本项目基类布局无独立
 *        网格阶段，等价 QAbstractItemView::doItemsLayout 的布局拍）。因此
 *        模型段数变化但未发 modelReset 时，本入口会把表头段数/新段尺寸
 *        提示同步到模型。
 *
 * @param self 目标表头；NULL 忽略。
 * @return 无返回值。
 */
void XHeaderView_doItemsLayout(XHeaderView* self);
/**
 * @brief doItemsLayout 虚分派唯一查槽入口（_base 契约：空/虚表守卫 +
 *        一次 XClassGetVirtualFunc 查 EXHeaderView_DoItemsLayout 分派；
 *        默认槽 VXHeaderView_doItemsLayout 复用原函数体）。
 * @note  公开入口 XHeaderView_doItemsLayout 是本入口的薄封装；派生表头
 *        经 XVTABLE_OVERLOAD_DEFAULT 覆写本槽即可参与布局。
 * @param self 目标表头；NULL 或虚表为空时静默返回。
 */
void XHeaderView_doItemsLayout_base(XHeaderView* self);
#if XByteArray_ON
/**
 * @brief 保存表头段状态（对标 QHeaderView::saveState；返回值归调用者
 *        持有并释放）。
 *
 *        @note 序列化格式：XHV 文本格式（固定位宽十进制拼接，全部 ASCII），
 *        v1 布局依次为：
 *        - 魔数 "XHV"（3 字节）+ 版本 "001"（3 字节）；
 *        - 方向（1 位数字）、段数、默认尺寸、最小区间尺寸、最大区间尺寸、
 *          排序指示器区间（均可为 7 位十进制，负数含符号位）；
 *        - 布尔字段各 1 位数字，顺序为：stretchLastSection、
 *          sortIndicatorShown、sortIndicatorOrder（0/1）、
 *          sortIndicatorClearable、sectionsClickable、sectionsMovable、
 *          firstSectionMovable、highlightSections、cascadingSectionResizes；
 *        - 7 位十进制：resizeContentsPrecision、defaultAlignment；
 *        - 每段 3 字段：尺寸（7 位）、隐藏（1 位）、单段模式（1 字符，
 *          '0'..'3' 为显式模式，'g' 为跟随全局）；
 *        - **v2 追加**：视觉序映射 n 个 7 位逻辑段号（按视觉序排列，
 *          对齐 Qt QHeaderViewPrivate::write 持久化 visualIndices）；
 *        - **尾部追加（2026-12-08 HV6；不递增版本，前段字节与 v2 逐字节
 *          一致）**：末段快照宽 lastSectionSize（7 位，-1=无；对标 Qt
 *          QHeaderViewPrivate::write 的 `out << lastSectionSize`，
 *          qheaderview.cpp:4057 本机 6.8.3）与视口可用长（7 位，-1=
 *          保存时未推送；Qt 自持视口不序列化，本库为宿主推送口径
 *          m_stretchViewportLen）。
 *        restoreState 兼容读取 v1（"001"，无映射 ⇒ 恢复单位映射）与
 *        **无尾字段的 v2 旧档**（尾字段容忍读取，对标 Qt read 的
 *        `in >> inLastSectionSize; if (in.status()==Ok)`，
 *        qheaderview.cpp:4199-4203）：带尾 ⇒ 精确恢复末段快照宽与视口
 *        长（Qt :4205-4209 只重立末段逻辑号、快照宽作重排下限）；缺尾
 *        ⇒ 按旧路径回落（重立末段 + 按当前视口重排），不报错。
 *        覆盖字段与 Qt QHeaderViewPrivate::write 的状态集合对齐。
 *
 * @param self 目标表头；NULL 返回 NULL。
 * @return 状态字节串；分配失败返回 NULL。调用者负责释放。
 */
XByteArray* XHeaderView_saveState(const XHeaderView* self);
/**
 * @brief 恢复 saveState 保存的段状态（对标 QHeaderView::restoreState）。
 *
 *        @note 校验先行：魔数/版本不匹配、方向与当前表头不符或任何
 *        字段非法时整体拒绝并返回 false（不做部分恢复）。**尾字段
 *        （lastSectionSize/视口长）容忍读取**：缺尾（旧档）按旧路径
 *        回落不报错；带尾则精确恢复末段快照宽与视口长（见 saveState
 *        @note）。恢复成功时**只发一次 sortIndicatorChanged（段号/方向
 *        取恢复值，无条件发——即使与恢复前同值）**，对齐 Qt 6.8
 *        restoreState 在 d->read() 成功后的 `emit sortIndicatorChanged`
 *        （qheaderview.cpp:1747-1750：无同值早退）；d->read 全程直写字段、
 *        不发任何信号（qheaderview.cpp:4150-4176）⇒ 恢复期段数（setCount）
 *        与 sortIndicatorClearable 走 m_stateRestoring 闸内直写字面，**不再
 *        发 sectionCountChanged / sortIndicatorClearableChanged；
 *        geometriesChanged 也不因段数变化发出**。尺寸/隐藏状态有实际变化
 *        时追加发射一次 geometriesChanged（不逐段发 sectionResized，对标
 *        Qt 恢复路径仅做整体刷新的行为）。
 *
 * @param self 目标表头；NULL 忽略。
 * @param state saveState 产生的状态字节串（借用；NULL 视为失败）。
 * @return 恢复成功返回 true。
 */
bool XHeaderView_restoreState(XHeaderView* self, const XByteArray* state);
#endif /* XByteArray_ON */

/* ==================== 视觉序与位置反查（对标 QHeaderView visualIndex 族） ==================== */

/**
 * @brief 查询区间的视觉序号（对标 QHeaderView::visualIndex）。
 *
 *        @note 尺寸按逻辑段号存放，moveSection/swapSections 只维护
 *        m_visualToLogical 映射：未移动时恒等返回 logicalIndex，移动后
 *        按映射反查（对齐 Qt visualIndices.isEmpty() 的恒等分支，
 *        qheaderview.cpp:1024-1041）。
 *
 * @param self 目标表头；可为 NULL。
 * @param logicalIndex 逻辑区间号。
 * @return 视觉序号；越界或 self 为 NULL 时返回 -1。
 */
int XHeaderView_visualIndex(const XHeaderView* self, int logicalIndex);
/**
 * @brief 查询位置覆盖的区间**视觉序号**（对标 QHeaderView::visualIndexAt）。
 *
 *        @note 按视觉序累加段尺寸（隐藏段按 0 计、跳过），返回视觉序号；
 *        对齐 qheaderview.cpp:551-583（位置命中后跳过隐藏视觉序）。
 *
 * @param self 目标表头；可为 NULL。
 * @param position 相对表头起点的像素位置。
 * @return 视觉序号；未命中或 self 为 NULL 时返回 -1。
 */
int XHeaderView_visualIndexAt(const XHeaderView* self, int position);
/**
 * @brief 查询视觉序号对应的逻辑区间号（对标 QHeaderView::logicalIndex）。
 *
 *        @note 查 m_visualToLogical；未移动时恒等。视觉序不受隐藏区间
 *        影响（Qt 亦同）。
 *
 * @param self 目标表头；可为 NULL。
 * @param visualIndex 视觉序号。
 * @return 逻辑区间号；越界或 self 为 NULL 时返回 -1。
 */
int XHeaderView_logicalIndex(const XHeaderView* self, int visualIndex);
/**
 * @brief 像素位置反查逻辑区间号（对标 QHeaderView::logicalIndexAt）。
 *
 *        @note 实现为 visualIndexAt + logicalIndex（qheaderview.cpp:585-591）；
 *        隐藏段尺寸按 0 计，故隐藏段既不被命中也不占位。
 *
 * @param self 目标表头；可为 NULL。
 * @param position 相对表头起点的像素位置。
 * @return 覆盖该位置的逻辑区间号；位置越界（<0 或超出总长）或 self 为
 *         NULL 时返回 -1。
 */
int XHeaderView_logicalIndexAt(const XHeaderView* self, int position);
/**
 * @brief 分隔线手柄命中反查（第八轮②新增；对标 QHeaderViewPrivate::
 *        sectionHandleAt，qheaderview.cpp:3307——段尾分隔线 ±热区内
 *        返回该段逻辑号，拖拽该分隔线即调整该段宽度）。
 *
 *        @note 热区取任务口径 ±3px（对标 Qt PM_HeaderGripMargin=4 的
 *        样式近似）；命中分隔线为「段 i 尾线」，与逻辑反查同一坐标系
 *        （逐段累加 sectionSize，与 sectionPosition 口径一致）。
 *
 * @param self 目标表头；可为 NULL。
 * @param position 相对表头起点的像素位置。
 * @return 命中的区间号（其尾分隔线落热区）；未命中或 self 为 NULL
 *         返回 -1。
 */
int XHeaderView_resizeHandleSectionAt(const XHeaderView* self, int position);
/**
 * @brief 查询区间尺寸提示（对标 QHeaderView::sectionSizeHint）。
 *
 *        按 Qt 6.8 sectionSizeHint（qheaderview.cpp:527-541）与段数
 *        口径（count() 见 qheaderview.cpp:1006-1012、
 *        qheaderview_p.h:135）：隐藏段返回 0、越界返回 -1；有模型时取
 *        SizeHintRole（本库模型不提供该 role）⇒ 回落到
 *        XHeaderView_sectionSizeFromContents_base 的内容测算，再按
 *        [minimumSectionSize, maximumSectionSize] 钳制（Qt :541 末尾
 *        qBound）。内容测算按段文本 + 排序指示器走样式
 *        CT_HeaderSection。
 *
 *        @note **无模型一律返回 -1，不回落 defaultSectionSize**
 *        （2026-11-20 B18 对齐 Qt）：Qt 的段数由模型驱动，无模型时
 *        count()==0 ⇒ 任意段都越界（本机 Qt 6.8.0 offscreen 探针：
 *        无模型 sectionSizeHint(0)==-1，defaultSectionSize() 仍 100）。
 *        本库 XHeaderView_setCount 允许纯几何表头在没有模型时持有段，
 *        该状态同样返回 -1——需要缺省段尺寸的调用方自行取
 *        XHeaderView_defaultSectionSize，或显式 resizeSection/
 *        setSectionSize 落尺寸（XTableWidget 内建表头、XTreeView 状态
 *        表头即此口径）；列内容宽由宿主视图自行测算
 *        （XTableView/XTreeView 的 resizeColumnToContents）。
 *
 * @param self 目标表头；可为 NULL。
 * @param logicalIndex 逻辑区间号。
 * @return 建议尺寸（像素）；self 为 NULL 时返回 0、无模型或越界返回
 *         -1、有模型时隐藏段返回 0。
 */
int XHeaderView_sectionSizeHint(const XHeaderView* self, int logicalIndex);

/* ==================== 自绘/内容测算虚槽（§B3 2026-11-15；_base 契约） ====================
 * 对标 Qt 6.8 的两个 protected 虚函数：QHeaderView::paintSection（:2958）
 * 与 sectionSizeFromContents（:2995）。C 无 protected，按本工程 _base
 * 契约把「对外唯一公开入口」定为 *_base：函数体自身做空/虚表守卫 +
 * 一次 XClassGetVirtualFunc 查槽分派，业务实现落在 static VXHeaderView_*
 * 并经 XVTABLE_OVERLOAD_DEFAULT 挂表（风格文档 §497 条款 1-7）。派生表头
 * 要自绘/自测内容时，直接 XVTABLE_OVERLOAD_DEFAULT 覆写对应槽即可。
 * 没有同名无后缀公开函数、没有二级转发桥。 */

/**
 * @brief 绘制单个表头段的虚分派入口（对标 QHeaderView::paintSection）。
 *
 *        默认实现（VXHeaderView_paintSection）构造
 *        XStyleOptionHeader（段号/文本/方向/排序指示器/选中与按压态/
 *        省略模式），交样式 XStyleCE_Header 一次绘制；无样式时回落到
 *        等价的原始底+文本自绘。表头本体覆写 EXWidget_PaintEvent 后按
 *        视觉序遍历可见段逐段调用本入口 ⇒ 独立摆放的 XHeaderView 可见。
 *
 * @param self 目标表头；NULL 或虚表为空时静默返回。
 * @param painter 目标画家（借用；NULL 静默返回）。
 * @param rect 段矩形（控件局部坐标；借用）。
 * @param logicalIndex 逻辑区间号。
 * @return 无返回值。
 * @warning painter/rect 均为借用，调用方持有其生命周期；rect 无效
 *          （宽或高 <= 0）时默认实现不绘制（同 Qt `!rect.isValid()`）。
 */
void XHeaderView_paintSection_base(XHeaderView* self, XPainter* painter,
                                   const XRect* rect, int logicalIndex);

/**
 * @brief 按段内容测算尺寸的虚分派入口（对标
 *        QHeaderView::sectionSizeFromContents）。
 *
 *        默认实现（VXHeaderView_sectionSizeFromContents）按 Qt
 *        qheaderview.cpp:2995-3020：取模型 headerData 文本、按当前字体
 *        （加粗）与排序指示器构造 XStyleOptionHeader，交样式
 *        XStyleCT_HeaderSection::sizeFromContents 求 XSize；水平取宽、
 *        垂直取高。无模型时回落 defaultSectionSize——仅为直接调用本
 *        _base 的纯几何表头保留防御性可用值（Qt 同名函数要求模型
 *        非空）；sectionSizeHint 自 2026-11-20 B18 起无模型一律 -1，
 *        不会再走到本回落。
 *
 * @param self 目标表头；NULL 或虚表为空时返回 {0,0}。
 * @param logicalIndex 逻辑区间号（>=0；越界返回 {0,0}）。
 * @return 内容尺寸（XSize，按值返回；调用方无需释放）。
 */
XSize XHeaderView_sectionSizeFromContents_base(XHeaderView* self,
                                               int logicalIndex);
/**
 * @brief 查询表头总长（对标 QHeaderView::length）：全部可见段尺寸之和。
 *
 *        @note 跳过隐藏区间（依据现有 m_hidden 表），与 Qt 中隐藏段
 *        长度按 0 计的语义一致。
 *
 * @param self 目标表头；可为 NULL。
 * @return 可见段尺寸总和（像素）；self 为 NULL 时返回 0。
 */
int XHeaderView_length(const XHeaderView* self);
/**
 * @brief 设置表头滚动偏移（对标 QHeaderView::setOffset）。
 *
 *        @note [K-64 2026-11-15 接线] offset 现在参与
 *        sectionViewportPosition（位置 − 偏移）、visualIndexAt（位置 +
 *        偏移，同 Qt :563-571）、setOffsetToSectionPosition 与
 *        setOffsetToLastSection。Qt 中 setOffset 还驱动视口 scroll
 *        （qheaderview.cpp:401-421）：本表头为隐藏子件、表头带由表格
 *        自绘，视口的实际平移由宿主视图承担（表头不持有视口控件），
 *        此处只承载几何量并触发整控件重绘；「存储值不参与位置计算」
 *        的旧口径已作废。
 *
 * @param self 目标表头；NULL 忽略。
 * @param offset 滚动偏移（像素）。
 * @return 无返回值。
 */
void XHeaderView_setOffset(XHeaderView* self, int offset);
/**
 * @brief 查询表头滚动偏移（对标 QHeaderView::offset）。
 *
 *        @note [K-64 2026-11-15] 返回 setOffset/setOffsetToLastSection/
 *        setOffsetToSectionPosition 存储的值（初值 0）；该值经
 *        sectionViewportPosition 与 visualIndexAt 参与几何计算。
 *
 * @param self 目标表头；可为 NULL。
 * @return 存储的滚动偏移；self 为 NULL 时返回 0。
 */
int XHeaderView_offset(const XHeaderView* self);
/**
 * @brief 滚动到最后一个区间（对标 QHeaderView::setOffsetToLastSection）。
 *
 *        @note [K-64 2026-11-15] 对齐 Qt：offset = length − 视口宽度
 *        （qheaderview.cpp:446-452），不再钳制 >=0（Qt 可为负）。视口宽
 *        与 stretch 引擎共用宿主推送的内容区可用长
 *        （XHeaderView_setStretchViewportLength / syncViewportLength，
 *        XHeaderView_Protected.h，落地 m_offsetViewportLen）；未推送
 *        （<0）时按 0 参与、偏移退化为 length（旧口径）。
 *
 * @param self 目标表头；NULL 忽略。
 * @return 无返回值。
 */
void XHeaderView_setOffsetToLastSection(XHeaderView* self);
/**
 * @brief 将偏移置为某区间的起始位置（对标 QHeaderView::setOffsetToSectionPosition）。
 *
 *        @note [2026-11-22 对齐] 参数 `index` 是「**不计隐藏段的视觉
 *        序号**」，不是逻辑段号（qheaderview.cpp:423-427 原文：
 *        `the actual visible section when hiddenSections are not
 *        considered. That is not always the same as visualIndex()`）。
 *        实现按可见序跳过隐藏段映射到逻辑段，再取该段启动位置
 *        （sectionPosition）；序号越出可见段数（含全隐藏）时按 Qt
 *        `adjustedVisualIndex`（qheaderview.cpp:3975-3991）+
 *        `headerSectionPosition`（:3915-3923）原样收口（调整后越界得到
 *        -1 时 Qt 直接 setOffset(-1)，其 setOffset 不做下界钳制，
 *        :401-421）。入参门同 Qt：`0 <= index < count()`，否则整体忽略
 *        （函数体 :431-438）。
 *
 * @param self 目标表头；NULL 忽略。
 * @param index 不计隐藏段的视觉序号（越界忽略）。
 * @return 无返回值。
 */
void XHeaderView_setOffsetToSectionPosition(XHeaderView* self, int index);
/**
 * @brief 关联模型（不透明承载；C 无虚函数，以 void* 承载 XAbstractItemModel）。
 *
 *        @note 表头独立于模型：Qt 中 QHeaderView 继承自
 *        QAbstractItemView、经模型取 headerData；本项目表头文本由
 *        XTableView 统一取用，本类仅保存该指针（借用、不拥有）。信号接线
 *        （对标 Qt 表头对模型 headerDataChanged 的槽连接）：model 非 NULL
 *        时连接其 headerDataChanged 信号到表头同名句柄（段重绘联动），
 *        并连接 modelReset 信号到表头 reset 路径（Qt：
 *        qabstractitemview.cpp:752 把 modelReset 连到 QAbstractItemView::
 *        reset，reset 为虚函数 ⇒ 虚分派到 QHeaderView::reset ⇒ 表头按
 *        模型重建段）；model 须为 XAbstractItemModel 或其派生；更换/解除
 *        关联时自动断开旧连接。
 *
 *        @note 挂模型即按模型重建段（对标 Qt QHeaderView::setModel 尾部
 *        的 initializeSections()，qheaderview.cpp "we have to initialize
 *        when the model is set"）：段数随模型的列数（水平头）/行数（垂直
 *        头）。无模型（NULL）时清空段——Qt 的 setModel(nullptr) 回落
 *        staticEmptyModel（qabstractitemview.cpp:724）⇒ count 0（探针
 *        实证：3 段表 setModel(nullptr) ⇒ count==0）；本库同口径
 *        （[2026-12-10 翻正]，旧「无模型保持段数」扩展已收口）。
 *
 *        @note **已登记差距**：Qt 还把模型的 columnsInserted/rowsInserted
 *        连到 QHeaderView::sectionsInserted、columnsRemoved/rowsRemoved
 *        连到 QHeaderViewPrivate::sectionsRemoved（qheaderview.cpp setModel
 *        的连接表），即「模型结构变化 ⇒ 表头**在指定位置**插/删段」。
 *        本库表头无「按位置插段」原语（段尺寸/隐藏/单段模式三表按逻辑
 *        段号平铺，视觉序映射另有归属），故未接该路径：段数与段数据的
 *        模型同步由 **XHeaderView_reset（按模型重建段）** 与视图层的
 *        XHeaderView_setCount 承担；模型的行列增删若需立即反映到表头，
 *        调用方显式调 XHeaderView_reset 即可对齐 Qt 的最终态。
 *
 * @param self 目标表头；NULL 忽略。
 * @param model 模型指针（借用；可为 NULL 表示解除关联）。
 * @return 无返回值。
 */
void XHeaderView_setModel(XHeaderView* self, void* model);
/**
 * @brief setModel 虚分派唯一查槽入口（_base 契约：空/虚表守卫 +
 *        一次 XClassGetVirtualFunc 查 EXHeaderView_SetModel 分派；
 *        默认槽 VXHeaderView_setModel 复用原函数体——含信号接线与
 *        xhv_initializeSections，**不引入 XAbstractItemView 依赖**）。
 * @note  公开入口 XHeaderView_setModel 是本入口的薄封装；派生表头经
 *        XVTABLE_OVERLOAD_DEFAULT 覆写本槽即可改写模型绑定行为。
 * @param self 目标表头；NULL 或虚表为空时静默返回。
 * @param model 模型指针（借用；可为 NULL 表示解除关联）。
 */
void XHeaderView_setModel_base(XHeaderView* self, void* model);
/** @brief 查询关联模型（对标 QHeaderView::model()；借用指针）。
 * @param self 目标表头；NULL 返回 NULL。
 * @return 模型借用指针（未设置 NULL；表头不释放）。 */
void* XHeaderView_model(const XHeaderView* self);

/* ==================== 表头带事件转发入口（2026-11-10） ====================
 * [为什么要有] XTableView/XTableWidget 把表头子件隐藏、表头带由表格自绘
 * ⇒ 真实鼠标事件先落在**表格**上；不经转发的话，段按压/释放/双击的发射
 * 点（含「双击列标题排序」的 sectionDoubleClicked）在真实点击下是死代码。
 * 调用方（XTableWidget）负责：命中判定（y < headerHeight）与**坐标换算**
 * （换算成表头局部坐标：x 需扣除行号列宽），再调这三口。
 * 内部直呼表头自身的鼠标虚槽——与真实事件同一套语义，无第二套判定。 */
void XHeaderView_forwardPress(XHeaderView* self, XEvent* event);
void XHeaderView_forwardRelease(XHeaderView* self, XEvent* event);
void XHeaderView_forwardDoubleClick(XHeaderView* self, XEvent* event);

/* ==================== 视口查询（对标 QAbstractScrollArea::viewport） ==================== */

/**
 * @brief 查询表头视口（对标 QHeaderView::viewport；实际为
 *        QAbstractScrollArea::viewport 的收敛实现）。
 *
 *        @note Qt 中表头视口由 QAbstractScrollArea 基类持有；本项目表头
 *        自绘、渲染由 XTableView 统一完成，无独立视口控件，故收敛为返回
 *        自身（(XWidget*)self），等效于"整个表头即视口"。对返回值调用
 *        XWidget_update 等价于刷新表头整体。
 *
 * @param self 目标表头；NULL 返回 NULL。
 * @return 自身 XWidget* 借用指针；self 为 NULL 时返回 NULL。
 */
XWidget* XHeaderView_viewport(XHeaderView* self);

/**
 * @brief sectionClicked(int) 信号（对标 QHeaderView::sectionClicked；
 *        载荷：区间号）。
 * @note 核对 Qt 6.8：sectionClicked 在鼠标释放事件中发射
 *       （sectionsClickable 为真且释放在按压段上，随后
 *       flipSortIndicator→setSortIndicator），并非由 setSortIndicator
 *       直接触发；程序化调用 setSortIndicator 只发
 *       sortIndicatorChanged、不发本信号。
 * @note 发射点：VXHeaderView_mouseReleaseEvent（sectionsClickable 且
 *       释放于按压段）；句柄本体经 xhv_emitInt 发射。连接方亦可调用
 *       本句柄手动发射。
 */
void* XHeaderView_sectionClicked_signal(XHeaderView* self, int section);
/**
 * @brief sectionPressed(int) 信号（对标 QHeaderView::sectionPressed；
 *        载荷：区间号）。
 * @note 发射点：VXHeaderView_mousePressEvent（sectionsClickable 且按压于
 *       有效段，手柄未命中）；句柄本体经 xhv_emitInt 发射。连接方亦可
 *       调用本句柄手动发射。
 */
void* XHeaderView_sectionPressed_signal(XHeaderView* self, int section);
/** @brief sortIndicatorChanged(int,int) 信号（对标 QHeaderView::sortIndicatorChanged；载荷：区间号、方向）。 */
void* XHeaderView_sortIndicatorChanged_signal(XHeaderView* self, int logicalIndex, int order);
/**
 * @brief sortIndicatorClearableChanged(bool) 信号（对标
 *        QHeaderView::sortIndicatorClearableChanged；载荷：可清除状态）。
 * @note 发射点：setSortIndicatorClearable（状态实际变化时）。
 */
void* XHeaderView_sortIndicatorClearableChanged_signal(XHeaderView* self,
                                                      bool clearable);
/**
 * @brief sectionDoubleClicked(int) 信号（对标 QHeaderView::sectionDoubleClicked；
 *        载荷：区间号）。
 * @note 发射点（双通道）：① 主通道 VXHeaderView_mouseDoubleClickEvent
 *       （DBL 事件无条件发射，对齐 Qt mouseDoubleClickEvent 的
 *       qheaderview.cpp:2759；桌面 WM 双击消息 / 触摸 DoubleTap 合成等
 *       真实双击走这条）；② 兼容通道 VXHeaderView_mousePressEvent（同一段
 *       400ms 内的第二次按压，兼容不产 DBL 事件类型的输入后端）。句柄
 *       本体经 xhv_emitInt 发射。2026-11-09 接入：此前本句柄只有声明
 *       没有发射点，页面侧接了也收不到。
 * @note [职责边界] 本信号是 Qt 就有的**信号**（框架层）；「双击表头 ⇒
 *       三态切换排序」这个**行为** Qt 并不具备（Qt 是单击表头排序 +
 *       QTableView::setSortingEnabled/sortByColumn），属应用层扩展，
 *       故排序实现放在 HighSpeedFilter/client/ui/HsfTableSort.c。
 */
void* XHeaderView_sectionDoubleClicked_signal(XHeaderView* self, int section);
/**
 * @brief sectionEntered(int) 信号（对标 QHeaderView::sectionEntered；
 *        载荷：区间号）。
 * @note 发射点：VXHeaderView_mouseMoveEvent（悬停进入新段时；同一段内
 *       移动不重复发，对标 Qt 的 entered 语义）。2026-11-09 接入。
 */
void* XHeaderView_sectionEntered_signal(XHeaderView* self, int section);
/**
 * @brief sectionHandleDoubleClicked(int) 信号（对标
 *        QHeaderView::sectionHandleDoubleClicked；载荷：区间号）。
 * @note 对标 Qt 6.8（qheaderview.cpp:2741-2760）：双击落在 Interactive
 *       模式的分隔线手柄时发射（:2747），其余双击走 sectionDoubleClicked。
 *       发射点：VXHeaderView_mouseDoubleClickEvent（手柄命中且该段为
 *       Interactive 模式）；句柄本体经 xhv_emitInt 发射。
 */
void* XHeaderView_sectionHandleDoubleClicked_signal(XHeaderView* self, int section);
/**
 * @brief sectionMoved(int,int,int) 信号（对标 QHeaderView::sectionMoved；
 *        载荷：逻辑区间号、原视觉序、新视觉序）。
 * @note 发射点：moveSection/swapSections（m_visualToLogical 已实改，
 *       载荷的"逻辑号"是移动后的真实逻辑号，old/newVisualIndex 为其
 *       换算前后的视觉序——与早期"逻辑序恒一致"的简化假设不同）。
 */
void* XHeaderView_sectionMoved_signal(XHeaderView* self, int logicalIndex,
                                      int oldVisualIndex, int newVisualIndex);
/**
 * @brief sectionResized(int,int,int) 信号（对标 QHeaderView::sectionResized；
 *        载荷：逻辑区间号、原尺寸、新尺寸）。
 * @note 发射点：setSectionSize（尺寸实际变化时）。
 */
void* XHeaderView_sectionResized_signal(XHeaderView* self, int logicalIndex,
                                        int oldSize, int newSize);
/**
 * @brief sectionCountChanged(int,int) 信号（对标
 *        QHeaderView::sectionCountChanged；载荷：原段数、新段数）。
 * @note 发射点：setCount（段数实际变化时）。
 */
void* XHeaderView_sectionCountChanged_signal(XHeaderView* self, int oldCount,
                                             int newCount);
/**
 * @brief geometriesChanged() 信号（对标 QHeaderView::geometriesChanged；
 *        无载荷）。
 * @note 发射点：影响表头几何的操作——setSectionSize/moveSection/
 *       swapSections/hideSection/showSection/setCount（公开入口）。
 *       **reset 路径不发本信号**：Qt 口径——geometriesChanged 仅在事件
 *       处理里发（qheaderview.cpp:2827 的 Resize/FontChange/StyleChange/
 *       Hide/Show 分支），initializeSections（:2249-2310）与
 *       sectionsInserted（:1933）只发 sectionCountChanged；本机 Qt 6.8.0
 *       offscreen 探针实测：reset（段数变/段数不变/模型清空）⇒
 *       geometriesChanged 恒 0，sectionCountChanged 按段数变化发。
 */
void* XHeaderView_geometriesChanged_signal(XHeaderView* self);
/**
 * @brief headerDataChanged(int) 信号句柄（对标 QHeaderView::headerDataChanged；
 *        载荷：区间号）。
 * @note Qt 中为公开槽（签名含方向与首末逻辑号，由模型 headerDataChanged
 *       触发）；本项目按列模型表头数据变化场景收敛为单 int 载荷。
 *       发射点：XHeaderView_setModel 接线的模型 headerDataChanged 转发
 *       槽（段重绘请求随发射一并进行）；连接方亦可调用本句柄手动发射。
 *       转发槽内部对标 Qt qheaderview.cpp:1776-1805 补了「方向判定 +
 *       [first,last] 越界门 + 作废尺寸提示缓存 + 区间局部视口刷新」，
 *       但公共句柄本身仍维持单 int 载荷（段号取 first）——方向/末段
 *       仅在转发槽内部收敛，不改 API 面。
 */
void* XHeaderView_headerDataChanged_signal(XHeaderView* self, int section);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XHEADERVIEW_H */
