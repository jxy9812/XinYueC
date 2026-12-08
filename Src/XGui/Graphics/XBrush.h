/******************************************************************************
 * @file       XBrush.h
 * @brief      画刷值类型（对标 Qt 6.8 QBrush）。
 * @details    XBrush 是填充描述值类型：样式（XBrushStyle，数值与 Qt 6.8
 *             Qt::BrushStyle 完全一致）+ 颜色 + 渐变 + 纹理 + 变换。
 *             本类型只含 8 字节句柄（指向常驻数据块）。**所有权契约对齐
 *             QBrush 的隐式共享面，但采用显式 copy/release**（B5
 *             key=brushcontract，C 无构造/析构钩子）：
 *             - `XBrush_init`：构造（置 NoBrush，不释放）；
 *             - `XBrush_copy(dest, src)`：**赋值**——释放 dest 旧值的份额，
 *               再对 src 的纹理条目 retain 一份（对标 qbrush.cpp:595-605）；
 *             - `XBrush_deinit`：**析构**——release 本句柄持有的份额；
 *             - 结构体裸赋值 / 按值传参 / 按值返回 / 函数返回临时值 =
 *               **借用**（别名，不记账；其纹理只保证到下一次 Trim 之前）。
 *             长寿命存储点必须经 XBrush_copy 存入、XBrush_deinit 撤销；
 *             各 setter 在改变纹理槽时会自动 detach（撤销本句柄旧份额）。
 *             纹理池条目按 copy/release 计数 + 钉住（pin）判定回收：
 *             `XBrush_texturePoolTrim` 只回收计数归零且未钉住的条目。
 *             渐变/纹理在**设置时**拷入常驻池（渐变按值、纹理与纹理
 *             图像按 COW 引用计数副本），调用方可在设置后释放源对象；
 *             池内数据只读共享，本类型永不持有调用方对象的裸借用
 *             （纹理图像槽自 B5 key=brushcontract 起也是池内拥有副本，
 *             见 XBrush_setTextureImage）。
 * @note       池生命周期与所有权（画刷数据池 / 渐变池常驻；纹理归属池
 *             带 copy/release 计数可 Trim）：
 *             - **建立**：首次设置时懒建块表；块指针表按倍增扩容
 *               （初始 4 块），**没有条目上限**。旧实现池满后「回落复用
 *               最后一条」⇒ 第 N+1 种纹理静默串用第 N 种的像素，已移除。
 *             - **所有权**：池内条目归池（纹理副本经 XClass_copy_base 走
 *               XPixmap 的 COW，像素数据与来源共享引用计数）；调用方可在
 *               XBrush_setTexture 返回后释放源 XPixmap。查询接口
 *               （XBrush_gradient / XBrush_texture）返回**池内借用指针**，
 *               调用方不得释放。
 *             - **去重**：纹理按「① 同来源指针 + 同 XPixmap_cacheKey ⇒
 *               零分配复用；② 不同指针但 XPixmap_contentFingerprint 相同
 *               ⇒ 共用一份副本；③ 否则拷贝一次并登记」三级判据归池。
 *               故内容相等的纹理拿到同一 `const XPixmap*`，XBrush_isEqual
 *               为真、绘制逐像素等价。画刷数据本身按全部描述字段去重。
 *             - **copy/release 契约 + Trim 只回收归零条目（B5
 *               key=brushcontract 落地，取代旧「Trim 缺口」）**：
 *               - **两类句柄**：经 `XBrush_copy`/`XBrush_deinit` 维护的
 *                 **所有者句柄**（计数 >0，Trim 不回收）；裸赋值/按值
 *                 传参/返回的**借用句柄**（计数 0，可被 Trim 回收 ⇒
 *                 texture()/textureImage() 返回 NULL，绘制回退，绝不
 *                 悬垂）。台账点名的长寿命赋值点（XGraphicsView /
 *                 XMdiArea 的 m_backgroundBrush、XGraphicsOpacityEffect
 *                 m_opacityMask、XPalette 的 m_colors 格）一律走
 *                 copy/release 或钉住，不再是裸赋值。
 *               - **存储点义务**：存入用 `XBrush_copy(&member, &value)`，
 *                 清空用 `XBrush_deinit(&member)`，析构对成员补 deinit；
 *                 不要对成员句柄裸赋值。setter 就地改纹理槽会自动撤销
 *                 本句柄旧份额，但新条目不会自动成为「所有者」——就地
 *                 改后仍需存储点补一次 copy 记账（经 setter 整体替换的
 *                 存储点无需手工记账）。
 *               - **值语义例外（XPalette m_colors）**：调色板随 XStyleOption
 *                 整体结构体拷贝、没有析构钩子，计数无法闭合 ⇒
 *                 XPalette_setBrush 用 XBrush_copy 记账后用
 *                 XBrush_texturePoolPinBrush 把条目**钉住**（永不撤销、
 *                 免于 Trim）：调色板与它的值副本都不会退化，代价是这类
 *                 纹理条目常驻（生产调色板只存纯色刷，不受影响）。
 *               - **Trim 判据只能是「计数归零且未钉住」**
 *                 （XBrush_texturePoolTrim）：时间/容量/世代之类与
 *                 「是否还有存活所有者」无关的判据都会悬垂，禁止。
 *                 回收条目进入空闲链复用（块地址稳定），载荷像素数据
 *                 立即释放；同内容再登记优先复用空闲槽。
 *               - **生产消费点（Trim 映射）**：除应用层显式调用外，
 *                 `XBrush_setTexture`/`setTextureImage` 在**登记分配失败**
 *                 时会先自动 Trim 再重试登记（真实回收路径，正常路径
 *                 不动池）；统计 m_autoTrimCalls 可观测。
 *             - **线程**：池表无锁，全部入口只在 GUI 线程调用（与既有
 *               驻留池同口径）。
 * @note       模块开关：随 XGUI 公共头提供，无独立开关。本类型不依赖
 *             绘制器，可在无 XPainter 的裁剪配置下使用。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XBRUSH_H
#define XBRUSH_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XColor.h"
#include "XGeometry.h"

/** @brief 渐变/纹理句柄的前向声明（借用语义，定义见 XGradient.h/XPixmap.h）。 */
typedef struct XGradient XGradient;
typedef struct XPixmap XPixmap;
typedef struct XImage XImage;
typedef struct XPainter XPainter;

