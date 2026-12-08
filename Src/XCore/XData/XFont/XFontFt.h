/******************************************************************************
 * @file       XFontFt.h
 * @brief      XFont FreeType 文件后端（阶段二 ft2 provider）。
 * @author     XinYueC 团队
 * @note       阶段二设计 out/xfont_ft_phase2/design.md §1.2/§2.2/§3：
 *             FT_Library 进程单例（所有权收敛在本模块）、外挂
 *             .ttf/.otf/.ttc 候选解析、按家族一槽的静态 face、
 *             family→face+当前字号模型（遗留-1 P0 重构：字号切换
 *             FT_Set_Char_Size，face 进程期不重建）、像素→设计单位
 *             闭合回路。P2.3 的 XFontOutlineFace m_ft 分支与 P2.4 的
 *             XFont_face 接线是本模块的既定消费点。
 ******************************************************************************/
#ifndef XFONTFT_H
#define XFONTFT_H

#if XFONT_FREETYPE_ON

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "XFontFace.h"
#include "XFontOutlineFace.h"

#if XFONT_FT_ON
#include <ft2build.h>
#include FT_FREETYPE_H

/**
 * @brief FT_Library 进程单例访问器（懒初始化 + 失败永久锁存）。
 * @details 初始化失败置模块级锁存、此后恒返回 NULL，永不重试；
 *          单 UI 线程模型不加锁（同 XPainter.c 论证）。
 * @warning 红线（§2.2）：任何调用方不得 FT_Done_FreeType——painter
 *          光栅化与家族槽 FT_Face 共享同一库实例，Done 库即令槽内
 *          全部 face 悬空（UAF）。全工程零调用点为门禁。
 * @return 库句柄；初始化失败后恒为 NULL。
 */
FT_Library XFontFt_library(void);

/** @brief FreeType 内存桥统计（自库初始化起累计）：count=分配次数、
 *         bytes=累计请求字节、peak=live 峰值近似（分配侧累计）。 */
void XFontFt_memStat(long* count, long* bytes, long* peak);
/** @brief 长期/临时双路分流统计（2026-10-11）：tempCount/tempBytes=
 *         临时态（FT_Load_Glyph 字形 scratch）分配次数/字节合计；
 *         tempSmallCount=其中 ≤256B 真落 MultiPool 固定档的小块次数；
 *         tempLargeBytes=>256B 回落系统堆的大块字节。 */
void XFontFt_memStatSplit(long* tempCount, long* tempBytes,
                          long* tempSmallCount, long* tempLargeBytes);
/** @brief 临时块尺寸直方图报告（512B 档定夺测量脚手架）：逐箱
 *         count/bytes/livePeak，另报 realloc 次数（扩容补记）。 */
void XFontFt_histReport(void (*emit)(const char* line));
long XFontFt_memFreeCount(void);
#endif /* XFONT_FT_ON */

/* [已移除 2026-10-07] XFontFt_providerActive：env XFONT_PROVIDER 运行期
 * 选边（ft2/xfo1 双档）随 XFO1 实现删除——FT 为唯一轮廓字实现，
 * XFont_face 无条件先探 FT 文件，失败落位图回退。 */

/**
 * @brief 家族槽/字号切换计数器（遗留-1 P0 取证口径，单 UI 线程无锁）。
 * @details m_faceCreates = 全后端 FT_New_Memory_Face 成功次数，重构后
 *          恒等于家族槽数（face 常驻，字号切换零重建）；m_charSizeSets
 *          与 m_charSizeSkips = 字号切换两去路（26.6 直设值变/不变）；
 *          m_glyphLoads = FT_Load_Glyph 成功次数；m_glyphNoHintLoads =
 *          其中走小字号 NO_HINTING 分档的次数（遗留-2：px < 
 *          XFONT_FT_HINT_MIN_PX 的加载子集，m_glyphLoads ≥ 本值）。
 *          证据工具（巡检/stress harness）据此断言「换入换出已消除」
 *          与「分档只落 load_flags」。
 */