/** @brief 仿射变换（与 XImage.h 的 XImageTransform 同布局；此处前置声明避免
 *         画刷头反向依赖图像模块——使用处包含 XImage.h 即可互操作）。 */
typedef struct XBrushTransform
{
    float m11, m12, m21, m22; /**< 线性部分。 */
    float dx, dy;             /**< 平移部分。 */
    float m13, m23, m33;      /**< 透视/齐次系数；仿射时 0/0/1。 */
} XBrushTransform;

/**
 * @brief 画刷样式（对标 Qt 6.8 Qt::BrushStyle，数值一致）。
 */
typedef enum XBrushStyle
{
    XBrushStyle_NoBrush = 0,                  /**< 不填充（对标 NoBrush）。 */
    XBrushStyle_SolidPattern = 1,             /**< 纯色（对标 SolidPattern）。 */
    XBrushStyle_Dense1Pattern = 2,            /**< 12.5% 密度（对标 Dense1Pattern）。 */
    XBrushStyle_Dense2Pattern = 3,            /**< 25% 密度。 */
    XBrushStyle_Dense3Pattern = 4,            /**< 37.5% 密度。 */
    XBrushStyle_Dense4Pattern = 5,            /**< 50% 密度。 */
    XBrushStyle_Dense5Pattern = 6,            /**< 62.5% 密度。 */
    XBrushStyle_Dense6Pattern = 7,            /**< 75% 密度。 */
    XBrushStyle_Dense7Pattern = 8,            /**< 87.5% 密度。 */
    XBrushStyle_HorPattern = 9,               /**< 水平线（对标 HorPattern）。 */
    XBrushStyle_VerPattern = 10,              /**< 垂直线（对标 VerPattern）。 */
    XBrushStyle_CrossPattern = 11,            /**< 十字线（对标 CrossPattern）。 */
    XBrushStyle_BDiagPattern = 12,            /**< 反斜线（对标 BDiagPattern）。 */
    XBrushStyle_FDiagPattern = 13,            /**< 正斜线（对标 FDiagPattern）。 */
    XBrushStyle_DiagCrossPattern = 14,        /**< 交叉斜线（对标 DiagCrossPattern）。 */
    XBrushStyle_LinearGradientPattern = 15,   /**< 线性渐变（对标 LinearGradientPattern）。 */
    XBrushStyle_RadialGradientPattern = 16,   /**< 径向渐变（对标 RadialGradientPattern）。 */
    XBrushStyle_ConicalGradientPattern = 17,  /**< 锥形渐变（对标 ConicalGradientPattern）。 */
    XBrushStyle_TexturePattern = 24           /**< 纹理（对标 TexturePattern）。 */
} XBrushStyle;

/** @brief 画刷值类型：8 字节句柄；所有权经 copy/release 显式记账。 */
typedef struct XBrush
{
    const struct XBrushData* m_data; /**< 常驻数据块（只读共享；NULL=NoBrush）。 */
} XBrush;

/**
 * @brief      创建 NoBrush 画刷（对标 QBrush()）。
 * @details    返回空句柄（m_data=NULL），所有读取接口按 NoBrush 语义回退：
 *             样式=NoBrush、颜色=不透明黑、渐变/纹理=NULL、变换=单位阵。
 *             创建函数返回的句柄是**借用起点**（不自动记账）；需要独立
 *             所有权时用 XBrush_copy 建立。
 * @return     画刷值；不分配堆内存。
 */
XBrush XBrush_create(void);
/**
 * @brief      按样式创建画刷（对标 QBrush(Qt::BrushStyle)）。
 * @details    返回借用句柄（未记账）；长期持有请 XBrush_copy。
 * @param      style 画刷样式（XBrushStyle）。
 * @return     画刷值；颜色为默认不透明黑。
 */
XBrush XBrush_create_style(XBrushStyle style);
/**
 * @brief      按颜色与样式创建画刷（对标 QBrush(const QColor&, Qt::BrushStyle)）。
 * @details    返回借用句柄（未记账）；长期持有请 XBrush_copy。
 * @param      color 画刷颜色（SolidPattern 下即填充色）。
 * @param      style 画刷样式；常用 XBrushStyle_SolidPattern。
 * @return     画刷值；句柄来自驻留池。
 */
XBrush XBrush_create_color(XColor color, XBrushStyle style);
/**
 * @brief      初始化嵌入式画刷为 NoBrush（对标默认构造）。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XBrush_init(XBrush* self);
/**
 * @brief      反初始化画刷（对标析构）。
 * @details    copy/release 契约的析构侧：撤销本句柄对纹理池条目持有的
 *             一份所有者（`xbrush_tex_dispose`；借用句柄/重复释放/条目已
 *             回收时为空操作），再清空句柄。池内数据本身交给
 *             XBrush_texturePoolTrim 按计数归零回收——本函数**不会**立即
 *             释放池条目（其他所有者副本可能仍在用）。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XBrush_deinit(XBrush* self);
/**
 * @brief      拷贝画刷（对标拷贝构造/赋值，qbrush.cpp:595-605）。
 * @details    copy/release 契约的赋值侧，**不是**裸句柄拷贝：
 *             先释放 dest 旧值持有的一份所有者，再对 src 的纹理条目
 *             retain 一份（自赋值按 Qt 早退）。源对象生命周期不受影响。
 *             注意：结构体赋值（`b2 = b1`）是**借用别名**，不记账；
 *             需要独立所有权（长寿命存储）时必须调用本函数，销毁时配对
 *             XBrush_deinit。
 * @param      dest 目标画刷；可为 NULL（无操作）。须是已初始化对象。
 * @param      src 源画刷；NULL 时目标置 NoBrush（并释放旧份额）。
 * @return     无返回值。
 */