typedef struct XFontFtStats
{
    uint64_t m_familyFills;   /**< 家族槽装载次数（=blob 整读次数）。 */
    uint64_t m_faceCreates;   /**< FT_New_Memory_Face 成功次数（=家族数）。 */
    uint64_t m_charSizeSets;  /**< FT_Set_Char_Size 成功次数（字号变更）。 */
    uint64_t m_charSizeSkips; /**< 字号未变、零 FT 调用直返次数。 */
    uint64_t m_glyphLoads;    /**< FT_Load_Glyph 成功次数。 */
    uint64_t m_glyphNoHintLoads; /**< 其中小字号 NO_HINTING 分档次数。 */
} XFontFtStats;

/**
 * @brief 读取上述计数器快照（模块未编入 face 部分时全零）。
 */
void XFontFt_stats(XFontFtStats* out);

/**
 * @brief FT 文件后端全局度量（Info 虚函数供值，免字号，hhea 口径 §2.3）。
 * @param font 字体属性对象；只消费家族名。
 * @param info 输出 unitsPerEm/ascent/descent/lineGap（设计单位）。
 * @return 家族解析成功返回 true；缺文件/魔数不符/解析失败（锁存）/
 *         家族槽满/init 失败返回 false——调用方按 §3.2 落回退链。
 */
bool XFontFt_fileInfo(const XFont* font, XFontOutlineInfo* info);

/**
 * @brief FT 文件后端按旧槽加载字形（无字号载体，语义 = scale 1.0，§2.1）。
 * @details P2.3 的 VXFontOutlineFace_loadGlyph m_ft 分支消费。
 */
bool XFontFt_fileLoadGlyph(const XFont* font, uint32_t codepoint,
                           XFontOutlineGlyphMetrics* metrics,
                           const XFontOutlineSink* sink);

/**
 * @brief FT 文件后端按 float scale（=target_px/unitsPerEm）加载字形。
 * @details §1.2 闭合回路的 FT 侧入口：px26_6 = round(upem*scale*64)
 *          （double 域）直设 FT_Set_Char_Size，hinted 26.6 像素轮廓除以
 *          同一字号换算回设计单位供货；painter 端乘同一 scale 逐位复原
 *          hinted 像素几何。P2.3 的新虚槽 LoadOutlineGlyphScaled 消费；
 *          scale <= 0 或非有限视为非法返回 false。
 */
bool XFontFt_fileLoadGlyphScaled(const XFont* font, float scale,
                                 uint32_t codepoint,
                                 XFontOutlineGlyphMetrics* metrics,
                                 const XFontOutlineSink* sink);

/**
 * @brief 返回 family 对应家族槽的静态 face（§2.1/§2.2）。
 * @details 家族槽只增不复用，face 指针进程期永稳（painter 各缓存的
 *          家族身份锚）。仅返回已解析槽位，不做解析——调用方须先经
 *          XFontFt_fileInfo 成功（P2.4 接线次序），未解析返回 NULL。
 */
const XFontFace* XFontFt_fileFace(const char* family);