void XBrush_copy(XBrush* dest, const XBrush* src);
/**
 * @brief      交换两个画刷（对标 QBrush::swap）。
 * @param      a 画刷 A；可为 NULL（无操作）。
 * @param      b 画刷 B；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XBrush_swap(XBrush* a, XBrush* b);

/**
 * @brief      查询画刷样式（对标 style）。
 * @param      self 目标画刷；可为 NULL。
 * @return     样式枚举；NULL 或 NoBrush 返回 XBrushStyle_NoBrush。
 */
XBrushStyle XBrush_style(const XBrush* self);
/**
 * @brief      设置画刷样式（对标 setStyle）。
 * @details    值语义：生成并挂接新句柄，不影响共享同一数据的其他画刷。
 *             对齐 Qt 6.8 `QBrush::setStyle` → `detach(newStyle)`
 *             （qbrush.cpp:550-600）：切到**非纹理**样式时走的是全新
 *             QBrushData（只携带 style/color/transform）⇒ 纹理与纹理
 *             图像载荷随之释放——本实现把新描述的纹理槽清空（池条目
 *             本身仍驻留，由显式引用计数/Trim 管理回收）。同样式重复
 *             设置按 Qt 早退（qbrush.cpp:653-661 `d->style == style`）。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @param      style 新样式（XBrushStyle）。
 * @return     无返回值。
 */
void XBrush_setStyle(XBrush* self, XBrushStyle style);
/**
 * @brief      查询画刷颜色（对标 color）。
 * @param      self 目标画刷；可为 NULL。
 * @return     颜色值；NULL/NoBrush 返回不透明黑。
 */
XColor XBrush_color(const XBrush* self);
/**
 * @brief      设置画刷颜色（对标 setColor）。
 * @details    SolidPattern 下即填充色；渐变样式下作为渐变外的回退色。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @param      color 新颜色值。
 * @return     无返回值。
 */
void XBrush_setColor(XBrush* self, XColor color);
/**
 * @brief      查询渐变（对标 gradient）。
 * @param      self 目标画刷；可为 NULL。
 * @return     渐变借用指针；未设置返回 NULL。
 * @warning    返回值不归画刷所有，调用方不得释放。
 */
const XGradient* XBrush_gradient(const XBrush* self);
/**
 * @brief      设置渐变（对标 setGradient）。
 * @details    拥有语义：渐变按值拷入常驻池并去重，调用方可在设置后释放
 *             源对象；设置后样式自动切到 LinearGradientPattern。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @param      gradient 渐变源指针；NULL 表示清除渐变。
 * @return     无返回值。
 */
void XBrush_setGradient(XBrush* self, const XGradient* gradient);
/**
 * @brief      查询纹理（对标 texture）。
 * @details    对齐 Qt 6.8 `QBrush::texture()`（qbrush.cpp:709-713）：
 *             **只在 style==TexturePattern 时返回纹理**，否则返回 NULL
 *             （Qt 返回空 QPixmap）。此外，条目被 Trim 回收（copy 计数
 *             归零且未钉住）后本函数也返回 NULL——绝不返回
 *             指向已回收载荷的悬垂指针。
 * @param      self 目标画刷；可为 NULL。
 * @return     纹理借用指针；未设置/样式非纹理/条目已回收返回 NULL。
 *             内容相同的纹理去重后可能返回同一指针（归属池内同一只读
 *             副本）。
 * @warning    返回值不归画刷所有，调用方不得释放；生存期到**下一次
 *             XBrush_texturePoolTrim()** 为止（经 XBrush_copy 记账的所有者
 *             画刷与钉住条目不受 Trim 影响）。
 */
const XPixmap* XBrush_texture(const XBrush* self);
/**
 * @brief      设置纹理（对标 setTexture）。
 * @details    拥有语义：纹理拷入纹理归属池（XPixmap 内部像素数据为引用
 *             计数，拷贝即 COW），调用方可在设置后释放源对象；设置后样式
 *             自动切到 TexturePattern，并清除纹理图像槽。
 *             归属池按「来源身份 + 内容」去重（对齐 QBrush 的隐式共享）：
 *             同一 XPixmap 反复设置（指针 + 平台数据序列号相同）直接复用
 *             已有副本、零分配；不同 XPixmap 但像素内容相同（尺寸/格式/
 *             DPR/颜色表/逐行像素指纹一致）共用同一份只读副本。
 *             池条目随进程级常驻池存活（与画刷数据池同生命周期），
 *             重复设置不再产生线性堆增长；条目数与块表**没有上限**
 *             （倍增扩容），>256 种不同纹理各占独立条目、互不串图。
 *             `QBrush::setTexture` 的空值分支（判据是 `pixmap.isNull()`，
 *             不是「指针为空」；qbrush.cpp:726-736 `detach(Qt::NoBrush)`）
 *             把样式置 NoBrush 且不登记条目——即传 NULL **或** 空像素图
 *             （XPixmap_isNull，例如只 XPixmap_init 未装载）都落 NoBrush
 *             （旧实现保留旧样式，与 Qt 不符）。
 * @note       setTexture 自动 detach：本句柄对旧纹理持有的一份所有者
 *             （若有）先被撤销，再登记新条目；旧条目在无其他所有者/
 *             钉住时可由 XBrush_texturePoolTrim() 回收。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @param      texture 纹理源指针；NULL 或空像素图表示清除（样式置 NoBrush）。
 * @return     无返回值。
 */
void XBrush_setTexture(XBrush* self, const XPixmap* texture);
/**
 * @brief      查询纹理图像（对标 textureImage）。
 * @details    对齐 Qt 6.8 `QBrush::textureImage()`（qbrush.cpp:750-754）：
 *             **只在 style==TexturePattern 时返回图像**，否则返回 NULL
 *             （Qt 返回空 QImage）。条目被 Trim 回收后同样返回 NULL。
 * @param      self 目标画刷；可为 NULL。
 * @return     纹理图像借用指针；未显式设置图像/样式非纹理/条目已回收
 *             返回 NULL。
 * @warning    返回值不归画刷所有，调用方不得释放；生存期到**下一次
 *             XBrush_texturePoolTrim()** 为止（经 XBrush_copy 记账的所有者
 *             画刷与钉住条目不受 Trim 影响）。
 */
const XImage* XBrush_textureImage(const XBrush* self);
/**
 * @brief      设置纹理图像（对标 setTextureImage）。
 * @details    **拥有语义（B5 key=brushcontract 起改为池内拥有副本）**：
 *             图像按内容指纹去重后拷入纹理池条目（XImage 像素数据为
 *             引用计数 COW 副本），调用方可在设置后立即释放源图像——
 *             池内副本继续有效，画刷条目不再保存调用方对象的裸指针
 *             （旧实现是借用槽，源释放后条目悬垂）。设置后样式自动切
 *             到 TexturePattern，并清除 XPixmap 纹理槽（两者互斥）。
 *             传 NULL 或空图像（XImage_isNull）时按 Qt 6.8
 *             （qbrush.cpp:774-784，判据 `image.isNull()`）把样式置
 *             NoBrush 并清空图像槽。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @param      image 纹理图像源指针；NULL 或空图像表示清除（样式置 NoBrush）。
 * @return     无返回值。
 */