/**
 * @brief 家族槽 FT face 的「最大字符步进」（整像素；Qt QFontMetrics::maxWidth
 *        的引擎来源）。
 * @details 对标链：QFontMetrics::maxWidth() = `qRound(engine->maxCharWidth())`
 *          （qfontmetrics.cpp:366-371），而 FT 引擎的 maxCharWidth 就是
 *          `QFixed::fromFixed(metrics.max_advance)`（qfontengine_ft.cpp:
 *          2269-2275）；`metrics.max_advance` 由捆绑 FreeType 按
 *          `FT_PIX_ROUND(face->max_advance_width × x_scale)` 算
 *          （Library/freetype/src/base/ftobjs.c:3193），
 *          `face->max_advance_width` 即 sfnt 装载自 hhea 的
 *          `advanceWidthMax`（Library/freetype/src/sfnt/sfobjs.c:1412-1413）。
 *          故本入口是 Qt 该属性的**真值通道**。
 *
 *          **为什么必须读 face 而不能扫字符样本（2026-11-26 实测，
 *          捆绑字体 Library/XFont/XFontOutlineCommon.otf = Noto Sans
 *          CJK SC，unitsPerEm = 1000）**：
 *          - `hhea.advanceWidthMax` = **3000**（= 3em）；
 *          - FT_Set_Char_Size 到 12px ⇒ `size->metrics.max_advance`
 *            = 2304/64 = **36.000px**；32px ⇒ **96.000px**；
 *          - 该 3em 字形（glyph 13607）**没有任何 Unicode 码点映射到它**
 *            （FT_Get_Char_Index 全平面 0..0x10FFFF 扫描零命中，属 GSUB /
 *            连字专用字形）⇒ 逐字符采样（ASCII/CJK 代表样本）最多只能
 *            取到 1em，永远拿不到真值（差 3 倍）。
 *          这正是 XHeaderView.minimumSectionSize 缺省必须走本入口的原因。
 *
 *          实现约束：字号切换复用家族槽既有字号点 XFontFt_slotFaceForSize
 *          （与字形加载同一条 FT_Set_Char_Size，不另建一套）；不加全局
 *          状态、不改既有一切函数行为（唯一副作用 = 家族槽当前字号被切到
 *          pixelSize，等价于随后在该字号加载一个字形）。
 *
 * @param font 字体属性对象（只消费家族名/字重；NULL = 默认家族）。字号
 *        **不**从 font 取：点/像素字号换算（含 DPI 守卫）是 XGui 的
 *        XPainter 职责，XCore 字体模块不得反查 XGui。
 * @param pixelSize 目标像素字号（调用方按 painter 的换算链给出；> 0，
 *        上限 32767 = 26.6 安全域内）。
 * @param outPx 输出：整像素最大步进（qRound 口径，同
 *        QFontMetrics::maxWidth）。**失败时不写**（保持调用前值）。
 * @return 家族槽 face 可用且度量读取成功返回 true；字号/outPx 非法、
 *         家族落位图回退（非 FT 家族槽）或缺字体文件返回 false
 *         （调用方回落自身度量通道）。
 */
bool XFontFt_fileMaxAdvance(const XFont* font, int pixelSize, int* outPx);

/**
 * @brief 小字号 hint 分档阈值（XFONT_FT_HINT_MIN_PX，env 可覆写）。
 * @details XPainter SW-AA 网格对齐（sink X 吸附 + 塌缩竖笔修复遍）
 *          与 FT 加载档共用同一字号边界：< 阈值走免吸附/免 hint 的
 *          纯反走样保笔路径。2026-10-08 真屏 12px「即」右卩蒸发根修
 *          接线：sub-1px 竖笔两缘在 X 吸附下撞同一半整列，修复遍
 *          判据未覆盖该形态，13px 门槛下 SW-AA 不再吸附（亚像素竖笔
 *          交 ftgrays AA + γ 提亮呈现）。
 */
uint32_t XFontFt_hintMinPx(void);

/** @brief DPR 渲染层 hint 分档接管阈值（px；≥此值全字号免 hint 的
 *         语义由调用方用超大值表达，如 XFONT_FT_HINT_MIN_PX_NEVER）。
 *  @details 【实验态·休眠（2026-11-12 扫描整改按实际状态改写）】生产树
 *           当前**无调用点**：唯一预设调用点是 XBackingStore_resize 的
 *           DPR 首配接管，因安卓 1.5 密度实测接管伴随文字大面积缺失
 *           （2026-11-09 三轮回退，单变量摘除定位）已整段注释停用——
 *           接管意图与待办的带日志 A/B 重验见 XFontFt.c 接管注释。
 *           非对齐声明：Qt 6.8 无 DPR→hint 联动（hintingPreference 是
 *           逐字体字段，qfont.cpp/qfontengine_ft.cpp）——「对齐 Skia/
 *           Qt hidpi 无 hint」是本实验的**动机**（LIGHT 竖向 grid-fit
 *           在 outline 域整数化竖笔、同屏对照系统文字实测偏重），不是
 *           对齐事实，不得当对齐口径引用。
 *           @warning 缓存键陷阱已补齐（2026-11-14 B-1）：XPainter
 *           字形 alpha/路径缓存键（painterOutlineCacheKey）现含
 *           **bit29 免 hint 档位**、步进缓存键（painterGlyphScaleKey）
 *           现含 **bit0 档位**（数值域 ×2 留位——upem 非 2 幂时
 *           scale*65536 可为奇，bit0 直 OR 会串档，步进缓存因此一次
 *           冷启动），档位判定与 slotLoadGlyph 单源共用
 *           XFontFt_noHintTierForScale/ForFace——运行期变更本阈值时，
 *           跨阈值字号自动换键重光栅/重算步进，热缓存不再供给旧档位
 *           字形（这正是三轮回退当初「文字大面积缺失」的同族成因，
 *           已消除三缓存上的暴露面）。**启用本接管仍待安卓 1.5 密度
 *           真机 A/B**（三轮回退尚未归因复验；XBackingStore 预设调用
 *           点已随 2026-11-12 扫描 P2#15 整段摘除——探针零残留，重验
 *           时须重新接线）。env
 *           XFONT_FT_HINT_MIN_PX 显式合法值优先于本接管（bisect 保留）。
 *           入参口径：负值=清除接管；上限钳到 UINT32_MAX>>6（消费点
 *           hintMinPx<<6 的 26.6 定点回绕边界，XFontFt.c slotLoadGlyph
 *           noHint 判据）。 */
void XFontFt_setHintMinPxOverride(long minPx);

/** @brief 「全字号免 hint」接管值（XFontFt_setHintMinPxOverride 入参）。 */
#define XFONT_FT_HINT_MIN_PX_NEVER 100000L

/**
 * @brief hint 档位判据（单源）：给定字号（scale×unitsPerEm）是否落
 *        「小字号免 hint」档（走 FT_LOAD_NO_HINTING 加载）。
 * @details 与 XFontFt.c slotLoadGlyph 的 noHint 判定**同一函数**：
 *          px26_6 = round(upem*scale*64)（§1.2 字号复原），noHint =
 *          hintMinPx != 0 && px26_6 < (hintMinPx << 6)（26.6 定点
 *          比较，无浮点取整歧义）。XPainter 的字形 alpha/路径缓存键
 *          据此携带档位（2026-11-14 B-1 键位补齐）——阈值（env/
 *          接管）改动时加载档与缓存键档永不漂移。
 * @param unitsPerEm 字族 unitsPerEm（0 视为非法，恒回 false）。
 * @param scale 目标 scale（=target_px/unitsPerEm，>0 且有限）。
 * @return true=免 hint 档（键 bit29 置位）；false=有 hint 档/入参
 *         非法（字号非法＝加载本就失败，不产生缓存条目）。
 */
bool XFontFt_noHintTierForScale(uint32_t unitsPerEm, float scale);

/**
 * @brief hint 档位判据（painter 消费口）：按家族槽 face 反查
 *        unitsPerEm 后走 XFontFt_noHintTierForScale。
 * @details 家族槽 face 指针进程期永稳（XFontFt.h §2.2），按指针反查
 *          槽位，O(家族槽数) 指针比较、零字符串操作——与逐字形调用
 *          XFontFt_fileInfo 的 ensureFamilyWeighted 探测链（strcmp/
 *          可触发装载）区分开，painter 缓存键逐字形调用无探测成本。
 * @param face 家族槽 face（XFontFt_fileFace 所返；非 FT 家族槽的
 *        face——静态 provider 轮廓 face/点阵 face——无 FT hint 分档，
 *        恒回 false，键位恒 0 与旧键一致）；NULL 同。
 * @param scale 目标 scale（>0 且有限；painter 传本次加载实际用的
 *        scale——alpha 缓存路径传 rasterScale，路径缓存传逻辑 scale）。
 * @return true=免 hint 档；false=有 hint 档/入参非法/非家族槽 face。
 */
bool XFontFt_noHintTierForFace(const XFontFace* face, float scale);

#ifdef __cplusplus
}
#endif

#endif /* XFONT_FREETYPE_ON */

#endif /* XFONTFT_H */