void XBrush_setTextureImage(XBrush* self, const XImage* image);

/**
 * @brief      纹理归属池的运行期统计快照（诊断/回归用）。
 * @details    纹理归属池是进程级常驻表：XBrush_setTexture/setTextureImage
 *             为每种「来源身份或内容」登记一条只读副本（三级去重见上），
 *             块指针表按倍增扩容（无上限）。本结构暴露当前规模、引用
 *             计数分布与去重命中次数，供压测/回归断言「条目各自独立、
 *             重复设置不增长、Trim 只回收归零条目」。字段全部尾部追加
 *             顺序排列（新增字段只能加在末尾，回归锁按名取用）。
 * @return     统计快照（按值返回；不分配内存）。
 */
typedef struct XBrushTexturePoolStats
{
    int m_entryCount;          /**< 活跃条目数（未回收的 XPixmap+XImage 载荷合计）。 */
    int m_chunkCount;          /**< 已分配条目块数（每块固定条数，内部实现）。 */
    int m_chunkTableCapacity;  /**< 块指针表容量（倍增；≥ m_chunkCount）。 */
    uint64_t m_dedupeHits;     /**< 命中已有条目（零拷贝复用）的设置次数。 */
    /* —— B5（key=brushcontract）尾部追加：Trim/引用计数观测 —— */
    int m_pixmapEntryCount;    /**< 活跃 XPixmap 载荷条目数（≤ m_entryCount）。 */
    int m_imageEntryCount;     /**< 活跃 XImage 载荷条目数。 */
    int m_retainedEntryCount;  /**< copy 计数 >0 的活跃条目数（所有者持有中）。 */
    int m_freeSlotCount;       /**< 已回收待复用的空闲槽位数（Trim 产物）。 */
    uint64_t m_retainCalls;    /**< copy/release 记账 +1 累计次数（copy 侧）。 */
    uint64_t m_releaseCalls;   /**< copy/release 记账 -1 累计次数（deinit 侧）。 */
    uint64_t m_trimReclaims;   /**< XBrush_texturePoolTrim 累计回收条数。 */
    int m_refsMax;             /**< 活跃条目中的最大计数（分布上界）。 */
    uint64_t m_refsSum;        /**< 活跃条目计数之和（≈所有者句柄总数）。 */
    int m_pinnedEntryCount;    /**< 钉住的活跃条目数（XPalette 等值语义容器）。 */
    uint64_t m_autoTrimCalls;  /**< 登记分配失败触发的自动 Trim 次数（生产消费点）。 */
} XBrushTexturePoolStats;
/**
 * @brief      取纹理归属池统计快照（对标无；本库诊断扩展）。
 * @return     当前统计；m_entryCount 等规模字段随 Trim 回收**可下降**，
 *             m_dedupeHits/m_retainCalls/m_releaseCalls/m_trimReclaims
 *             只增。
 */
XBrushTexturePoolStats XBrush_texturePoolStats(void);
/**
 * @brief      把画刷当前引用的纹理池条目钉住（对标无；本库扩展）。
 * @details    供**值语义容器**（XPalette 的 m_colors 矩阵随 XStyleOption
 *             整体结构体拷贝、无析构钩子，copy/release 记账无法闭合）
 *             使用：钉住后条目免于 Trim 回收，容器及其值副本的纹理永不
 *             退化；代价是被钉条目常驻（钉住不可撤销）。普通长寿命存储
 *             点应使用 XBrush_copy/XBrush_deinit，不要用本函数。
 * @param      self 目标画刷；NULL 或无纹理/条目已回收时无操作。
 * @return     实际钉住返回 true；无可钉条目返回 false。
 */
bool XBrush_texturePoolPinBrush(const XBrush* self);
/**
 * @brief      回收纹理池中计数归零且未钉住的条目（对标无；本库扩展）。
 * @details    遍历池条目，把「活跃且 m_refs==0 且 m_pins==0」的条目载荷
 *             立即释放（像素数据解引用回收、堆计数回落），条目槽进入
 *             空闲链供后续登记复用；被回收条目在借用画刷侧的表现是
 *             XBrush_texture()/textureImage() 返回 NULL（绘制回退无
 *             纹理），**绝不悬垂**。所有者句柄（XBrush_copy 记账）与钉住
 *             条目跳过。触发判据只有「计数归零且未钉住」一条——时间/
 *             容量/世代等与存活所有者无关的判据都会悬垂存活画刷，见文件头。
 * @return     本次实际回收的条目数（≥0）。
 */
int XBrush_texturePoolTrim(void);
/**
 * @brief      分离共享数据（对标 detach）。
 * @details    常驻池数据本身只读共享、无写时复制需求，本函数为空操作；
 *             提供入口只为对齐 Qt 调用习惯。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XBrush_detach(XBrush* self);
/**
 * @brief      查询变换（对标 transform）。
 * @param      self 目标画刷；可为 NULL。
 * @return     变换矩阵；NULL/未设置返回单位阵。
 */
XBrushTransform XBrush_transform(const XBrush* self);
/**
 * @brief      设置变换（对标 setTransform）。
 * @param      self 目标画刷；可为 NULL（无操作）。
 * @param      transform 新变换；NULL 复位为单位阵。
 * @return     无返回值。
 */
void XBrush_setTransform(XBrush* self, const XBrushTransform* transform);

/**
 * @brief      查询是否不透明（对标 isOpaque）。
 * @details    仅 SolidPattern 且 alpha=255 判定为不透明；带纹理（位图或
 *             图像）一律按可能含透明像素返回 false（保守策略）。
 * @param      self 目标画刷；可为 NULL。
 * @return     不透明返回 true；NULL/NoBrush/带纹理返回 false。
 */
bool XBrush_isOpaque(const XBrush* self);
/**
 * @brief      比较两个画刷是否相等（对标 operator==）。
 * @details    逐字段比较样式、颜色、渐变指针、纹理指针与变换矩阵。
 *             纹理指针是**归属池内**的只读副本指针（共享粒度等价 QBrush
 *             的共享数据指针）：内容相同的两张纹理去重后共用同一指针，
 *             故「纹理内容相等」的画刷判为相等。
 * @param      a 画刷 A；可为 NULL。
 * @param      b 画刷 B；可为 NULL。
 * @return     相等返回 true；同一对象或均为空句柄也返回 true。
 */
bool XBrush_isEqual(const XBrush* a, const XBrush* b);
/**
 * @brief      查询是否独占数据（对标 isDetached）。
 * @details    常驻池数据只读共享，永无独占态，恒返回 false。
 * @param      self 目标画刷；可为 NULL。
 * @return     恒为 false。
 */
bool XBrush_isDetached(const XBrush* self);

/**
 * @brief      将画刷应用到绘制器（对标 QPainter::setBrush）。
 * @details    纯色走 setBrush；渐变把 XGradient 停止点转为 XPainterGradient
 *             并切到对应渐变样式；NoBrush 关闭填充；纹理暂回退纯色。
 *             XGui 的 XGradient 基类不带几何参数，渐变几何按目标矩形
 *             生成（线性：上→下；径向：矩形中心+短边半径；锥形：矩形中心）。
 * @param      self 画刷；NULL 视为 NoBrush。
 * @param      painter 目标绘制器；NULL 无操作。
 * @param      rect 目标矩形（渐变几何基准）；NULL 按 (0,0,1,1) 处理。
 * @return     无返回值。
 */
void XBrush_applyToPainter(const XBrush* self, XPainter* painter, const XRect* rect);

#ifdef __cplusplus
}
#endif
#endif /* XGUI_ON */

#endif /* XBRUSH_H */
