#if XGUI_ON

#include "XChartView.h"
#include "XStringUtils.h"

#include "XAlgorithm.h"
#include "XAbstractSeries.h"
#include "XString.h"
#include "XValueAxis.h"
#include "XLineSeries.h"
#include "XPieSeries.h"
#include "XBarSeries.h"
#include "XScatterSeries.h"
#include "XBoxPlotSeries.h"
#include "XCandlestickSeries.h"
#include "XLegend.h"
#include "XDateTimeAxis.h"
#include "XLogValueAxis.h"
#include "XCategoryAxis.h"
#include "XValueCategoryAxis.h"
#include "XDateTime.h"
#include "XAreaSeries.h"
#include "XSplineSeries.h"
#include "XMemory.h"
#include "XPainter.h"
#include "XWidget_Protected.h"
#include "XWindowEvent.h"
#if XGESTURE_ON
#include "XGestureEvent.h"
#include "XPinchGestureRecognizer.h"
#include "XPanGestureRecognizer.h"
#endif /* XGESTURE_ON */
/* 环境门控读取（XCHARTVIEW_PROFILE 计时、XGUI_CHART_DIRTY_CULL 回退与
 * XGUI_CHART_STATIC_CACHE 图例保留瓦片开关共用；各开关一次探测缓存，
 * 关闭路径近零开销）。 */
#include "XSystem.h"
#if XCHARTVIEW_PROFILE
/* Phase A 五段计时依赖：单调微秒时钟（XDateTime 纳秒换算）。 */
#include "XDateTime.h"
#endif /* XCHARTVIEW_PROFILE */
#include <math.h>

#if XCHARTS_ON

#define XCV_MARGIN_L   48
#define XCV_MARGIN_R   12
#define XCV_MARGIN_T   34
#define XCV_MARGIN_B   30

/** @brief 布局（前向声明，定义见下）。 */
static void xcv_layout(const XChartView* self, XRect* titleR,
                       XRect* plotR, XRect* legendR);

#if XCHARTVIEW_PROFILE
/* ==================== Phase A 渲染剖析（§10.2 五段计时） ==================== */

/**
 * @brief 五段耗时采样窗（进程级累计；§10.2 Phase A）。
 *
 * 五段口径：fp=入口指纹计算；blit=静态层 blit；rebuild=静态层重建
 * （STATIC_LAYER=0 或层不可用回退直画时为五件套直画耗时）；series=
 * 绘图区五类序列现绘；legend=图例+其余（clip 恢复/饼图/橡皮筋）。
 */
typedef struct XChartViewProfile
{
    int gate;             /**< 环境门控缓存：-1 未探测，0 关，1 开。 */
    int64_t windowStart;  /**< 采样窗起点（微秒；满 1 秒输出并清零）。 */
    int64_t fpUs;         /**< 指纹计算累计。 */
    int64_t blitUs;       /**< 静态层 blit 累计。 */
    int64_t rebuildUs;    /**< 静态层重建（或直画回退）累计。 */
    int64_t seriesUs;     /**< 序列绘制累计。 */
    int64_t legendUs;     /**< 图例+其余累计。 */
    int frames;           /**< 采样窗内帧数。 */
} XChartViewProfile;

static XChartViewProfile g_xcvProfile = {
    .gate = -1, .windowStart = 0, .fpUs = 0, .blitUs = 0,
    .rebuildUs = 0, .seriesUs = 0, .legendUs = 0, .frames = 0
};

/** @brief 运行期门控：XCHARTVIEW_PROFILE 环境变量非空且非 "0" 才计时
 *         输出（一次探测缓存；关闭时五段探针零输出、近零开销，不污染
 *         正常基准，§10.1 数据口径保持纯净）。 */
static bool xcv_profileEnabled(void)
{
    if (g_xcvProfile.gate < 0) {
        const char* env = XSystem_environment("XCHARTVIEW_PROFILE");
        g_xcvProfile.gate = (env && env[0] != '\0' && env[0] != '0') ? 1 : 0;
    }
    return g_xcvProfile.gate > 0;
}

/** @brief 单调微秒时间戳（与 demo 基准/GPU 剖析同源：XDateTime 纳秒换算）。 */
static int64_t xcv_profileNowUs(void)
{ return XDateTime_currentNSecsSinceEpoch() / 1000LL; }

/** @brief 累计一帧五段耗时；采样窗满 1 秒经 XPrintf 输出各段均值并清零。 */
static void xcv_profileFrame(int64_t fpUs, int64_t blitUs, int64_t rebuildUs,
                             int64_t seriesUs, int64_t legendUs)
{
    XChartViewProfile* p = &g_xcvProfile;
    int64_t now;
    int64_t interval;
    if (!xcv_profileEnabled()) return;
    now = xcv_profileNowUs();
    if (p->windowStart <= 0) p->windowStart = now;
    p->fpUs += fpUs;
    p->blitUs += blitUs;
    p->rebuildUs += rebuildUs;
    p->seriesUs += seriesUs;
    p->legendUs += legendUs;
    ++p->frames;
    interval = now - p->windowStart;
    if (interval >= 1000000 && p->frames > 0) {
        XPrintf("XChartProfile: fp=%dus blit=%dus rebuild=%dus "
                "series=%dus legend=%dus\n",
                (int)(p->fpUs / p->frames), (int)(p->blitUs / p->frames),
                (int)(p->rebuildUs / p->frames),
                (int)(p->seriesUs / p->frames),
                (int)(p->legendUs / p->frames));
        p->windowStart = 0;
        p->fpUs = 0;
        p->blitUs = 0;
        p->rebuildUs = 0;
        p->seriesUs = 0;
        p->legendUs = 0;
        p->frames = 0;
    }
}
/* 五段计时成对探针（仅在 xcv_renderToImage 内配合局部 profT 使用；
 * 关闭编译开关时退化为空操作，保证裁剪路径零代码生成）。 */
#define XCV_PROF_BEGIN() \
    do { if (xcv_profileEnabled()) profT = xcv_profileNowUs(); } while (0)
#define XCV_PROF_END(field) \
    do { if (profT >= 0) { \
             field += xcv_profileNowUs() - profT; \
             profT = -1; \
         } } while (0)
#else /* XCHARTVIEW_PROFILE */
#define XCV_PROF_BEGIN() do { } while (0)
#define XCV_PROF_END(field) do { (void)0; } while (0)
#endif /* XCHARTVIEW_PROFILE */

/** @brief series 段脏区剔除运行期开关（P0-5）：默认开；
 *         XGUI_CHART_DIRTY_CULL=0 回退为剔除前行为。
 * @note   一次探测缓存（-1 未探测）；GUI 主线程单写，同
 *         xcv_profileEnabled 纪律。 */
static int g_xcvDirtyCullGate = -1;

static bool xcv_dirtyCullEnabled(void)
{
    if (g_xcvDirtyCullGate < 0) {
        const char* env = XSystem_environment("XGUI_CHART_DIRTY_CULL");
        g_xcvDirtyCullGate =
            (env && env[0] == '0' && env[1] == '\0') ? 0 : 1;
    }
    return g_xcvDirtyCullGate > 0;
}

/** @brief 图例保留瓦片运行期开关（保留缓存一期，整帧 ≥250 线的结构性
 *         出路）：默认关；XGUI_CHART_STATIC_CACHE=1 才启用（新架构特性
 *         沿 XGPU_QUAD_BATCH 先例：环境开关、=1 才启用、一次探测缓存、
 *         GUI 主线程单写，同 xcv_dirtyCullEnabled 纪律）。
 * @note   开关只增能：命中贴瓦片、任何一步不满足回退既有逐项现绘
 *         （回退路径逐位=今天）；=0（默认）渲染路径与现状逐位一致，
 *         失效挂钩（updateChart/setChart）整段不编译。 */
static int g_xcvStaticCacheGate = -1;

static bool xcv_staticCacheEnabled(void)
{
    if (g_xcvStaticCacheGate < 0) {
        const char* env = XSystem_environment("XGUI_CHART_STATIC_CACHE");
        g_xcvStaticCacheGate =
            (env && env[0] == '1' && env[1] == '\0') ? 1 : 0;
    }
    return g_xcvStaticCacheGate > 0;
}

/* [F-wave root fix] Dependency-complete fingerprint gate (default ON;
 * XGUI_CHART_TILE_FP_COMPLETE=0 restores the legacy fingerprint byte
 * stream, i.e. the pre-fix invalidation behavior). Same one-probe latch
 * discipline as xcv_dirtyCullEnabled/xcv_staticCacheEnabled above.
 *
 * Rationale: the retained legend tile is only bitwise-safe while its hit
 * test keys on EVERY input xcv_paintLegend reads. The legacy fingerprint
 * hashed the requested font fields but not the RESOLVED face identity,
 * so XFontFace_register same-name replacement (an explicitly supported
 * operation, see XFontFace.h:208) swapped the raster source without
 * changing any hashed field and left stale glyphs in the tile. Mirror of
 * the third-night XGPU_GLYPH_HASH key completion (content dimensions +
 * generation identity): the painter's own glyphKey already includes the
 * face pointer (XPainter.c painterGpuDrawBitmapGlyph); the tile cache
 * now carries the same dependency via the shared fingerprint. */
static int g_xcvTileFpCompleteGate = -1;

static bool xcv_tileFpCompleteEnabled(void)
{
    if (g_xcvTileFpCompleteGate < 0) {
        const char* env = XSystem_environment("XGUI_CHART_TILE_FP_COMPLETE");
        g_xcvTileFpCompleteGate =
            (env && env[0] == '0' && env[1] == '\0') ? 0 : 1;
    }
    return g_xcvTileFpCompleteGate > 0;
}

static uint32_t xcv_color(const XChartView* self, XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)self);
    XColor c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)self; (void)role;
    return 0xFF000000u;
#endif
}

/** @brief 图表背景纯色（m_backgroundBrush 显式色，否则主题背景起点）。 */
static uint32_t xcv_backgroundColor(const XChartView* self)
{
    XChart* chart = self->m_chart;
    if (!chart) return 0xFFFFFFFFu;
    if (chart->m_backgroundBrush != 0)
        return chart->m_backgroundBrush;
    return chart->m_themeBgStart;
}

/** @brief 把主题背景渐变（或纯色）应用到画刷并填充矩形。
 * @param anchor 渐变锚定矩形（整控件区域；渐变按绝对坐标采样，局部
 *               脏区刷新时色带与全图绘制保持一致）。
 * @param fill   实际填充矩形（脏区求交后的小块；无脏区时等于 anchor）。 */
static void xcv_fillChartBackground(XChartView* self, XPainter* painter,
                                    const XRect* anchor, const XRect* fill)
{
    XChart* chart = self->m_chart;
    if (!chart) return;
    if (chart->m_backgroundBrush != 0) {
        XPainter_fillRect(painter, fill, chart->m_backgroundBrush);
        return;
    }
#if XPAINTER_BRUSH_ON
    if (chart->m_themeBgStart != chart->m_themeBgEnd) {
        XPainterGradient gradient;
        XPainterGradient_initLinear(&gradient, 0.0f, (float)anchor->y,
                                    0.0f, (float)(anchor->y + anchor->height));
        XPainterGradient_addStop(&gradient, 0.0f, chart->m_themeBgStart);
        XPainterGradient_addStop(&gradient, 1.0f, chart->m_themeBgEnd);
        XPainter_setBrushGradient(painter, &gradient);
        XPainter_fillRect_2(painter, fill);
        return;
    }
#endif /* XPAINTER_BRUSH_ON */
    XPainter_fillRect(painter, fill, chart->m_themeBgStart);
}

/** @brief 数字格式化（对标 presenter numberToString 默认 'g' 精度 6）。 */
static void xcv_formatNumber(char* buf, size_t size, double value)
{
    XSnprintf(buf, size, "%g", value);
}

/** @brief 应用标签字体（家族+磅字号；对标点标签/柱标签/饼标签字体）。 */
static void xcv_applyLabelFont(XPainter* painter, const XWidget* widget,
                               const char* family, int sizePts)
{
    XFont font = XWidget_font(widget);
    if (family && family[0] != '\0')
        XFont_setFamily(&font, family);
    if (sizePts > 0)
        XFont_setPointSize(&font, sizePts);
    XPainter_setFont(painter, &font);
    XClassDeinit((XClass*)&font);
}

/**
 * @brief 点标签格式化：替换 @xPoint/@yPoint（对标 QXYSeries 点标签）。
 *
 * @param buf  输出缓冲。
 * @param size 缓冲容量。
 * @param fmt  格式串；NULL 用默认 "@xPoint, @yPoint"。
 * @param x    X 坐标。
 * @param y    Y 坐标。
 * @return 无返回值。
 */
static void xcv_formatPointLabel(char* buf, size_t size, const char* fmt,
                                 double x, double y)
{
    char xs[64];
    char ys[64];
    const char* src;
    char* dst;
    char* end;
    if (!buf || size == 0) return;
    if (!fmt || fmt[0] == '\0') fmt = "@xPoint, @yPoint";
    xcv_formatNumber(xs, sizeof(xs), x);
    xcv_formatNumber(ys, sizeof(ys), y);
    src = fmt;
    dst = buf;
    end = buf + size - 1;
    while (*src && dst < end) {
        if (src[0] == '@' && XStrncmp(src, "@xPoint", 7) == 0) {
            size_t n = XStrlen(xs);
            size_t i;
            for (i = 0; i < n && dst < end; ++i) *dst++ = xs[i];
            src += 7;
        } else if (src[0] == '@' && XStrncmp(src, "@yPoint", 7) == 0) {
            size_t n = XStrlen(ys);
            size_t i;
            for (i = 0; i < n && dst < end; ++i) *dst++ = ys[i];
            src += 7;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = '\0';
}

/**
 * @brief 柱标签格式化：替换 @value（对标 AbstractBarChartItem::generateLabelText）。
 *
 * @param buf       输出缓冲。
 * @param size      缓冲容量。
 * @param fmt       格式串；NULL/空用值本身。
 * @param value     柱值。
 * @param precision 有效位数。
 * @return 无返回值。
 */
static void xcv_formatBarLabel(char* buf, size_t size, const char* fmt,
                               double value, int precision)
{
    char vs[64];
    const char* src;
    char* dst;
    char* end;
    if (!buf || size == 0) return;
    if (precision <= 0) precision = 6;
    XSnprintf(vs, sizeof(vs), "%.*g", precision, value);
    if (!fmt || fmt[0] == '\0') {
        XSnprintf(buf, size, "%s", vs);
        return;
    }
    src = fmt;
    dst = buf;
    end = buf + size - 1;
    while (*src && dst < end) {
        if (src[0] == '@' && XStrncmp(src, "@value", 6) == 0) {
            size_t n = XStrlen(vs);
            size_t i;
            for (i = 0; i < n && dst < end; ++i) *dst++ = vs[i];
            src += 6;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = '\0';
}

/** @brief 命中测试是否在绘图区内（对标 QChartView plotArea.contains）。 */
static bool xcv_inPlotArea(const XChartView* self, int px, int py)
{
    XRect plotR;
    if (!self) return false;
    xcv_layout(self, NULL, &plotR, NULL);
    return px >= plotR.x && px < plotR.x + plotR.width &&
           py >= plotR.y && py < plotR.y + plotR.height;
}

/**
 * @brief 查询序列在图表中的全局下标（未登记返回 -1）。
 *
 * 视图侧本地副本，与 XChart.c xchart_seriesGlobalIndex 逐字同口径：
 * 泛型注册表直查；类型化路径按 line→spline→area→bar→scatter 固定顺序
 * 累计位置推全局序号（XChart.c 该函数为 static 跨文件不可见）。
 */
static int xcv_seriesGlobalIndex(const XChart* chart, const void* series)
{
    int i;
    int g;
    if (!chart || !series) return -1;
    for (i = 0; i < chart->m_seriesCount; ++i)
        if (chart->m_series[i] == series) return i;
    g = 0;
    for (i = 0; i < chart->m_lineCount; ++i) {
        if (chart->m_lineSeries[i] == series) return g;
        ++g;
    }
    for (i = 0; i < chart->m_splineCount; ++i) {
        if (chart->m_splineSeries[i] == series) return g;
        ++g;
    }
    for (i = 0; i < chart->m_areaCount; ++i) {
        if (chart->m_areaSeries[i] == series) return g;
        ++g;
    }
    for (i = 0; i < chart->m_barCount; ++i) {
        if (chart->m_barSeries[i] == series) return g;
        ++g;
    }
    for (i = 0; i < chart->m_scatterCount; ++i) {
        if (chart->m_scatterSeries[i] == series) return g;
        ++g;
    }
    return -1;
}

/**
 * @brief 主题色循环取色（下标回环）。
 *
 * 根因（R-40）：视图侧主题色回退此前按「类型内下标」取色，与 setTheme
 * 烘焙（xchart_applyThemeToSeries→xchart_seriesGlobalIndex 跨类型累计
 * 全局序）不一致——混合类型且未显式设色时，各类型首序列取到同一主题色。
 * 统一改为由序列指针反推全局下标后取色（与烘焙完全一致）；指针未登记
 * （防御）时退回调用方类型内下标。
 */
static uint32_t xcv_seriesColor(const XChartView* self, const void* series,
                                int localIndex)
{
    const XChart* chart;
    int gi;
    if (!self || !self->m_chart) return 0;
    chart = self->m_chart;
    gi = xcv_seriesGlobalIndex(chart, series);
    if (gi < 0) gi = localIndex;
    return XChart_themeColor(chart, gi);
}

/** @brief 标题是否为空（NULL 或空文本）。
 * @details XString_toUtf8 对空串返回 NULL（XString.c:511 契约），不能
 *          对其下标判空——`XChart_setTitle(chart, "")`（隐藏标题的对
 *          Qt 口径）后 m_title 非 NULL 但空，此前三处 `m_title &&
 *          XString_toUtf8(m_title)[0]` 直接解引用 NULL 启动即崩。 */
static bool xcv_titleEmpty(const XChart* chart)
{
    const char* utf8;
    if (!chart->m_title) return true;
    utf8 = XString_toUtf8(chart->m_title);
    return !utf8 || utf8[0] == 0;
}

/** @brief 图例排版（定义见 xcv_legendMeasure 之后；布局期先取几何）。 */
typedef struct XcvLegendLayout XcvLegendLayout;
static void xcv_legendPlace(const XChartView* self, const XRect* plotR,
                            XRect* legendR);

/** @brief 布局：标题区/图例区/绘图区矩形（边距读图表 m_margins）。 */
static void xcv_layout(const XChartView* self, XRect* titleR,
                       XRect* plotR, XRect* legendR)
{
    int w = XWidget_width((XWidget*)self);
    int h = XWidget_height((XWidget*)self);
    int left = XCV_MARGIN_L;
    int right = XCV_MARGIN_R;
    int top = XCV_MARGIN_T;
    int bottom = XCV_MARGIN_B;
    const XMargins* m;
    if (self->m_chart) {
        m = &self->m_chart->m_margins;
        if (m->left > 0) left = m->left;
        if (m->top > 0) top = m->top;
        if (m->right > 0) right = m->right;
        if (m->bottom > 0) bottom = m->bottom;
    }
    if (self->m_chart && xcv_titleEmpty(self->m_chart))
        top = 8;
    if (titleR) XRect_init(titleR, 0, 0, w, top);
    {
        XRect pr;
        XRect_init(&pr, left, top + 4,
                   w - left - right, h - top - 4 - bottom);
        if (plotR) *plotR = pr;
        /* [绘图区发布 2026-11-03] 把视图算出的绘图区**发布到模型**：
         * 图表侧的 XChart_plotArea / XChart_mapToValue 读的是模型里的
         * m_plotArea，而视图此前从不发布它——挂进视图的图表模型绘图区恒
         * 为空 ⇒ 拖拽平移（鼠标拖动与手势平移都按 plot.width>1 判活）
         * 与光标锚点换算整体失效（拖了没反应）。发布后模型与视图同源，
         * 对标 Qt：QChartView 把布局结果写回 QChart 的 plot area。 */
        if (self->m_chart) {
            XRectF pf;
            pf.x = (float)pr.x;
            pf.y = (float)pr.y;
            pf.width = (float)pr.width;
            pf.height = (float)pr.height;
            XChart_setPlotArea(self->m_chart, &pf);
        }
        /* [图例几何由内容决定] 旧实现写死 (w-150, top+8, 145, 120)：
         * 文字超过 127px 就被控件右缘裁掉（实测 "输出频率(Hz) 0~0…"），
         * 行数上限 6 还会让第 7 条以后的图例整条不画。现按文本实测宽度
         * 排版并右对齐到绘图区内缘，超高自动分列（见 xcv_legendPlace）。 */
        if (legendR) xcv_legendPlace(self, &pr, legendR);
    }
}

/** @brief 估算文本包围盒是否与脏区相交（NULL 脏区恒可见）。
 * @details 对标 Qt systemClip 下光栅引擎按裁剪盒跳过整体在外的文本：
 *          稳态小脏区刷新不再为绘图区外的轴标签/图例/标题做字形光栅化。 */
static bool xcv_textVisible(const XRect* dirty, int x, int y, int textW)
{
    if (!dirty) return true;
    return x < dirty->x + dirty->width &&
           x + (textW > 0 ? textW : 1) > dirty->x &&
           y - 2 < dirty->y + dirty->height &&
           y + 18 > dirty->y;
}

/** @brief 文本绘制宽度（按字体实测；空文本给 1px 以免退化）。
 *  @details 轴标签与图例的定位/居中/换列都依赖真实字宽——日期轴标签
 *           （"11-08 09:05:03"、19 字符的 "2026-11-08 09:05:03"）比数值
 *           标签宽一倍多，按字符数 ×8 估值会算出偏窄的盒子（末刻度被
 *           视窗裁掉、图例文字溢出右缘）。 */
static int xcv_textPixelWidth(const XFont* font, const char* text)
{
    int w;
    if (!font || !text || !text[0]) return 1;
    w = XPainter_textWidth(font, text);
    return w > 0 ? w : 1;
}

/* ==================== 图例排版（按内容实测宽度 + 自动分列） ==================== */

/** @brief 图例条目上限（各序列类型并集；历史页最多 10 条折线）。 */
#define XCV_LEGEND_MAX_ITEMS 32
/** @brief 图例行高（12px 色块 + 上下留白，与历史输出一致）。 */
#define XCV_LEGEND_ROW_H     20
/** @brief 文字相对图例左缘的偏移（色块 12px + 间隙 6px）。 */
#define XCV_LEGEND_TEXT_DX   18
/** @brief 列间距（两列文字之间留出的空白）。 */
#define XCV_LEGEND_COL_GAP   14
/** @brief 图例右缘到绘图区右缘的留白。 */
#define XCV_LEGEND_PAD_R     4
/** @brief 最多分几列（再窄也不加列，避免把绘图区压没）。 */
#define XCV_LEGEND_MAX_COLS  3

/** @brief 图例条目（文本借用序列名/切片标签；颜色已按序列取色链解析）。 */
typedef struct XcvLegendItem
{
    const char* m_text;   /**< 显示文本（借用；随序列存活）。 */
    uint32_t    m_color;  /**< 色块颜色（ARGB）。 */
} XcvLegendItem;

/** @brief 图例排版结果（条目 + 字体 + 行列几何）。 */
struct XcvLegendLayout
{
    XcvLegendItem m_items[XCV_LEGEND_MAX_ITEMS]; /**< 条目（列优先填格）。 */
    int  m_count;   /**< 条目数。 */
    int  m_rows;    /**< 每列行数（列优先排布）。 */
    int  m_cols;    /**< 列数（1..XCV_LEGEND_MAX_COLS）。 */
    int  m_colW[XCV_LEGEND_MAX_COLS]; /**< 各列宽（色块+文字）。 */
    int  m_colX[XCV_LEGEND_MAX_COLS]; /**< 各列相对图例左缘的偏移。 */
    int  m_width;   /**< 容器总宽。 */
    int  m_height;  /**< 容器总高（m_rows * 行高）。 */
    XFont m_font;   /**< 排版/绘制字体（含 XLegend 字体覆盖；用后须 XClassDeinit）。 */
};

/** @brief 取柱状变体序列的**显式柱色**（0 = 未设，调用方回落下一环）。
 *  @details `XChart::m_barSeries[]` 里同时装 **Bar / StackedBar / PercentBar /
 *           HorizontalBar / HorizontalStackedBar / HorizontalPercentBar**
 *           六个变体（XChart.c:801-808 一律按 `XAbstractBarSeries*` 归类），
 *           但**只有 `XBarSeries` 多一个 `uint32_t m_color`**
 *           （XBarSeries.h:30-34 vs XStackedBarSeries.h:28-31 只有基类）。
 *           此前三处（图例采集 / 分块指纹 / 不透明判定）直接
 *           `(const XBarSeries*)` 强转读 `m_color` ⇒ 对栈式/百分比/横向变体
 *           读出**对象末尾之后 4 字节**。ASan 实测：216 字节的
 *           `XStackedBarSeries` 报「READ of size 4 … 0 bytes after
 *           216-byte region」，落在 `xcv_legendCollect` 取色处。
 *           ⇒ 统一按**虚表判型**后再读（与本库 `XClassGetVtable(x) ==
 *           XFoo_class_init()` 的既有判型惯例一致）。
 *  @note   基类字段（`m_base`、柱组、name）不受影响：基类一律是首成员，
 *           偏移 0 起，强转读基类部分不越界——**只有这个派生字段危险**。
 */
static uint32_t xcv_barSeriesColor(const XAbstractBarSeries* s)
{
    if (!s) return 0;
    if (XClassGetVtable((const XObject*)s) != XBarSeries_class_init())
        return 0;   /* 非普通 Bar 变体：没有 m_color 字段，不得读。 */
    return ((const XBarSeries*)s)->m_color;
}

/** @brief 收集图例条目（顺序=绘制顺序：线/柱/散点/面积/样条/盒须/K线/饼）。
 *  @details 取色链与原 xcv_paintLegend 的各分支逐环一致（序列色 →
 *           柱组画刷 → 主题渐变/主题色），此处只做"条目化"，不改变颜色
 *           判定——排版与绘制共用同一份条目，避免"量的是 A、画的是 B"。 */
static int xcv_legendCollect(const XChartView* self, XcvLegendItem* out,
                             int cap)
{
    const XChart* chart = self ? self->m_chart : NULL;
    int n = 0;
    int i;
    if (!chart || !out || cap <= 0) return 0;
    for (i = 0; i < chart->m_lineCount && n < cap; ++i) {
        const XLineSeries* s = chart->m_lineSeries[i];
        out[n].m_text = s ? XAbstractSeries_name_2(&s->m_base.m_base) : NULL;
        out[n].m_color = (s && s->m_base.m_color != 0)
            ? s->m_base.m_color : xcv_seriesColor(self, s, i);
        ++n;
    }
    for (i = 0; i < chart->m_barCount && n < cap; ++i) {
        /* 注：本数组装六个柱状变体（只有 XBarSeries 有 m_color）⇒ 取柱色
           必须经 xcv_barSeriesColor 判型，**不得直接强转读 m_color**
           （越界读，见该函数说明）。基类部分（m_base/柱组/name）是首成员，
           偏移 0 起，强转安全。 */
        const XAbstractBarSeries* b = chart->m_barSeries[i];
        uint32_t color = 0;
        if (b) {
            /* 柱图例取第一个柱组的实际填充色（对标 QLegendMarker 取
             * BarSet brush），与 xcv_paintBars 的取色链对齐。 */
            const XBarSet* set0 = XAbstractBarSeries_barSetAt(b, 0);
            const uint32_t setBrush = set0 ? XBarSet_brush(set0) : 0;
            const uint32_t seriesColor = xcv_barSeriesColor(b);
            color = seriesColor != 0
                ? seriesColor
                : (setBrush != 0 ? setBrush
                                 : XChart_themeGradientColor(chart, i, 0.5));
        }
        out[n].m_text = b ? XAbstractSeries_name_2(&b->m_base) : NULL;
        out[n].m_color = color;
        ++n;
    }
    for (i = 0; i < chart->m_scatterCount && n < cap; ++i) {
        const XScatterSeries* sc = chart->m_scatterSeries[i];
        out[n].m_text = sc ? XAbstractSeries_name_2(&sc->m_base.m_base) : NULL;
        out[n].m_color = (sc && sc->m_base.m_color != 0)
            ? sc->m_base.m_color : xcv_seriesColor(self, sc, i);
        ++n;
    }
    for (i = 0; i < chart->m_areaCount && n < cap; ++i) {
        const XAreaSeries* ar = chart->m_areaSeries[i];
        out[n].m_text = ar ? XAreaSeries_name_2(ar) : NULL;
        out[n].m_color = (ar && ar->m_color != 0)
            ? ar->m_color : xcv_seriesColor(self, ar, i);
        ++n;
    }
    for (i = 0; i < chart->m_splineCount && n < cap; ++i) {
        const XSplineSeries* sp = chart->m_splineSeries[i];
        out[n].m_text = sp
            ? XAbstractSeries_name_2(&sp->m_base.m_base.m_base) : NULL;
        out[n].m_color = (sp && sp->m_base.m_base.m_color != 0)
            ? sp->m_base.m_base.m_color : xcv_seriesColor(self, sp, i);
        ++n;
    }
    for (i = 0; i < chart->m_boxPlotCount && n < cap; ++i) {
        const XBoxPlotSeries* bs = chart->m_boxPlotSeries[i];
        out[n].m_text = bs ? XAbstractSeries_name_2(&bs->m_base) : NULL;
        out[n].m_color = (bs && bs->m_brushColor != 0)
            ? bs->m_brushColor : xcv_seriesColor(self, bs, i);
        ++n;
    }
    for (i = 0; i < chart->m_candlestickCount && n < cap; ++i) {
        const XCandlestickSeries* cs = chart->m_candlestickSeries[i];
        out[n].m_text = cs ? XAbstractSeries_name_2(&cs->m_base) : NULL;
        out[n].m_color = (cs && cs->m_brushColor != 0)
            ? cs->m_brushColor : xcv_seriesColor(self, cs, i);
        ++n;
    }
    {
        const XPieSeries* pie = chart->m_pieSeries;
        for (i = 0; pie && i < pie->m_count && n < cap; ++i) {
            const XPieSlice* slice = pie->m_slices[i];
            out[n].m_text = slice ? XPieSlice_label_2(slice) : NULL;
            out[n].m_color = (slice && XPieSlice_color(slice) != 0)
                ? XPieSlice_color(slice) : XChart_themeColor(chart, i);
            ++n;
        }
    }
    return n;
}

/**
 * @brief 计算图例排版（条目/字体/列数/列宽/总宽高）。
 * @param self   目标视图。
 * @param availH 可用高度（决定每列行数；不足时自动分列）。
 * @param lay    出参排版结果（内含字体副本，调用方用后 XClassDeinit）。
 * @details [为什么按实测文本宽] 旧排版把图例框写死 145px，文字一超就被
 *          控件右缘裁掉（现场："输出频率(Hz) 0~0…"）；行数上限 6 又让
 *          第 7 条以后整条丢失。这里按每列最长文本实测宽度定列宽、按
 *          可用高度定行数，装不下就分列——每条都完整显示、不再出现省略。
 */
static void xcv_legendMeasure(const XChartView* self, int availH,
                              XcvLegendLayout* lay)
{
    int c;
    int i;
    if (!lay) return;
    XMemset(lay, 0, sizeof(*lay));
    if (!self) return;
    lay->m_font = XWidget_font((XWidget*)self);
    if (self->m_chart && self->m_chart->m_legend) {
        const XLegend* lg = self->m_chart->m_legend;
        /* XLegend 外观参数生效（对标 QLegend::labelColor / setFont）：
         * 仅当调用方显式设置过（非 0 / 非空）才覆盖默认。 */
        if (lg->m_fontSize > 0) XFont_setPointSize(&lay->m_font, lg->m_fontSize);
        {
            const XString* fam = XLegend_fontFamily_const(lg);
            if (fam && XString_toUtf8_length(fam) > 0)
                XFont_setFamily(&lay->m_font, XString_toUtf8(fam));
        }
    }
    lay->m_count = xcv_legendCollect(self, lay->m_items,
                                     XCV_LEGEND_MAX_ITEMS);
    if (lay->m_count <= 0) return;
    if (availH < XCV_LEGEND_ROW_H) availH = XCV_LEGEND_ROW_H;
    lay->m_rows = availH / XCV_LEGEND_ROW_H;
    if (lay->m_rows < 1) lay->m_rows = 1;
    lay->m_cols = (lay->m_count + lay->m_rows - 1) / lay->m_rows;
    if (lay->m_cols < 1) lay->m_cols = 1;
    if (lay->m_cols > XCV_LEGEND_MAX_COLS) {
        /* 列数封顶后行数按均分放大：宁可超出可用高度也不丢条目。 */
        lay->m_cols = XCV_LEGEND_MAX_COLS;
        lay->m_rows = (lay->m_count + lay->m_cols - 1) / lay->m_cols;
    }
    lay->m_width = 0;
    for (c = 0; c < lay->m_cols; ++c) {
        const int from = c * lay->m_rows;
        int to = from + lay->m_rows;
        int textW = 0;
        if (to > lay->m_count) to = lay->m_count;
        for (i = from; i < to; ++i) {
            const int w = xcv_textPixelWidth(&lay->m_font,
                                             lay->m_items[i].m_text);
            if (w > textW) textW = w;
        }
        lay->m_colW[c] = XCV_LEGEND_TEXT_DX + textW;
        lay->m_colX[c] = lay->m_width;
        lay->m_width += lay->m_colW[c];
        if (c + 1 < lay->m_cols) lay->m_width += XCV_LEGEND_COL_GAP;
    }
    lay->m_height = lay->m_rows * XCV_LEGEND_ROW_H;
}

/** @brief 由图例内容算出图例区矩形（右对齐到绘图区内缘）。 */
static void xcv_legendPlace(const XChartView* self, const XRect* plotR,
                            XRect* legendR)
{
    XcvLegendLayout lay;
    if (!legendR) return;
    if (!plotR || !self || !self->m_chart) {
        XRect_init(legendR, 0, 0, 0, 0);
        return;
    }
    /* 图例在绘图区顶部，行数按绘图区高度（留 8px 上下余量）算。 */
    xcv_legendMeasure(self, plotR->height - 8, &lay);
    if (lay.m_count > 0) {
        int x = plotR->x + plotR->width - lay.m_width - XCV_LEGEND_PAD_R;
        if (x < plotR->x + 2) x = plotR->x + 2;   /* 极窄窗：贴左缘，不裁内容 */
        XRect_init(legendR, x, plotR->y + 4, lay.m_width, lay.m_height);
    } else {
        XRect_init(legendR, plotR->x + plotR->width - 1, plotR->y + 4, 0, 0);
    }
    XClassDeinit((XClass*)&lay.m_font);
}

/** @brief 绘制标题（居中；颜色=标题画刷或主题标签色）。 */
static void xcv_paintTitle(XChartView* self, XPainter* painter,
                           const XRect* titleR, const XRect* dirty)
{
    uint32_t text;
    XChart* chart = self->m_chart;
    const char* title;
    XFont font;
    if (!chart) return;
    /* 字体深拷贝下移到空图表早退之后（XWidget_font 契约：用后必须
     * XClassDeinit）：此前先拷贝再在空图表处 return，副本（家族
     * XString）随早退泄漏（同 xcv_paintAxes R-106 修复模式）。 */
    font = XWidget_font((XWidget*)self);
    text = chart->m_titleBrush != 0
        ? chart->m_titleBrush : xcv_color(self, XPaletteColorRole_WindowText);
    if (chart->m_titleFamily && XString_toUtf8(chart->m_titleFamily) &&
        XStrlen(XString_toUtf8(chart->m_titleFamily)) > 0)
        XFont_setFamily(&font, XString_toUtf8(chart->m_titleFamily));
    if (chart->m_titlePixelSize > 0)
        XFont_setPixelSize(&font, chart->m_titlePixelSize);
    XPainter_setFont(painter, &font);
    {
        int tx;
        int ty;
        title = XChart_title_2(chart);
        tx = titleR->x + titleR->width / 2 - (int)XStrlen(title) * 4;
        ty = titleR->y + titleR->height - 8;
        if (xcv_textVisible(dirty, tx, ty, (int)XStrlen(title) * 8))
            XPainter_drawText(painter, tx, ty, title, text);
    }
    XClassDeinit((XClass*)&font);
}

/** @brief 绘制数值轴网格 + 刻度标签（颜色取自主题规格，轴级颜色可覆盖；
 *        轴 setVisible(false) 跳过该轴全部可视元素，reverse 翻转刻度值）。 */
/** @brief 本地时区偏移（毫秒）：本地日历展开 − 真实墙钟 epoch。
 *  @details XDateTime 的日历展开只认 UTC；`currentDateTime` 给的是本地
 *           日历，把它按 UTC 展开再减真实 epoch 即得本地偏移（历史页
 *           histTzOffsetMs 同法）。日期时间轴的标签必须补这个偏移，否则
 *           与表格/气泡的本地时间口径不一致。 */
static int64_t xcv_localTzOffsetMs(void)
{
    XDateTime now = XDateTime_currentDateTime();
    return XDateTime_toMSecsSinceEpoch(&now) -
           XDateTime_currentWallMSecsSinceEpoch();
}

/** @brief 取轴的刻度数（tickCount 是各派生轴自己的字段，基类没有）。
 *  @details 刻度绘制按**基类轴视图**统一走一套循环，故需按实际类型取
 *           tickCount；未定义的轴返回 2（起止两点，Qt 各轴下限同值）。 */
static int xcv_axisTickCount(const XAbstractAxis* axis)
{
    if (!axis) return 2;
    switch (XAbstractAxis_type(axis)) {
    case XAbstractAxis_AxisType_Value:
        return ((const XValueAxis*)axis)->m_tickCount;
    case XAbstractAxis_AxisType_DateTime:
        return XDateTimeAxis_tickCount((const XDateTimeAxis*)axis);
    case XAbstractAxis_AxisType_LogValue:
        return XLogValueAxis_tickCount((const XLogValueAxis*)axis);
    default:
        return 2;
    }
}

/**
 * @brief 按轴的实际类型把刻度值格式化为标签文本（对标 Qt 各轴 labelFormat）。
 * @details 分派规则：
 *          - XValueAxis / 默认：设了自定义标签回调（XValueAxis_setLabelText
 *            Callback）就调它，否则 printf(labelFormat, v)；
 *          - XDateTimeAxis：把 v（毫秒纪元）转 XDateTime 后按 format 输出；
 *          - XLogValueAxis：printf(labelFormat, v)（刻度值本身是线性值，
 *            对数只影响取值位置，与 Qt 一致）；
 *          - XCategoryAxis：按下标取类别名（越界回退数值）。
 *          传入的 base 为轴基类指针，避免调用方各自判型。
 * @param axis 轴基类指针（借用）。
 * @param v 刻度值。
 * @param buf 输出缓冲；调用方提供。
 * @param n 缓冲容量。
 * @return 无返回值；无法格式化时写入空串。
 */
static void xcv_axisLabel(const XAbstractAxis* axis, double v, char* buf, int n)
{
    int type;
    if (!buf || n <= 0) return;
    buf[0] = '\0';
    if (!axis) return;
    type = XAbstractAxis_type(axis);
    switch (type) {
    case XAbstractAxis_AxisType_DateTime: {
        const XDateTimeAxis* dax = (const XDateTimeAxis*)axis;
        XDateTime dt;
        XString* s;
        /* 域值＝毫秒纪元；标签按**本地时间**渲染（Qt 的 QDateTimeAxis 同
         * 口径：QDateTime 缺省 spec 为 LocalTime）。本库的日历展开只做
         * UTC（XDateTime_setMSecsSinceEpoch），故先补一个本地时区偏移，
         * 否则东八区会整体晚 8 小时（历史页表格/悬停气泡都是本地口径）。 */
        int64_t ms = (int64_t)v + xcv_localTzOffsetMs();
        XMemset(&dt, 0, sizeof(dt));
        XDateTime_setMSecsSinceEpoch(&dt, ms);
        s = XDateTime_toString_format(&dt,
            XDateTimeAxis_format_toUtf8(dax));
        if (s) {
            XSnprintf(buf, (size_t)n, "%s", XString_toUtf8(s));
            XClassDelete(s);
        }
        break;
    }
    case XAbstractAxis_AxisType_LogValue: {
        const XLogValueAxis* lax = (const XLogValueAxis*)axis;
        XSnprintf(buf, (size_t)n, XLogValueAxis_labelFormat_toUtf8(lax), v);
        break;
    }
    case XAbstractAxis_AxisType_BarCategory: {
        const XCategoryAxis* cax = (const XCategoryAxis*)axis;
        int idx = (int)(v + 0.5);
        const char* name = XCategoryAxis_at_2(cax, idx);
        if (name && name[0] != '\0')
            XSnprintf(buf, (size_t)n, "%s", name);
        else
            XSnprintf(buf, (size_t)n, "%d", idx);
        break;
    }
    case XAbstractAxis_AxisType_Value:
    default: {
        const XValueAxis* vax = (const XValueAxis*)axis;
        /* [自定义标签回调优先] 典型用途：轴值是"相对基准的秒数"、刻度
         * 要显示本地时间（历史页折线图）——printf 格式串表达不了。回调
         * 返回空串即该刻度不画文本。 */
        if (XAbstractAxis_type(axis) == XAbstractAxis_AxisType_Value &&
            vax->m_labelTextFn) {
            vax->m_labelTextFn(vax, v, buf, n, vax->m_labelTextUserData);
            break;
        }
        {
            const XString* fmt = XValueAxis_labelFormat(vax);
            XSnprintf(buf, (size_t)n, fmt ? XString_toUtf8(fmt) : "%g", v);
        }
        break;
    }
    }
}


/**
 * @brief 绘制极坐标网格（同心圆 + 角度射线 + 刻度标签）。
 * @details 对标 Qt PolarChartLayout：径向轴决定同心圆数量，角度轴决定
 *          射线数量。角度自 12 点方向顺时针扫掠，与 xcv_mapPoint 的
 *          极坐标分支保持同一约定。
 * @param self   目标视图。
 * @param painter 绘制器。
 * @param plotR  绘图区矩形。
 * @param dirty  脏区；NULL 表示全图。
 * @return 无返回值。
 */
static void xcv_paintPolarGrid(XChartView* self, XPainter* painter,
                               const XRect* plotR, const XRect* dirty)
{
    XChart* chart = self->m_chart;
    XValueAxis* ax = chart->m_axisX;
    XValueAxis* ay = chart->m_axisY;
    uint32_t gridPen;
    uint32_t textColor;
    XFont font;
    double cx;
    double cy;
    double maxR;
    int radialTicks;
    int angularTicks;
    int i;

    if (!ax || !ay) return;
    if (!ax->m_base.m_visible && !ay->m_base.m_visible) return;

    cx = plotR->x + plotR->width / 2.0;
    cy = plotR->y + plotR->height / 2.0;
    maxR = (plotR->width < plotR->height ? plotR->width : plotR->height) / 2.0;
    if (maxR <= 1.0) return;

    gridPen = chart->m_themeGridPen;
    textColor = ay->m_base.m_labelsBrushColor != 0
        ? ay->m_base.m_labelsBrushColor : chart->m_themeLabelBrush;
    font = XWidget_font((XWidget*)self);
    XPainter_setFont(painter, &font);

    /* 同心圆：径向轴刻度数决定圈数（跳过最外圈，避免与绘图区边框重叠）。 */
    radialTicks = ay->m_tickCount > 1 ? ay->m_tickCount : 2;
    if (ay->m_base.m_gridLineVisible) {
        XPainter_setPen(painter, gridPen);
        XPainter_setPenWidth(painter, chart->m_themeGridLineWidth);
        for (i = 1; i < radialTicks; ++i) {
            double r = maxR * ((double)i / (double)(radialTicks - 1));
            XRect circle;
            if (r < 1.0) continue;
            XRect_init(&circle, (int)(cx - r), (int)(cy - r),
                       (int)(r * 2), (int)(r * 2));
#if XPAINTER_SHAPE_ON
            XPainter_drawEllipse(painter, &circle);
#endif /* XPAINTER_SHAPE_ON */
        }
    }

    /* 角度射线：角度轴刻度数决定射线数（跳过 0 位置，轴本身已画）。 */
    angularTicks = ax->m_tickCount > 1 ? ax->m_tickCount : 2;
    if (ax->m_base.m_gridLineVisible) {
        XPainter_setPen(painter, gridPen);
        XPainter_setPenWidth(painter, chart->m_themeGridLineWidth);
        for (i = 1; i < angularTicks; ++i) {
            double frac = (double)i / (double)(angularTicks - 1);
            double ang = frac * 6.28318530717958647692;
            int x1 = (int)(cx + maxR * sin(ang));
            int y1 = (int)(cy - maxR * cos(ang));
            XPainter_drawLine(painter, (int)cx, (int)cy, x1, y1);
        }
    }

    /* 径向刻度标签（沿 12 点方向排布）。 */
    if (ay->m_base.m_labelsVisible) {
        char buf[32];
        for (i = 0; i < radialTicks; ++i) {
            double t = (double)i / (double)(radialTicks - 1);
            double v = ay->m_base.m_reverse
                ? ay->m_base.m_min + t * (ay->m_base.m_max - ay->m_base.m_min)
                : ay->m_base.m_max - t * (ay->m_base.m_max - ay->m_base.m_min);
            int y = (int)(cy - t * maxR);
            xcv_axisLabel((const XAbstractAxis*)ay, v, buf, (int)sizeof(buf));
            if (buf[0] == '\0') continue;
            if (xcv_textVisible(dirty, (int)cx + 4, y - 6,
                                (int)XStrlen(buf) * 8))
                XPainter_drawText(painter, (int)cx + 4, y - 6, buf, textColor);
        }
    }

    /* 角度刻度标签（沿外缘排布）。 */
    if (ax->m_base.m_labelsVisible) {
        char buf[32];
        for (i = 0; i < angularTicks; ++i) {
            double frac = (double)i / (double)(angularTicks - 1);
            double v = ax->m_base.m_reverse
                ? ax->m_base.m_max - frac * (ax->m_base.m_max - ax->m_base.m_min)
                : ax->m_base.m_min + frac * (ax->m_base.m_max - ax->m_base.m_min);
            double ang = frac * 6.28318530717958647692;
            int lx = (int)(cx + (maxR + 6) * sin(ang));
            int ly = (int)(cy - (maxR + 6) * cos(ang));
            xcv_axisLabel((const XAbstractAxis*)ax, v, buf, (int)sizeof(buf));
            if (buf[0] == '\0') continue;
            if (xcv_textVisible(dirty, lx - 8, ly, (int)XStrlen(buf) * 8))
                XPainter_drawText(painter, lx - 8, ly, buf, textColor);
        }
    }

    XClassDeinit((XClass*)&font);
}

static void xcv_paintAxes(XChartView* self, XPainter* painter,
                          const XRect* plotR, const XRect* dirty)
{
    XValueAxis* ay = self->m_chart->m_axisY;
    XAbstractAxis* axAny = self->m_chart->m_axisXAny;
    XAbstractAxis* ayAny = self->m_chart->m_axisYAny;
    XChart* chart = self->m_chart;
    uint32_t axisPenX;
    uint32_t axisPenY;
    uint32_t gridPen;
    uint32_t minorPen;
    uint32_t textX;
    uint32_t textY;
    bool visX;
    bool visY;
    XFont font;
    char buf[32];
    int i;
    int ticks;
    /* 用基类视图判空：非数值轴（类别/日期/对数）时 m_axisX/m_axisY 为
     * NULL，但轴本身仍然要画，不能在此早退（X 刻度已按基类视图统一绘制，
     * 日期时间轴同样落盘）。 */
    if (!self->m_chart->m_axisXAny && !self->m_chart->m_axisYAny) return;
    /* 极坐标图表走专用网格（同心圆 + 角度射线），直角坐标路径不变。 */
    if (XChart_chartType(chart) == XChart_ChartType_Polar) {
        xcv_paintPolarGrid(self, painter, plotR, dirty);
        return;
    }
    /* 字体深拷贝下移到空轴早退之后（XWidget_font 契约：用后必须
     * XClassDeinit）：此前先拷贝再在空轴处 return，副本（家族
     * XString）随早退泄漏。 */
    font = XWidget_font((XWidget*)self);
    /* 根因（R-106）：轴 m_visible 此前只存不用——setVisible(false) 后
     * 轴线/网格/标签照画。对标 QAbstractAxis::setVisible(false) 隐藏该轴
     * 全部可视元素（轴线、网格、次网格、标签、阴影带），双轴同隐时整段
     * 跳过（仅剩字体副本释放）。 */
    visX = axAny ? axAny->m_visible : false;
    visY = ayAny ? ayAny->m_visible : false;
    if (!visX && !visY) {
        /* 显式 XClass 转换：XClassDeinit 为裸别名宏，直呼会新增
         * 指针类型诊断（同 xcv_staticFingerprint 尾部注释约定）。 */
        XClassDeinit((XClass*)&font);
        return;
    }
    axisPenX = (axAny && axAny->m_linePenColor != 0)
        ? axAny->m_linePenColor : chart->m_themeAxisLinePen;
    axisPenY = (ayAny && ayAny->m_linePenColor != 0)
        ? ayAny->m_linePenColor : chart->m_themeAxisLinePen;
    gridPen = chart->m_themeGridPen;
    minorPen = chart->m_themeMinorGridPen;
    textX = (axAny && axAny->m_labelsBrushColor != 0)
        ? axAny->m_labelsBrushColor : chart->m_themeLabelBrush;
    textY = (ayAny && ayAny->m_labelsBrushColor != 0)
        ? ayAny->m_labelsBrushColor : chart->m_themeLabelBrush;
    XPainter_setFont(painter, &font);
    /* 主题阴影带（对标 ChartTheme::backgroundShades；HighContrast 主题生效）。 */
    if (visY && ay->m_base.m_shadesVisible && chart->m_themeShadesBrush != 0) {
        int shadeTicks = ay->m_tickCount > 1 ? ay->m_tickCount : 2;
        for (i = 1; i < shadeTicks; i += 2) {
            int y0 = plotR->y + (int)((double)(i - 1) /
                     (double)(shadeTicks - 1) * plotR->height);
            int y1 = plotR->y + (int)((double)i /
                     (double)(shadeTicks - 1) * plotR->height);
            if (y1 - y0 < 1) y1 = y0 + 1;
            XPainter_fillRect(painter,
                &(XRect){plotR->x, y0, plotR->width, y1 - y0},
                chart->m_themeShadesBrush);
        }
    }
    /* 轴线（对标 theme axisLinePen）；随各轴可见性开关。 */
    if (visY) {
        XPainter_setPen(painter, axisPenY);
        XPainter_setPenWidth(painter, chart->m_themeAxisLineWidth);
        XPainter_drawLine(painter, plotR->x, plotR->y,
                          plotR->x, plotR->y + plotR->height);
    }
    if (visX) {
        XPainter_setPen(painter, axisPenX);
        XPainter_setPenWidth(painter, chart->m_themeAxisLineWidth);
        XPainter_drawLine(painter, plotR->x, plotR->y + plotR->height,
                          plotR->x + plotR->width,
                          plotR->y + plotR->height);
    }
    /* Y 轴刻度/网格/标签：reverse 时屏幕比例 t 处的值为 min+t*range
     *（默认向上为 max-t*range），与 xcv_mapPoint 的翻转映射对齐。 */
    ticks = ay && ay->m_tickCount > 1 ? ay->m_tickCount : 2;
    for (i = 0; visY && ay && i < ticks; ++i) {
        double t = (double)i / (ticks - 1);
        double v = ay->m_base.m_reverse
            ? ay->m_base.m_min + t * (ay->m_base.m_max - ay->m_base.m_min)
            : ay->m_base.m_max - t * (ay->m_base.m_max - ay->m_base.m_min);
        int y = plotR->y + (int)(t * plotR->height);
        if (ay->m_base.m_gridLineVisible) {
            if (i > 0) {
                XPainter_setPen(painter, gridPen);
                XPainter_setPenWidth(painter, chart->m_themeGridLineWidth);
                XPainter_drawLine(painter, plotR->x, y,
                                  plotR->x + plotR->width, y);
            }
            /* 次网格线（对标 minorGridLinePen，虚线）。 */
#if XPAINTER_PENSTYLE_ON
            if (i > 0) {
                double tm = t - 0.5 / (ticks - 1);
                int ym = plotR->y + (int)(tm * plotR->height);
                XPainter_setPen(painter, minorPen);
                XPainter_setPenWidth(painter,
                                     chart->m_themeMinorGridLineWidth);
                XPainter_setPenStyle(painter, XPainterPenStyle_DashLine);
                XPainter_drawLine(painter, plotR->x, ym,
                                  plotR->x + plotR->width, ym);
                XPainter_setPenStyle(painter, XPainterPenStyle_SolidLine);
            }
#endif /* XPAINTER_PENSTYLE_ON */
        }
        xcv_axisLabel((const XAbstractAxis*)ay, v, buf, (int)sizeof(buf));
        if (xcv_textVisible(dirty, plotR->x - 40, y + 6,
                            (int)XStrlen(buf) * 8)) {
            if (ay->m_base.m_labelsAngle != 0) {
                XPainter_save(painter);
                XPainter_translate(painter, (float)(plotR->x - 40),
                                   (float)(y + 6));
                XPainter_rotate(painter, (float)ay->m_base.m_labelsAngle);
                XPainter_drawText(painter, 0, 0, buf, textY);
                XPainter_restore(painter);
            } else {
                XPainter_drawText(painter, plotR->x - 40, y + 6, buf, textY);
            }
        }
    }
    /* 数值类别轴（XValueCategoryAxis）：刻度落在类别结束值处，
     * 标签用类别名（对标 QCategoryAxis 的 AxisLabelsPositionOnValue）。
     * 抽出来单独绘制，避免与等距数值刻度混淆。 */
    if (visX && axAny &&
        XAbstractAxis_type(axAny) == XAbstractAxis_AxisType_Category) {
        /* 必须从基类视图转换：类别轴时 m_axisX（XValueAxis*）为 NULL，
         * 从它强转会得到悬空指针，导致整段类别刻度读不到数据。 */
        const XValueCategoryAxis* cax = (const XValueCategoryAxis*)axAny;
        int cn = XValueCategoryAxis_count(cax);
        int ci;
        XPainter_setPen(painter, axisPenX);
        XPainter_setPenWidth(painter, chart->m_themeAxisLineWidth);
        for (ci = 0; ci < cn; ++ci) {
            const XString* lb = XValueCategoryAxis_labelAt_const(cax, ci);
            double endV = XValueCategoryAxis_endValue(cax, lb);
            /* 类别区间 = [startV, endV]；首类别起点为轴 min。 */
            double startV = XValueCategoryAxis_startValue(cax, lb);
            double span = axAny->m_max - axAny->m_min;
            double markV;
            double frac;
            int x;
            bool onValue =
                (XValueCategoryAxis_labelsPosition(cax) ==
                 XValueCategoryAxis_AxisLabelsPosition_OnValue);
            /* 对标 Qt horizontalaxis.cpp：Center 取区间中点，
             * OnValue 取类别右边界（reverse 时取左边界）。 */
            if (onValue) {
                if (axAny->m_reverse)
                    markV = startV;
                else
                    markV = endV;
            } else {
                markV = (startV + endV) / 2.0;
            }
            frac = (span > 0.0) ? (markV - axAny->m_min) / span : 0.0;
            x = plotR->x + (int)(frac * plotR->width);
            const char* name = XValueCategoryAxis_labelAt_2(cax, ci);
            if (name[0] == 0) continue;
            if (axAny->m_gridLineVisible) {
                XPainter_setPen(painter, gridPen);
                XPainter_setPenWidth(painter, chart->m_themeGridLineWidth);
                XPainter_drawLine(painter, x, plotR->y, x,
                                  plotR->y + plotR->height);
                XPainter_setPen(painter, axisPenX);
                XPainter_setPenWidth(painter, chart->m_themeAxisLineWidth);
            }
            if (xcv_textVisible(dirty, x - 12, plotR->y + plotR->height + 6,
                                (int)XStrlen(name) * 8))
                XPainter_drawText(painter, x - 12,
                                  plotR->y + plotR->height + 6, name, textX);
        }
        goto x_axis_done;
    }
    /* X 轴刻度/网格/标签：reverse 时屏幕比例 t 处的值为 max-t*range。
     * [按基类轴视图绘制] 数值轴/日期时间轴/对数轴共用同一套等距刻度循环
     * （日期轴的域值即毫秒纪元，标签由 xcv_axisLabel 按轴的格式串格式化），
     * 此前只认 m_axisX（数值轴槽），日期轴挂上后整段 X 刻度不画。 */
    if (!axAny) goto x_axis_done;
    ticks = xcv_axisTickCount(axAny);
    if (ticks < 2) ticks = 2;
    for (i = 0; visX && i < ticks; ++i) {
        double t = (double)i / (ticks - 1);
        double v = axAny->m_reverse
            ? axAny->m_max - t * (axAny->m_max - axAny->m_min)
            : axAny->m_min + t * (axAny->m_max - axAny->m_min);
        int x = plotR->x + (int)(t * plotR->width);
        if (axAny->m_gridLineVisible) {
            if (i > 0) {
                XPainter_setPen(painter, gridPen);
                XPainter_setPenWidth(painter, chart->m_themeGridLineWidth);
                XPainter_drawLine(painter, x, plotR->y, x,
                                  plotR->y + plotR->height);
            }
#if XPAINTER_PENSTYLE_ON
            if (i > 0) {
                double tm = t - 0.5 / (ticks - 1);
                int xm = plotR->x + (int)(tm * plotR->width);
                XPainter_setPen(painter, minorPen);
                XPainter_setPenWidth(painter,
                                     chart->m_themeMinorGridLineWidth);
                XPainter_setPenStyle(painter, XPainterPenStyle_DashLine);
                XPainter_drawLine(painter, xm, plotR->y, xm,
                                  plotR->y + plotR->height);
                XPainter_setPenStyle(painter, XPainterPenStyle_SolidLine);
            }
#endif /* XPAINTER_PENSTYLE_ON */
        }
        xcv_axisLabel(axAny, v, buf, (int)sizeof(buf));
        {
            /* 标签按刻度横向居中并钳位在控件内（对标 Qt Charts 轴标签
             * 以刻度为中心、sizeHint 预留边距保证末刻度标签不被视窗
             * 裁掉的语义）。修复 night #66：末刻度标签以 x-12 左对齐
             * 落位，"10" 在右缘被裁半个字。
             * [标签宽度按实测] 日期轴标签（"11-08 09:05:03"）远宽于数值
             * 标签，用 XStrlen*8 估宽会把末刻度推出视窗，故走字体实测。 */
            int lw = xcv_textPixelWidth(&font, buf);
            int vw = XWidget_width((XWidget*)self);
            int lx = x - lw / 2;
            if (lx < 0) lx = 0;
            if (lx + lw > vw - 1) lx = vw - 1 - lw;
            if (lx < 0) lx = 0;
            if (xcv_textVisible(dirty, lx,
                                plotR->y + plotR->height + 16, lw)) {
                if (axAny->m_labelsAngle != 0) {
                    /* 标签旋转（对标 QAbstractAxis::setLabelsAngle）：
                     * 以标签落位点为轴心旋转后绘制，绘制完恢复变换。 */
                    XPainter_save(painter);
                    XPainter_translate(painter, (float)lx,
                                       (float)(plotR->y + plotR->height + 16));
                    XPainter_rotate(painter,
                                    (float)axAny->m_labelsAngle);
                    XPainter_drawText(painter, 0, 0, buf, textX);
                    XPainter_restore(painter);
                } else {
                    XPainter_drawText(painter, lx,
                                      plotR->y + plotR->height + 16, buf,
                                      textX);
                }
            }
        }
    }
x_axis_done:
    XClassDeinit((XClass*)&font);
}

#if XCHARTVIEW_STATIC_LAYER_ON
/* ==================== Phase B 静态层缓存（§10.2，对标 DeviceCoordinateCache） ==================== */

/** @brief 运行期层旁路（setStaticLayerBypass 的 A/B 开关；仅回归测试
 *  使用，生产恒 false）。GUI 主线程单写，与指纹命中判定同线程纪律。 */
static bool g_xcvLayerBypass;

void XChartView_setStaticLayerBypass(XChartView* self, bool bypass)
{
    (void)self;
    g_xcvLayerBypass = bypass;
}

/** @brief FNV-1a 64 位散列字节流增量（自行实现的静态指纹算法；
 *         offset basis 14695981039346656037，prime 1099511628211）。 */
static uint64_t xcv_fnv1aBytes(uint64_t hash, const void* data, size_t len)
{
    const uint8_t* bytes = (const uint8_t*)data;
    size_t i;
    for (i = 0; i < len; ++i) {
        hash ^= (uint64_t)bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

/** @brief FNV-1a 混入 uint32（固定小端字节序展开，指纹跨平台一致）。 */
static uint64_t xcv_fnv1aU32(uint64_t hash, uint32_t value)
{
    uint8_t raw[4];
    raw[0] = (uint8_t)(value & 0xFFu);
    raw[1] = (uint8_t)((value >> 8) & 0xFFu);
    raw[2] = (uint8_t)((value >> 16) & 0xFFu);
    raw[3] = (uint8_t)((value >> 24) & 0xFFu);
    return xcv_fnv1aBytes(hash, raw, sizeof(raw));
}

/** @brief FNV-1a 混入 int。 */
static uint64_t xcv_fnv1aInt(uint64_t hash, int value)
{ return xcv_fnv1aU32(hash, (uint32_t)value); }

/** @brief FNV-1a 混入 bool。 */
static uint64_t xcv_fnv1aBool(uint64_t hash, bool value)
{ return xcv_fnv1aU32(hash, value ? 1u : 0u); }

/** @brief FNV-1a 混入 double 位型（轴范围值；按原始 8 字节比较）。 */
static uint64_t xcv_fnv1aDouble(uint64_t hash, double value)
{
    uint64_t bits = 0;
    XMemcpy(&bits, &value, sizeof(bits));
    return xcv_fnv1aBytes(hash, &bits, sizeof(bits));
}

/** @brief FNV-1a 混入 UTF-8 串（含结尾 0 以区分同前缀；NULL 单独混入标记）。 */
static uint64_t xcv_fnv1aStr(uint64_t hash, const char* text)
{
    if (!text) return xcv_fnv1aU32(hash, 0xFFFFFFFFu);
    return xcv_fnv1aBytes(hash, text, XStrlen(text) + 1);
}

/** @brief 把某轴的刻度标签文本混入静态层指纹（只对设了标签回调的轴采样）。
 *  @details 普通数值/日期轴的标签由「范围 + 格式串」唯一决定，已在指纹里；
 *           但 XValueAxis 的自定义标签回调（XValueAxis_setLabelTextCallback）
 *           输出还取决于应用侧状态（例如"相对秒 → 本地时间"的基准时刻）：
 *           轴范围不变时标签也可能变，静态层必须跟着重建。采样成本只有
 *           tickCount 次格式化，且未设回调时零开销。
 */
static uint64_t xcv_fnv1aAxisLabels(uint64_t hash,
                                    const XAbstractAxis* axis)
{
    int ticks;
    int i;
    char buf[32];
    if (!axis ||
        XAbstractAxis_type(axis) != XAbstractAxis_AxisType_Value)
        return hash;
    if (!((const XValueAxis*)axis)->m_labelTextFn) return hash;
    ticks = xcv_axisTickCount(axis);
    if (ticks < 2) ticks = 2;
    for (i = 0; i < ticks; ++i) {
        const double t = (double)i / (ticks - 1);
        const double v = axis->m_reverse
            ? axis->m_max - t * (axis->m_max - axis->m_min)
            : axis->m_min + t * (axis->m_max - axis->m_min);
        xcv_axisLabel(axis, v, buf, (int)sizeof(buf));
        hash = xcv_fnv1aStr(hash, buf);
    }
    return hash;
}

/**
 * @brief 计算静态层内容指纹（FNV-1a 64 位；§10.2 指纹契约）。
 *
 * 覆盖：控件宽高/margins/titleVisible+标题文本 hash（另含标题字体族/
 * 字号/画刷，三者直接决定标题字形与颜色）/主题字段组（色板+背景渐变+
 * 标签+轴线+网格+次网格+轮廓+阴影带）/backgroundVisible+brush+pen/
 * plotArea 背景三态/双轴 range+tickCount+网格可见性（另含阴影带开关、
 * 轴级线条与标签颜色、标签格式串）/legendVisible/序列数量+颜色+名称
 * hash（折线/散点/面积/样条/柱状）。**不含序列数据点与饼图切片值**
 * （数据是动态部分，每帧现绘）。
 *
 * 图例取舍说明（§10.2 二选一）：图例【不入】静态层，随帧现绘——图例
 * 内容随序列颜色/名称变化且文本色走调色板回退链。指纹仍按 §10.2 契约
 * 混入 legendVisible 与序列颜色/名称 hash：这些字段变化会触发一次层
 * 重建（代价可忽略，且属外观变化场景），并为后续"图例入层"演进预留
 * 指纹兼容性（届时无需改指纹契约）。
 */
static uint64_t xcv_staticFingerprint(const XChartView* cv)
{
    const XChart* chart = cv ? cv->m_chart : NULL;
    const XValueAxis* axes[2];
    const XAbstractAxis* anyAxes[2];
    uint64_t h = 14695981039346656037ULL;
    XFont font;
    int i;
    int a;
    if (!chart) return h;
    /* 控件宽高（布局与层画布尺寸种子）。 */
    h = xcv_fnv1aInt(h, XWidget_width((const XWidget*)cv));
    h = xcv_fnv1aInt(h, XWidget_height((const XWidget*)cv));
    /* margins（<=0 走视图默认，原值混入即可）。 */
    h = xcv_fnv1aInt(h, chart->m_margins.left);
    h = xcv_fnv1aInt(h, chart->m_margins.top);
    h = xcv_fnv1aInt(h, chart->m_margins.right);
    h = xcv_fnv1aInt(h, chart->m_margins.bottom);
    /* 标题：可见性 + 文本/字体族/字号/画刷 hash。 */
    h = xcv_fnv1aBool(h, !xcv_titleEmpty(chart));
    h = xcv_fnv1aStr(h, XChart_title_2(chart));
    h = xcv_fnv1aStr(h, XChart_titleFontFamily_2(chart));
    h = xcv_fnv1aInt(h, chart->m_titlePixelSize);
    h = xcv_fnv1aU32(h, chart->m_titleBrush);
    /* 主题字段组（对标 ChartTheme 全量外观缓存字段）。 */
    h = xcv_fnv1aInt(h, (int)chart->m_themeId);
    for (i = 0; i < 8; ++i)
        h = xcv_fnv1aU32(h, chart->m_theme[i]);
    h = xcv_fnv1aU32(h, chart->m_themeBgStart);
    h = xcv_fnv1aU32(h, chart->m_themeBgEnd);
    h = xcv_fnv1aU32(h, chart->m_themeLabelBrush);
    h = xcv_fnv1aU32(h, chart->m_themeAxisLinePen);
    h = xcv_fnv1aInt(h, chart->m_themeAxisLineWidth);
    h = xcv_fnv1aU32(h, chart->m_themeGridPen);
    h = xcv_fnv1aInt(h, chart->m_themeGridLineWidth);
    h = xcv_fnv1aU32(h, chart->m_themeMinorGridPen);
    h = xcv_fnv1aInt(h, chart->m_themeMinorGridLineWidth);
    h = xcv_fnv1aU32(h, chart->m_themeOutlinePen);
    h = xcv_fnv1aInt(h, chart->m_themeOutlineWidth);
    h = xcv_fnv1aU32(h, chart->m_themeShadesBrush);
    h = xcv_fnv1aInt(h, chart->m_themeShadesMode);
    /* 背景：可见性 + 画刷 + 画笔。 */
    h = xcv_fnv1aBool(h, chart->m_backgroundVisible);
    h = xcv_fnv1aU32(h, chart->m_backgroundBrush);
    h = xcv_fnv1aU32(h, chart->m_backgroundPen);
    /* plotArea 背景三态：可见性 + 画刷 + 画笔。 */
    h = xcv_fnv1aBool(h, chart->m_plotAreaBackgroundVisible);
    h = xcv_fnv1aU32(h, chart->m_plotAreaBackgroundBrush);
    h = xcv_fnv1aU32(h, chart->m_plotAreaBackgroundPen);
    /* 双轴：range + tickCount + 网格/阴影可见性 + 轴可见性/reverse +
     * 轴级颜色 + 标签格式（R-106：两属性已被绘制消费，须入指纹驱动
     * 静态层重建，否则切换后回贴旧层）。 */
    /* 轴指纹走**基类视图**：类别/日期/对数轴时 m_axisX/m_axisY 为 NULL，
     * 只算数值轴会让这些轴的属性完全不进指纹（切换 labelsPosition 等
     * 不重建静态层，画面停留在旧内容——实测 pixel-diff=0 的根因）。 */
    axes[0] = chart->m_axisX;
    axes[1] = chart->m_axisY;
    anyAxes[0] = chart->m_axisXAny;
    anyAxes[1] = chart->m_axisYAny;
    for (a = 0; a < 2; ++a) {
        const XAbstractAxis* any = anyAxes[a];
        const XValueAxis* axis = axes[a];
        int axisType;
        if (!any) {
            h = xcv_fnv1aU32(h, 0u);
            continue;
        }
        axisType = XAbstractAxis_type(any);
        h = xcv_fnv1aInt(h, axisType);
        h = xcv_fnv1aDouble(h, any->m_min);
        h = xcv_fnv1aDouble(h, any->m_max);
        h = xcv_fnv1aBool(h, any->m_visible);
        h = xcv_fnv1aBool(h, any->m_reverse);
        h = xcv_fnv1aBool(h, any->m_gridLineVisible);
        h = xcv_fnv1aBool(h, any->m_shadesVisible);
        h = xcv_fnv1aU32(h, any->m_linePenColor);
        h = xcv_fnv1aU32(h, any->m_labelsBrushColor);
        h = xcv_fnv1aInt(h, any->m_labelsAngle);
        if (axis)
            h = xcv_fnv1aInt(h, axis->m_tickCount);
        else if (axisType == XAbstractAxis_AxisType_DateTime)
            /* 日期轴的 tickCount/格式串决定刻度数量与标签文本，必须入指纹
             * （否则切换格式后静态层不重建，画面停在旧标签）。 */
            h = xcv_fnv1aInt(h,
                             XDateTimeAxis_tickCount((const XDateTimeAxis*)any));
        else
            h = xcv_fnv1aInt(h, 0);
        if (axis)
            h = xcv_fnv1aStr(h, axis->m_labelFormat
                                 ? XString_toUtf8(axis->m_labelFormat) : NULL);
        else if (axisType == XAbstractAxis_AxisType_DateTime)
            h = xcv_fnv1aStr(h,
                             XDateTimeAxis_format_toUtf8(
                                 (const XDateTimeAxis*)any));
        /* 类别轴的类别边界与标签落位（驱动刻度位置与文本）。 */
        if (axisType == XAbstractAxis_AxisType_Category) {
            const XValueCategoryAxis* cax = (const XValueCategoryAxis*)any;
            int ci;
            int cn = XValueCategoryAxis_count(cax);
            h = xcv_fnv1aInt(h, cn);
            h = xcv_fnv1aInt(h, (int)XValueCategoryAxis_labelsPosition(cax));
            for (ci = 0; ci < cn; ++ci) {
                const XString* lb = XValueCategoryAxis_labelAt_const(cax, ci);
                h = xcv_fnv1aStr(h, lb ? XString_toUtf8(lb) : NULL);
                h = xcv_fnv1aDouble(h, XValueCategoryAxis_endValue(cax, lb));
            }
        }
    }
    /* 自定义标签回调的实际输出（见 xcv_fnv1aAxisLabels 注）。 */
    h = xcv_fnv1aAxisLabels(h, chart->m_axisXAny);
    h = xcv_fnv1aAxisLabels(h, chart->m_axisYAny);
    /* 图例可见性（图例现绘不入层；见函数头取舍说明）。 */
    h = xcv_fnv1aBool(h, chart->m_legend &&
                         XLegend_isVisible(chart->m_legend));
    /* 序列数量+颜色+名称 hash（不含数据点；名称/颜色属外观，驱动图例
     * 与序列主题回退色，按 §10.2 契约混入）。 */
    h = xcv_fnv1aInt(h, chart->m_lineCount);
    for (i = 0; i < chart->m_lineCount && chart->m_lineSeries[i]; ++i) {
        const XLineSeries* s = chart->m_lineSeries[i];
        h = xcv_fnv1aU32(h, s->m_base.m_color);
        h = xcv_fnv1aStr(h, XAbstractSeries_name_2(&s->m_base.m_base));
    }
    h = xcv_fnv1aInt(h, chart->m_scatterCount);
    for (i = 0; i < chart->m_scatterCount && chart->m_scatterSeries[i]; ++i) {
        const XScatterSeries* s = chart->m_scatterSeries[i];
        h = xcv_fnv1aU32(h, s->m_base.m_color);
        h = xcv_fnv1aStr(h, XAbstractSeries_name_2(&s->m_base.m_base));
    }
    h = xcv_fnv1aInt(h, chart->m_areaCount);
    for (i = 0; i < chart->m_areaCount && chart->m_areaSeries[i]; ++i) {
        const XAreaSeries* s = chart->m_areaSeries[i];
        h = xcv_fnv1aU32(h, s->m_color);
        h = xcv_fnv1aStr(h, XAreaSeries_name_2(s));
    }
    h = xcv_fnv1aInt(h, chart->m_splineCount);
    for (i = 0; i < chart->m_splineCount && chart->m_splineSeries[i]; ++i) {
        const XSplineSeries* s = chart->m_splineSeries[i];
        h = xcv_fnv1aU32(h, s->m_base.m_base.m_color);
        h = xcv_fnv1aStr(h, XAbstractSeries_name_2(&s->m_base.m_base.m_base));
    }
    h = xcv_fnv1aInt(h, chart->m_barCount);
    for (i = 0; i < chart->m_barCount && chart->m_barSeries[i]; ++i) {
        /* 六个柱状变体混装 ⇒ 柱色经判型取（越界读防护，见
           xcv_barSeriesColor）；基类部分是首成员、偏移 0，强转安全。 */
        const XAbstractBarSeries* s = chart->m_barSeries[i];
        h = xcv_fnv1aU32(h, xcv_barSeriesColor(s));
        h = xcv_fnv1aStr(h, XAbstractSeries_name_2(&s->m_base));
        /* [F-wave root fix] Legend swatch color chain (xcv_paintLegend bar
         * branch) resolves to the first bar set's brush when the series
         * color is 0; hash it so a brush-only change invalidates the tile
         * (and keeps the xcv_legendTileContentOpaque alpha verdict in sync
         * with what the cached tile actually holds). */
        if (xcv_tileFpCompleteEnabled()) {
            const XBarSet* set0 = XAbstractBarSeries_barSetAt(s, 0);
            h = xcv_fnv1aU32(h, set0 ? XBarSet_brush(set0) : 0);
        }
    }
    /* 控件字体（标题/轴标签字形与步进随字体变化）。 */
    font = XWidget_font((const XWidget*)cv);
    h = xcv_fnv1aStr(h, XFont_family(&font));
    h = xcv_fnv1aInt(h, XFont_pointSize(&font));
    h = xcv_fnv1aInt(h, XFont_pixelSize(&font));
    h = xcv_fnv1aInt(h, XFont_weight(&font));
    h = xcv_fnv1aBool(h, XFont_bold(&font));
    h = xcv_fnv1aBool(h, XFont_italic(&font));
    h = xcv_fnv1aBool(h, XFont_underline(&font));
    h = xcv_fnv1aBool(h, XFont_strikeOut(&font));
    h = xcv_fnv1aBool(h, XFont_overline(&font));
    /* [F-wave root fix] Resolved face identity: glyph pixels depend on the
     * face the font system RESOLVES, not only on the requested fields
     * hashed above. XFontFace_register supports same-name replacement
     * (XFontFace.h), which swaps the raster source while every hashed
     * field stays equal -- the painter's glyphKey already guards against
     * this via XFont_face(&font); the shared fingerprint now does too, so
     * both the legend tile and the static layer (title/axis label glyphs)
     * invalidate on the same event. Pointer mixed as two fixed-endian
     * halves; NULL face hashes the all-zero sentinel. */
    if (xcv_tileFpCompleteEnabled()) {
        const XFontFace* face = XFont_face(&font);
        uintptr_t faceAddr = (uintptr_t)face;
        h = xcv_fnv1aU32(h, (uint32_t)(faceAddr & 0xFFFFFFFFu));
        h = xcv_fnv1aU32(h, (uint32_t)(faceAddr >> 32));
        h = xcv_fnv1aInt(h, face ? (int)XFontFace_kind(face) : 0);
    }
    /* XClassDeinit 是 XClass_deinit_base 的裸别名宏（无 XClass
     * 转换）；此处显式转换既释放深拷贝字体又免新增指针类型诊断。 */
    XClassDeinit((XClass*)&font);
    /* 调色板窗口文本色（标题画刷为 0 时的回退色，随调色板变化）。 */
    h = xcv_fnv1aU32(h, xcv_color(cv, XPaletteColorRole_WindowText));
    return h;
}
#endif /* XCHARTVIEW_STATIC_LAYER_ON */

/**
 * @brief 静态五件套：背景+背景笔、绘图区背景（可见+画刷/画笔）、标题、
 *        坐标轴网格。直画路径与层重建路径共用（同代码保证逐位一致）。
 * @param dirty 直画时为脏区（填充矩形先与脏区求交、脏区外文本跳过，
 *              渐变仍按锚定矩形逐像素求值——裁剪只省合成不省求值）；
 *              层重建传 NULL（全量渲进层，脏区约束由 blit 承担）。
 * @note STATIC_LAYER=0 时直画路径调用本函数，操作序列与既有管线一致。
 */
static void xcv_paintStaticContent(XChartView* cv, XPainter* painter,
                                   const XRect* bounds, const XRect* titleR,
                                   const XRect* plotR, const XRect* dirty)
{
    XRect bgRect;
    XRect paRect;
    if (!cv->m_chart) return;
    bgRect = *bounds;
    if (dirty)
        bgRect = XRect_intersected(&bgRect, dirty);
    if (cv->m_chart->m_backgroundVisible) {
        xcv_fillChartBackground(cv, painter, bounds, &bgRect);
        if (cv->m_chart->m_backgroundPen != 0) {
            XPainter_setPen(painter, cv->m_chart->m_backgroundPen);
            XPainter_drawRect(painter, bounds);
        }
    }
    if (cv->m_chart->m_plotAreaBackgroundVisible) {
        paRect = *plotR;
        if (dirty)
            paRect = XRect_intersected(&paRect, dirty);
        if (cv->m_chart->m_plotAreaBackgroundBrush != 0)
            XPainter_fillRect(painter, &paRect,
                              cv->m_chart->m_plotAreaBackgroundBrush);
        if (cv->m_chart->m_plotAreaBackgroundPen != 0) {
            XPainter_setPen(painter, cv->m_chart->m_plotAreaBackgroundPen);
            XPainter_drawRect(painter, plotR);
        }
    }
    if (!xcv_titleEmpty(cv->m_chart))
        xcv_paintTitle(cv, painter, titleR, dirty);
    xcv_paintAxes(cv, painter, plotR, dirty);
}

#if XCHARTVIEW_STATIC_LAYER_ON
/**
 * @brief 把静态五件套渲进层画布（dirty=NULL 全量；对标 DeviceCoordinate
 *        Cache 的位图重建）。
 * @details 层画布尺寸/格式未变时直接复用（resize 失效挂钩只清
 *          m_staticValid，画布在此按需重分配）；每次重建先清为全透明
 *          （对标保留层/grab 快照画布语义）：半透明背景下层内合成 =
 *          五件套 over 0，回贴 = 五件套 over 目标既有内容，source-over
 *          结合律保证与直画逐位一致。
 * @return 重建成功返回 true；画布分配失败返回 false（调用方回退直画）。
 */
static bool xcv_staticLayerRebuild(XChartView* cv, const XRect* bounds,
                                   const XRect* titleR, const XRect* plotR,
                                   XImageFormat format)
{
    XPainter painter;
    if (!cv || !bounds || bounds->width <= 0 || bounds->height <= 0)
        return false;
    if (XImage_isNull(&cv->m_staticLayer) ||
        XImage_width(&cv->m_staticLayer) != bounds->width ||
        XImage_height(&cv->m_staticLayer) != bounds->height ||
        XImage_format(&cv->m_staticLayer) != format) {
        if (!XImage_reinit_ex(&cv->m_staticLayer, bounds->width,
                              bounds->height, format))
            return false;
    }
    XImage_fillRect(&cv->m_staticLayer, NULL, 0u);
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, &cv->m_staticLayer)) {
        XPainter_deinit(&painter);
        return false;
    }
    /* 层画布不继承 paintOffset 平移与脏区裁剪：层像素坐标即控件本地
     * 坐标；blit 时经目标绘制器既有平移/裁剪落位。 */
    xcv_paintStaticContent(cv, &painter, bounds, titleR, plotR, NULL);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    return true;
}
#endif /* XCHARTVIEW_STATIC_LAYER_ON */

#if XCHARTVIEW_STATIC_LAYER_ON
/** @brief 绘制图例（定义见下；瓦片重建先于其定义处引用，前向声明）。 */
static void xcv_paintLegend(XChartView* self, XPainter* painter,
                            const XRect* legendR, const XRect* dirty);

/** @brief 图例瓦片纵向余量（像素）：行循环保证落笔行起点在图例区内，
 *         但行内 drawText 的字形盒（约 y+8..y+28，同 xcv_textVisible
 *         的 20px 可见带）可延伸过图例区底界；瓦片按区高+余量分配，
 *         直画可触达的像素瓦片同样可触达（长序列名横向同理，瓦片横向
 *         取图例区起点到控件右缘），保证贴回与直画逐位一致。 */
#define XCV_LEGEND_TILE_SLACK 48

/** @brief 图例瓦片顶部余量（像素；t218c/夜一证据图修复）：drawText 以
 *         基线为锚（XPainter_drawText 第 3 参 baselineY，字形顶部=
 *         baselineY−box_h−ofs_y，见 XPainter.c painter8x16GlyphOriginY），
 *         首行基线=legendR.y+10，而字形升部（box_h+ofs_y）>10——首行
 *         字形墨迹可上探 legendR.y 之上 2~4px（夜一 demo 实测 3 行、
 *         57px：直画有墨、瓦片贴回纯白=B 侧字形顶带丢失）。瓦片画布
 *         顶边原与 legendR.y 齐平，把这段墨迹裁在画布外；顶部余量让
 *         瓦片同样可触达（覆盖像素字号 ≤26 的升部余量，与底部 SLACK
 *         同一"直画可达=瓦片可达"纪律），贴回原点同步上移。 */
#define XCV_LEGEND_TILE_TOP_SLACK 16

/**
 * @brief 把图例渲进保留瓦片（保留缓存一期；XGUI_CHART_STATIC_CACHE=1）。
 * @details 复用 xcv_paintLegend（同代码保证与直画逐位一致）：瓦片画布
 *          坐标系平移 -图例区原点后按既有绝对坐标绘制。每次重建先清为
 *          全透明（同 xcv_staticLayerRebuild 画布语义）：图例 over 0，
 *          贴回 = 图例 over 目标既有内容（z 序=直画图例：序列/饼图之上、
 *          橡皮筋之下），source-over 结合律保证逐位一致。
 * @param tileW/tileH 调用方按图例区与控件边界算好的瓦片尺寸（横=区起点
 *        到控件右缘，纵=区高+XCV_LEGEND_TILE_TOP_SLACK+
 *        XCV_LEGEND_TILE_SLACK）。
 * @return 重建成功返回 true；尺寸非法或画布分配失败返回 false（调用方
 *         回退直画）。
 */
static bool xcv_legendLayerRebuild(XChartView* cv, const XRect* legendR,
                                   int tileW, int tileH, XImageFormat format)
{
    XPainter painter;
    if (!cv || !legendR || tileW <= 0 || tileH <= 0)
        return false;
    if (XImage_isNull(&cv->m_legendLayer) ||
        XImage_width(&cv->m_legendLayer) != tileW ||
        XImage_height(&cv->m_legendLayer) != tileH ||
        XImage_format(&cv->m_legendLayer) != format) {
        if (!XImage_reinit_ex(&cv->m_legendLayer, tileW, tileH, format))
            return false;
    }
    XImage_fillRect(&cv->m_legendLayer, NULL, 0u);
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, &cv->m_legendLayer)) {
        XPainter_deinit(&painter);
        return false;
    }
    /* 瓦片画布不继承 paintOffset 平移与脏区裁剪：瓦片像素坐标=控件本地
     * 坐标减瓦片原点（图例区原点上移 TOP_SLACK，见
     * XCV_LEGEND_TILE_TOP_SLACK 注）；贴回时经目标绘制器既有平移/裁剪
     * 落位，贴回原点与此处同式（xcv_renderToImage 图例段）。 */
    XPainter_translate(&painter, -(float)legendR->x,
                       -(float)(legendR->y - XCV_LEGEND_TILE_TOP_SLACK));
    xcv_paintLegend(cv, &painter, legendR, NULL);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    return true;
}
#endif /* XCHARTVIEW_STATIC_LAYER_ON */

#if XCHARTVIEW_STATIC_LAYER_ON
/** @brief 图例瓦片内容不透明性 gate（t218c 半透明双合成修复）。
 * @details 瓦片路径的逐位一致依赖 source-over 结合律下的无损中间存储：
 *          直画=色块/字形一步 over 背景；瓦片=先渲进全透明画布（预乘
 *          8bit 存储量化一次）再 drawImage over 背景（第二次舍入）。
 *          内容全不透明（alpha=255）时预乘恒等、两步=一步逐位一致；
 *          任一图例色带 alpha<255（如面积序列 0x5516AFA9 半透明色板）
 *          时两次舍入可差 ±1/通道（t218c SW 实测 12px 翻转；GPU 预乘
 *          管线放大为整块 12x12 色板 144px）。本 gate 按 xcv_paintLegend
 *          同源取色链（序列色→柱组画刷→主题渐变/主题色；文本=调色板
 *          WindowText）逐项核验 alpha，不满足即回退直画——回退路径
 *          逐位=无瓦片现状，正确性优先于缓存收益。 */
static bool xcv_legendTileContentOpaque(const XChartView* cv)
{
    const XChart* chart;
    uint32_t text;
    int i;
    int k;
    if (!cv || !cv->m_chart) return false;
    chart = cv->m_chart;
    text = xcv_color(cv, XPaletteColorRole_WindowText);
    if ((text >> 24) != 0xFFu) return false;
    for (i = 0; i < chart->m_lineCount; ++i) {
        const XLineSeries* s = chart->m_lineSeries[i];
        uint32_t color = s->m_base.m_color != 0
            ? s->m_base.m_color : xcv_seriesColor(cv, s, i);
        if ((color >> 24) != 0xFFu) return false;
    }
    for (k = 0; k < chart->m_barCount; ++k) {
        /* 柱色经判型取（六个变体混装、只有 XBarSeries 有 m_color）。 */
        const XAbstractBarSeries* b = chart->m_barSeries[k];
        const XBarSet* set0 = b ? XAbstractBarSeries_barSetAt(b, 0) : NULL;
        uint32_t setBrush = set0 ? XBarSet_brush(set0) : 0;
        uint32_t seriesColor = xcv_barSeriesColor(b);
        uint32_t color = seriesColor != 0
            ? seriesColor
            : (setBrush != 0
                   ? setBrush
                   : XChart_themeGradientColor(cv->m_chart, k, 0.5));
        if ((color >> 24) != 0xFFu) return false;
    }
    for (k = 0; k < chart->m_scatterCount; ++k) {
        const XScatterSeries* sc = chart->m_scatterSeries[k];
        uint32_t color = sc->m_base.m_color != 0
            ? sc->m_base.m_color : xcv_seriesColor(cv, sc, k);
        if ((color >> 24) != 0xFFu) return false;
    }
    for (k = 0; k < chart->m_areaCount; ++k) {
        const XAreaSeries* ar = chart->m_areaSeries[k];
        uint32_t color = ar->m_color != 0
            ? ar->m_color : xcv_seriesColor(cv, ar, k);
        if ((color >> 24) != 0xFFu) return false;
    }
    for (k = 0; k < chart->m_splineCount; ++k) {
        const XSplineSeries* sp = chart->m_splineSeries[k];
        uint32_t color = sp->m_base.m_base.m_color != 0
            ? sp->m_base.m_base.m_color : xcv_seriesColor(cv, sp, k);
        if ((color >> 24) != 0xFFu) return false;
    }
    if (chart->m_pieSeries) {
        const XPieSeries* pie = chart->m_pieSeries;
        for (k = 0; k < pie->m_count; ++k) {
            const XPieSlice* slice = pie->m_slices[k];
            uint32_t color = (slice && XPieSlice_color(slice) != 0)
                ? XPieSlice_color(slice) : XChart_themeColor(cv->m_chart, k);
            if ((color >> 24) != 0xFFu) return false;
        }
    }
    return true;
}
#endif /* XCHARTVIEW_STATIC_LAYER_ON */

/** @brief 数据点 → 屏幕坐标（按轴范围缩放；前向声明，定义见后）。 */
static void xcv_mapPoint(const XChartView* self, const XRect* plotR,
                         double x, double y, int* sx, int* sy);

/** @brief 绘制单个点标记（圆/方；选中色；对标 Qt 的 ChartMarker）。 */
static void xcv_drawMarker(XPainter* painter, int sx, int sy, double size,
                           uint32_t fill, uint32_t border, bool circle)
{
    int r = (int)(size / 2);
    XRect rect;
    if (r < 1) r = 1;
    XRect_init(&rect, sx - r, sy - r, r * 2, r * 2);
    XPainter_setBrush(painter, fill);
    XPainter_setPen(painter, border);
    XPainter_setPenWidth(painter, 1);
#if XPAINTER_SHAPE_ON
    if (circle) {
        XPainter_drawEllipse(painter, &rect);
        return;
    }
#endif /* XPAINTER_SHAPE_ON */
    XPainter_fillRect(painter, &rect, fill);
    XPainter_setBrush(painter, border);
    XPainter_drawRect(painter, &rect);
}

/** @brief 绘制单个点标签（居中于点上方；对标 Qt 点标签落位）。 */
static void xcv_drawPointLabel(XPainter* painter, int sx, int sy,
                               const char* fmt, double x, double y,
                               uint32_t color)
{
    char buf[160];
    int w;
    xcv_formatPointLabel(buf, sizeof(buf), fmt, x, y);
    if (buf[0] == '\0') return;
    w = (int)XStrlen(buf) * 4;
    XPainter_drawText(painter, sx - w / 2, sy - 3, buf, color);
}

/** @brief 绘制最佳拟合线（对标 QXYSeriesPrivate::drawBestFitLine）。 */
static void xcv_drawBestFitLine(XChartView* self, XPainter* painter,
                                const XRect* plotR, XXYSeries* xy)
{
    double slope;
    double intercept;
    double minX;
    double maxX;
    int x0;
    int y0;
    int x1;
    int y1;
    uint32_t color;
    if (!self->m_chart || !self->m_chart->m_axisXAny) return;
    if (!XXYSeries_bestFitLineEquation(xy, &slope, &intercept)) return;
    if (!XChart_xRange(self->m_chart, &minX, &maxX)) return;
    xcv_mapPoint(self, plotR, minX, slope * minX + intercept, &x0, &y0);
    xcv_mapPoint(self, plotR, maxX, slope * maxX + intercept, &x1, &y1);
    color = xy->m_bestFitColor != 0 ? xy->m_bestFitColor : xy->m_color;
    XPainter_setPen(painter, color);
    XPainter_setPenWidth(painter,
        (int)(xy->m_bestFitWidth > 0 ? xy->m_bestFitWidth : 2));
    XPainter_drawLine(painter, x0, y0, x1, y1);
}

/** @brief 取 XY 点级颜色（配置优先；选中用选中色；前向声明）。 */
static uint32_t xcv_pointColor(const XXYSeries* xy, int index,
                               uint32_t base, bool selected);
/** @brief 取 XY 点级尺寸（配置优先；前向声明）。 */
static double xcv_pointSize(const XXYSeries* xy, int index, double base);

/** @brief XY 序列公共：点标记 + 点标签（线/样条/散点复用）。
 * @details baseColor 由调用方按序列全局序（R-40）与序列色解析后传入，
 *          此处不再重复取色。 */
static void xcv_drawXyPoints(XChartView* self, XPainter* painter,
                             const XRect* plotR, XXYSeries* xy,
                             uint32_t baseColor, bool scatter, int markerShape)
{
    uint32_t color;
    uint32_t labelColor;
    const char* fmt;
    int pi;
    if (!self->m_chart) return;
    if (!xy->m_pointsVisible && !xy->m_pointLabelsVisible) return;
    color = baseColor;
    labelColor = xy->m_pointLabelsColor != 0
        ? xy->m_pointLabelsColor : self->m_chart->m_themeLabelBrush;
    fmt = XXYSeries_pointLabelsFormat_2(xy);
    if (xy->m_pointLabelsVisible)
        xcv_applyLabelFont(painter, (const XWidget*)self,
            XXYSeries_pointLabelsFontFamily_2(xy),
            XXYSeries_pointLabelsFontSize(xy));
    for (pi = 0; pi < xy->m_count; ++pi) {
        int sx;
        int sy;
        double ms;
        uint32_t pointColor;
        bool selected;
        bool circle;
        xcv_mapPoint(self, plotR, xy->m_points[pi].x,
                     xy->m_points[pi].y, &sx, &sy);
        selected = XXYSeries_isPointSelected(xy, pi);
        pointColor = xcv_pointColor(xy, pi, color, selected);
        ms = xcv_pointSize(xy, pi, xy->m_markerSize);
        if (ms <= 0) ms = xy->m_markerSize > 0 ? xy->m_markerSize : 8.0;
        circle = !scatter || markerShape == XScatterSeriesMarkerShape_Circle;
        /* 散点序列的标记由 xcv_paintScatter 绘制，这里只负责标签。 */
        if (xy->m_pointsVisible && !scatter) {
            xcv_drawMarker(painter, sx, sy, ms, pointColor, pointColor,
                           circle);
        }
        if (xy->m_pointLabelsVisible) {
#if XPAINTER_CLIP_ON
            if (!xy->m_pointLabelsClipping)
                XPainter_setClipRect(painter, plotR,
                                     XPainterClipOperation_NoClip);
#endif /* XPAINTER_CLIP_ON */
            xcv_drawPointLabel(painter, sx, sy, fmt,
                               xy->m_points[pi].x, xy->m_points[pi].y,
                               labelColor);
#if XPAINTER_CLIP_ON
            if (!xy->m_pointLabelsClipping)
                XPainter_setClipRect(painter, plotR,
                                     XPainterClipOperation_ReplaceClip);
#endif /* XPAINTER_CLIP_ON */
        }
    }
}

/** @brief 取 XY 点级颜色（配置优先；选中用选中色）。 */
static uint32_t xcv_pointColor(const XXYSeries* xy, int index,
                               uint32_t base, bool selected)
{
    uint32_t cfg = XXYSeries_pointColor(xy, index);
    if (selected) {
        uint32_t sc = xy->m_selectedColor != 0 ? xy->m_selectedColor : base;
        return cfg != 0 ? cfg : sc;
    }
    return cfg != 0 ? cfg : base;
}

/** @brief 取 XY 点级尺寸（配置优先）。 */
static double xcv_pointSize(const XXYSeries* xy, int index, double base)
{
    double cfg = XXYSeries_pointSize(xy, index);
    return cfg > 0 ? cfg : base;
}

/** @brief 绘制折线序列（按轴范围缩放 + 点标记/点标签/最佳拟合线）。 */
static void xcv_paintLines(XChartView* self, XPainter* painter,
                           const XRect* plotR)
{
    int si;
    for (si = 0; si < self->m_chart->m_lineCount; ++si) {
        XLineSeries* s = self->m_chart->m_lineSeries[si];
        XXYSeries* xy = &s->m_base;
        uint32_t color = xy->m_color != 0
            ? xy->m_color : xcv_seriesColor(self, s, si);
        int pi;
        if (!XAbstractSeries_isVisible(&xy->m_base) || xy->m_count < 2) continue;
        /* 根因（R-106）配套：此处此前内联了一份「默认方向」的域映射，轴
         * reverse 时线段与点标记/命中检测（xcv_mapPoint，消费 reverse）
         * 映射不一致、线点错位。退化域（rx/ry<=0）整条跳过，与原逐段
         * continue 语义等价。 */
        {
            /* X 走基类轴视图（日期时间轴时 m_axisX 为 NULL，见 xcv_mapPoint）。 */
            XAbstractAxis* ax = self->m_chart->m_axisXAny;
            XValueAxis* ay = self->m_chart->m_axisY;
            double rx = ax ? (ax->m_max - ax->m_min) : 0.0;
            double ry = ay ? (ay->m_base.m_max - ay->m_base.m_min) : 0.0;
            if (rx <= 0.0 || ry <= 0.0) continue;
        }
        XPainter_setPen(painter, color);
        XPainter_setPenWidth(painter,
            (int)(xy->m_width > 0 ? xy->m_width : 2));
        for (pi = 0; pi < xy->m_count - 1; ++pi) {
            const XPointF* p0 = &xy->m_points[pi];
            const XPointF* p1 = &xy->m_points[pi + 1];
            int x0; int y0; int x1; int y1;
            xcv_mapPoint(self, plotR, p0->x, p0->y, &x0, &y0);
            xcv_mapPoint(self, plotR, p1->x, p1->y, &x1, &y1);
            XPainter_drawLine(painter, x0, y0, x1, y1);
        }
        if (xy->m_bestFitVisible)
            xcv_drawBestFitLine(self, painter, plotR, xy);
        xcv_drawXyPoints(self, painter, plotR, xy, color, false, 0);
    }
}

/** @brief 绘制饼图（占比扇形 + 标签落位 + holeSize 挖洞成环图）。 */
static void xcv_paintPie(XChartView* self, XPainter* painter,
                         const XRect* plotR)
{
#if XPAINTER_SHAPE_ON
    XPieSeries* pie = self->m_chart->m_pieSeries;
    double sum;
    double angle;
    int cx;
    int cy;
    double base;
    double outer;
    double hole;
    int i;
    int gi;
    if (!pie || pie->m_count <= 0 || !XAbstractSeries_isVisible(&pie->m_base)) return;
    sum = XPieSeries_sum(pie);
    if (sum <= 0) return;
    gi = 0;
    base = (plotR->width < plotR->height ? plotR->width
           : plotR->height) / 2.0;
    outer = base * XPieSeries_pieSize(pie);
    hole = outer * XPieSeries_holeSize(pie);
    cx = plotR->x + (int)(XPieSeries_horizontalPosition(pie) * plotR->width);
    cy = plotR->y + (int)(XPieSeries_verticalPosition(pie) * plotR->height);
    angle = XPieSeries_pieStartAngle(pie);
    for (i = 0; i < pie->m_count; ++i) {
        XPieSlice* slice = pie->m_slices[i];
        double value;
        double frac;
        double sweep;
        uint32_t color;
        uint32_t penColor;
        double penWidth;
        int penWidthPx;
        if (!slice) continue;
        value = XPieSlice_value(slice);
        frac = value / sum;
        sweep = frac * (XPieSeries_pieEndAngle(pie) - XPieSeries_pieStartAngle(pie));
        color = XPieSlice_brush(slice) != 0
            ? XPieSlice_brush(slice)
            : XChart_themeGradientColor(self->m_chart, gi,
                (double)(i + 1) / (double)pie->m_count);
        penWidth = 0;
        XPieSlice_pen(slice, &penColor, &penWidth);
        if (penColor == 0)
            penColor = color;
        penWidthPx = (int)(penWidth > 0 ? penWidth : 1);
        if (penWidthPx < 1) penWidthPx = 1;
        {
            /* 分离突出：沿扇区中线把圆心外移 distance（对标 exploded）。 */
            int scx = cx;
            int scy = cy;
            double a0;
            double a1;
            if (XPieSlice_isExploded(slice)) {
                double am = (angle - sweep / 2) * 3.14159265358979323846 / 180.0;
                double dist = outer * XPieSlice_explodeDistanceFactor(slice);
                scx = cx + (int)(dist * cos(am));
                scy = cy - (int)(dist * sin(am));
            }
            a0 = angle * 3.14159265358979323846 / 180.0;
            a1 = (angle - sweep) * 3.14159265358979323846 / 180.0;
            XPainter_setBrush(painter, color);
            XPainter_setPen(painter, penColor);
            XPainter_setPenWidth(painter, penWidthPx);
            XPainter_drawPie(painter,
                &(XRect){scx - (int)outer, scy - (int)outer,
                         (int)(outer * 2), (int)(outer * 2)},
                (int)(angle * 16), (int)(-sweep * 16));
            if (XPieSlice_isLabelVisible(slice)) {
                double am = (angle - sweep / 2) * 3.14159265358979323846 / 180.0;
                double pos;
                uint32_t lc = XPieSlice_labelColor(slice) != 0
                    ? XPieSlice_labelColor(slice) : 0xFFFFFFFFu;
                switch (XPieSlice_labelPosition(slice)) {
                case XPieSlice_LabelPosition_InsideHorizontal:
                case XPieSlice_LabelPosition_InsideTangential:
                case XPieSlice_LabelPosition_InsideNormal:
                    pos = (outer + hole) * 0.5;
                    break;
                case XPieSlice_LabelPosition_Outside:
                default:
                    pos = outer + outer * XPieSlice_labelArmLengthFactor(slice);
                    break;
                }
                if (pos < hole) pos = hole;
                xcv_applyLabelFont(painter, (const XWidget*)self,
                    XPieSlice_labelFont_2(slice), slice->m_labelFontSize);
                XPainter_drawText(painter,
                    scx + (int)(pos * cos(am)) - 12,
                    scy - (int)(pos * sin(am)),
                    XPieSlice_label_2(slice), lc);
            }
            (void)a0; (void)a1;
        }
        angle -= sweep;
    }
    /* holeSize>0：用背景色填充中心洞（对标环图；渐变背景逐像素一致）。 */
    if (hole > 2.0) {
        XRect holeRect;
        XRect_init(&holeRect, cx - (int)hole, cy - (int)hole,
                   (int)(hole * 2), (int)(hole * 2));
#if XPAINTER_BRUSH_ON
        if (self->m_chart->m_backgroundBrush == 0 &&
            self->m_chart->m_themeBgStart != self->m_chart->m_themeBgEnd) {
            XPainterGradient gradient;
            XPainterGradient_initLinear(&gradient, 0.0f, (float)plotR->y,
                                        0.0f,
                                        (float)(plotR->y + plotR->height));
            XPainterGradient_addStop(&gradient, 0.0f,
                                     self->m_chart->m_themeBgStart);
            XPainterGradient_addStop(&gradient, 1.0f,
                                     self->m_chart->m_themeBgEnd);
            XPainter_setBrushGradient(painter, &gradient);
            XPainter_setPen_2(painter, XPainterPenStyle_NoPen);
            XPainter_drawEllipse(painter, &holeRect);
        } else
#endif /* XPAINTER_BRUSH_ON */
        {
            XPainter_setBrush(painter, xcv_backgroundColor(self));
            XPainter_setPen_2(painter, XPainterPenStyle_NoPen);
            XPainter_drawEllipse(painter, &holeRect);
        }
    }
#else
    /* XPAINTER_SHAPE_ON=0：无扇形绘制能力，饼图在裁剪构建下不渲染。 */
    (void)self;
    (void)painter;
    (void)plotR;
#endif /* XPAINTER_SHAPE_ON */
}

/** @brief 数据点 → 屏幕坐标（按轴范围缩放；轴 reverse 时翻转映射）。
 *  @note  X 侧走**基类轴视图**：日期时间轴挂到 X 位时 m_axisX（数值轴槽）
 *         为 NULL，此前此处直接解引用会崩；日期轴的域值就是毫秒纪元，
 *         与数值轴同一套换算（QDateTimeAxis 同口径）。 */
static void xcv_mapPoint(const XChartView* self, const XRect* plotR,
                         double x, double y, int* sx, int* sy)
{
    XAbstractAxis* ax = self->m_chart->m_axisXAny;
    XValueAxis* ay = self->m_chart->m_axisY;
    double rx;
    double ry;
    if (sx) *sx = plotR->x;
    if (sy) *sy = plotR->y;
    if (!ax || !ay) return;
    rx = ax->m_max - ax->m_min;
    ry = ay->m_base.m_max - ay->m_base.m_min;
    if (rx <= 0) rx = 1;
    if (ry <= 0) ry = 1;
    /* 根因（R-106）：轴 m_reverse 此前只存不用。对标 QAbstractAxis
     * setReverse 后域方向翻转的语义：reverse X 屏幕比例取 (max-x)，
     * reverse Y 取 (y-min)（默认 Y 向上）。序列点/刻度/命中检测统一
     * 经本函数映射，翻转后保持一致。后续核对 Qt 6.8.3 源码推翻了
     * R-106 deferred 登记「setReverse 会把轴线/标签移至对侧」：
     * verticalaxis.cpp/horizontalaxis.cpp 中轴线（arrow）与刻度停点
     * 仅随 alignment() 定位，不读 isReverse()；reverse 只镜像网格/
     * 刻度/标签沿轴的排列（净效果=刻度值序翻转），轴不换边——故本
     * 实现不移轴，维持映射+刻度值翻转即为对标行为。 */
    /* 极坐标图表：x 轴承担角度、y 轴承担半径（对标 QPolarChart 的
     * Angular/Radial 角色分工）。角度自 12 点方向顺时针，与 Qt
     * PolarDomain 的起始约定一致。 */
    if (XChart_chartType(self->m_chart) == XChart_ChartType_Polar) {
        double frac = ax->m_reverse
            ? (ax->m_max - x) / rx
            : (x - ax->m_min) / rx;
        double radiusFrac = ay->m_base.m_reverse
            ? (y - ay->m_base.m_min) / ry
            : (ay->m_base.m_max - y) / ry;
        double cx = plotR->x + plotR->width / 2.0;
        double cy = plotR->y + plotR->height / 2.0;
        double maxR = (plotR->width < plotR->height
                       ? plotR->width : plotR->height) / 2.0;
        double ang = frac * 6.28318530717958647692;   /* 2*pi */
        double rr = radiusFrac * maxR;
        *sx = (int)(cx + rr * sin(ang));
        *sy = (int)(cy - rr * cos(ang));
        return;
    }
    *sx = plotR->x + (int)((ax->m_reverse
        ? ax->m_max - x
        : x - ax->m_min) / rx * plotR->width);
    *sy = plotR->y + (int)((ay->m_base.m_reverse
        ? y - ay->m_base.m_min
        : ay->m_base.m_max - y) / ry * plotR->height);
}

/** @brief 绘制柱状序列（按 XBarSet 集合分组成组；柱色=柱组画刷，0=主题默认）。 */
/**
 * @brief 绘制柱状序列族（分组 / 堆叠 / 百分比 / 水平四种几何）。
 * @details 按序列的实际 SeriesType 分派几何：
 *          - Bar（默认）        ：同类别内各柱组横向并列；
 *          - StackedBar         ：同类别内各柱组沿数值轴累加堆叠；
 *          - PercentBar         ：先按类别归一化到 100% 再堆叠；
 *          - Horizontal*        ：上述三种的转置（类别沿纵轴、数值沿横轴）。
 *          四种共用同一套颜色/画笔/标签逻辑，保证外观一致。
 * @param self 目标视图。
 * @param painter 绘制器。
 * @param plotR 绘图区矩形。
 * @return 无返回值。
 */
static void xcv_paintBars(XChartView* self, XPainter* painter,
                          const XRect* plotR)
{
    int si;
    for (si = 0; si < self->m_chart->m_barCount; ++si) {
        XAbstractBarSeries* abs = self->m_chart->m_barSeries[si];
        int setCount;
        int catCount;
        int i;
        int j;
        int seriesType;
        bool stacked;
        bool percent;
        bool horizontal;

        if (!abs || abs->m_barSetCount == 0) continue;
        if (!XAbstractSeries_isVisible(&abs->m_base)) continue;

        seriesType = abs->m_base.m_type;
        horizontal = (seriesType == XChartSeriesType_HorizontalBar ||
                      seriesType == XChartSeriesType_HorizontalStackedBar ||
                      seriesType == XChartSeriesType_HorizontalPercentBar);
        stacked = (seriesType == XChartSeriesType_StackedBar ||
                   seriesType == XChartSeriesType_PercentBar ||
                   seriesType == XChartSeriesType_HorizontalStackedBar ||
                   seriesType == XChartSeriesType_HorizontalPercentBar);
        percent = (seriesType == XChartSeriesType_PercentBar ||
                   seriesType == XChartSeriesType_HorizontalPercentBar);

        setCount = abs->m_barSetCount;
        catCount = 0;
        for (j = 0; j < setCount; ++j) {
            int n = XBarSet_count(abs->m_barSets[j]);
            if (n > catCount) catCount = n;
        }
        if (catCount <= 0) continue;

        for (i = 0; i < catCount; ++i) {
            /* 原值（百分比归一化用）。 */
            double rawSum = 0.0;
            double cum = 0.0;
            if (stacked) {
                /* 对标 QAbstractBarSeriesPrivate::categorySum：直接累加原值，
                 * 不取绝对值（负值参与求和，与 Qt 一致）。 */
                for (j = 0; j < setCount; ++j) {
                    if (!abs->m_barSets[j]) continue;
                    rawSum += XBarSet_at(abs->m_barSets[j], i);
                }
            }
            for (j = 0; j < setCount; ++j) {
                XBarSet* set = abs->m_barSets[j];
                double v;
                double base;
                double top;
                uint32_t color;
                uint32_t penColor;
                double penWidth;
                int sx0; int sy0; int sx1; int sy1;
                int x0; int y0; int w; int h;
                XRect barRect;

                if (!set) continue;
                v = XBarSet_at(set, i);
                if (percent) {
                    /* 百分比：value/sum*100；和近似 0 时按 0 处理
                     * （对标 Qt 的 qFuzzyCompare(sum, 0) 保护）。 */
                    if (rawSum > -1e-12 && rawSum < 1e-12)
                        v = 0.0;
                    else
                        v = (v / rawSum) * 100.0;
                }

                color = XBarSet_brush(set) != 0
                    ? XBarSet_brush(set)
                    : XChart_themeGradientColor(self->m_chart, si + j, 0.5);
                if (XBarSet_isBarSelected(set, i)) {
                    uint32_t sc = XBarSet_selectedColor(set);
                    if (sc != 0) color = sc;
                }
                penWidth = 0;
                XBarSet_pen(set, &penColor, &penWidth);
                if (penColor == 0) penColor = color;

                if (stacked) {
                    base = cum;
                    top = cum + v;
                    cum = top;
                } else {
                    base = 0.0;
                    top = v;
                }

                /* 极坐标图表：柱体是环形扇区（Qt PolarBarChartItem 语义）。
                 * 用「内弧 + 外弧」多边形近似；类别 i 占角度区间
                 * [i/N, (i+1)/N]，半径由数值决定。 */
                if (XChart_chartType(self->m_chart) == XChart_ChartType_Polar) {
                    double cx = plotR->x + plotR->width / 2.0;
                    double cy = plotR->y + plotR->height / 2.0;
                    double maxR = (plotR->width < plotR->height
                                   ? plotR->width : plotR->height) / 2.0;
                    XValueAxis* py = self->m_chart->m_axisY;
                    double ay_lo = py ? py->m_base.m_min : 0.0;
                    double ay_span = py
                        ? (py->m_base.m_max - py->m_base.m_min) : 1.0;
                    double rLo;
                    double rHi;
                    double a0;
                    double a1;
                    int steps;
                    int st;
                    XPoint poly[130];
                    int used = 0;
                    if (ay_span <= 0.0) ay_span = 1.0;
                    rLo = (base - ay_lo) / ay_span * maxR;
                    rHi = (top - ay_lo) / ay_span * maxR;
                    if (rLo < 0.0) rLo = 0.0;
                    if (rHi < 0.0) rHi = 0.0;
                    /* 类别 i 的角度区间（含组内细分）。 */
                    {
                        double catSpan = 6.28318530717958647692 /
                                         (double)catCount;
                        double group = catSpan * abs->m_barWidth;
                        double one = stacked ? group
                                             : (setCount > 0
                                                ? group / setCount : group);
                        double aStart = (double)i * catSpan +
                                        (catSpan - group) / 2.0;
                        a0 = aStart + (stacked ? 0.0 : (double)j * one);
                        a1 = a0 + one;
                    }
                    /* 用真实路径构造环形扇区（对标 Qt PolarBarChartItem
                     * 用 QPainterPath::arcTo 组扇形的做法）。外弧/内弧各一次
                     * arcTo，曲线由 XPainterPath 的三次贝塞尔逼近，落笔经
                     * XPainter_fillPath 走路径光栅器——不再用折线近似。 */
                    {
                        XPainterPath* path = (XPainterPath*)XMalloc_System(
                            sizeof(XPainterPath));
                        if (path) {
                            double deg0 = a0 * 180.0 /
                                          3.14159265358979323846;
                            double degSweep = (a1 - a0) * 180.0 /
                                              3.14159265358979323846;
                            XRect outerR;
                            XRect innerR;
                            XPainterPath_init(path);
                            XRect_init(&outerR, (int)(cx - rHi),
                                       (int)(cy - rHi), (int)(rHi * 2),
                                       (int)(rHi * 2));
                            XRect_init(&innerR, (int)(cx - rLo),
                                       (int)(cy - rLo), (int)(rLo * 2),
                                       (int)(rLo * 2));
                            /* 外弧：屏幕角度自 12 点顺时针，转成数学角
                             * （Qt 的 arcTo 以 3 点方向为 0、逆时针为正）。 */
                            XPainterPath_arcMoveTo(path, &outerR,
                                (float)(90.0 - deg0));
                            XPainterPath_arcTo(path, &outerR,
                                (float)(90.0 - deg0), (float)(-degSweep));
                            /* 内弧：反向扫回，闭合成环。 */
                            XPainterPath_lineTo(path,
                                (float)(cx + rLo * sin(a1)),
                                (float)(cy - rLo * cos(a1)));
                            XPainterPath_arcTo(path, &innerR,
                                (float)(90.0 - deg0 - degSweep),
                                (float)degSweep);
                            XPainterPath_closeSubpath(path);
                            XPainter_setPen(painter, penColor);
                            XPainter_setPenWidth(painter,
                                (int)(penWidth > 0 ? penWidth : 1));
                            XPainter_setBrush(painter, color);
                            XPainterPath_setFillRule(path,
                                XPainterFillRule_OddEven);
                            XPainter_fillPath(painter, path);
                            XPainterPath_deinit(path);
                            XFree_System(path);
                        }
                    }
                    continue;
                }
                if (horizontal) {
                    /* 水平：类别沿纵轴（第 i 类占对应行），数值沿横轴。 */
                    double slot = (double)plotR->height / (double)catCount;
                    double group = slot * abs->m_barWidth;
                    double barW = stacked ? group
                                          : (setCount > 0 ? group / setCount
                                                          : group);
                    double gy = plotR->y + (double)i * slot +
                                (slot - group) / 2.0;
                    double by = stacked ? gy : (gy + (double)j * barW);
                    xcv_mapPoint(self, plotR, base, i + 0.5, &sx0, &sy0);
                    xcv_mapPoint(self, plotR, top, i + 0.5, &sx1, &sy1);
                    x0 = sx0 < sx1 ? sx0 : sx1;
                    w = sx0 > sx1 ? sx0 - sx1 : sx1 - sx0;
                    if (w < 1) w = 1;
                    XRect_init(&barRect, x0, (int)by, w, (int)barW);
                    if (barRect.height < 1) barRect.height = 1;
                } else {
                    /* 竖直：类别沿横轴，数值沿纵轴。 */
                    double slot = (double)plotR->width / (double)catCount;
                    double group = slot * abs->m_barWidth;
                    double barW = stacked ? group
                                          : (setCount > 0 ? group / setCount
                                                          : group);
                    double gx = plotR->x + (double)i * slot +
                                (slot - group) / 2.0;
                    double bx = stacked ? gx : (gx + (double)j * barW);
                    xcv_mapPoint(self, plotR, i + 0.5, base, &sx0, &sy0);
                    xcv_mapPoint(self, plotR, i + 0.5, top, &sx1, &sy1);
                    y0 = sy0 < sy1 ? sy0 : sy1;
                    h = sy0 > sy1 ? sy0 - sy1 : sy1 - sy0;
                    if (h < 1) h = 1;
                    XRect_init(&barRect, (int)bx, y0, (int)barW, h);
                    if (barRect.width < 1) barRect.width = 1;
                }

                XPainter_setPen(painter, penColor);
                XPainter_setPenWidth(painter,
                    (int)(penWidth > 0 ? penWidth : 2));
                XPainter_fillRect(painter, &barRect, color);

                /* 柱标签（沿用既有落位规则；水平/竖直各自取边）。 */
                if (abs->m_labelsVisible) {
                    char lbuf[64];
                    int lx;
                    int ly;
                    XSnprintf(lbuf, sizeof(lbuf),
                        XAbstractBarSeries_labelsFormat_2(abs)[0] != '\0'
                            ? XAbstractBarSeries_labelsFormat_2(abs)
                            : "@value", v);
                    if (horizontal) {
                        lx = barRect.x + barRect.width + 4;
                        ly = barRect.y + barRect.height / 2;
                    } else {
                        lx = barRect.x + barRect.width / 2 - 8;
                        switch (abs->m_labelsPosition) {
                        case XAbstractBarSeries_LabelsInsideEnd:
                            ly = barRect.y + 12;
                            break;
                        case XAbstractBarSeries_LabelsInsideBase:
                            ly = barRect.y + barRect.height - 4;
                            break;
                        case XAbstractBarSeries_LabelsOutsideEnd:
                            ly = barRect.y - 4;
                            break;
                        default:
                            ly = barRect.y + barRect.height / 2;
                            break;
                        }
                    }
                    /* 柱标签旋转（对标 QAbstractBarSeries::setLabelsAngle）。 */
                    xcv_applyLabelFont(painter, (const XWidget*)self,
                        XBarSet_labelFont_2(set),
                        XBarSet_labelFontSize(set));
                    {
                        uint32_t lbc = XBarSet_labelBrush(set) != 0
                            ? XBarSet_labelBrush(set)
                            : self->m_chart->m_themeLabelBrush;
                        if (abs->m_labelsAngle != 0) {
                            XPainter_save(painter);
                            XPainter_translate(painter, (float)lx, (float)ly);
                            XPainter_rotate(painter,
                                            (float)abs->m_labelsAngle);
                            XPainter_drawText(painter, 0, 0, lbuf, lbc);
                            XPainter_restore(painter);
                        } else {
                            XPainter_drawText(painter, lx, ly, lbuf, lbc);
                        }
                    }
                }
            }
        }
    }
}


/** @brief 绘制盒须序列（箱体 + 上下须 + 中位线；对标 Qt BoxPlotChartItem）。
 * @details 每个 XBoxSet 的 5 个槽位按 ValuePositions 取值：
 *          LowerExtreme/LowerQuartile/Median/UpperQuartile/UpperExtreme。
 *          x 位置按盒子序号（类别轴），宽度由 boxWidth 比例决定。
 */
static void xcv_paintBoxPlot(XChartView* self, XPainter* painter,
                             const XRect* plotR)
{
    int si;
    for (si = 0; si < self->m_chart->m_boxPlotCount; ++si) {
        XBoxPlotSeries* bs = self->m_chart->m_boxPlotSeries[si];
        uint32_t seriesColor;
        int n;
        int bi;
        if (!bs || !XAbstractSeries_isVisible(&bs->m_base)) continue;
        seriesColor = bs->m_brushColor != 0
            ? bs->m_brushColor : xcv_seriesColor(self, bs, si);
        n = XBoxPlotSeries_count(bs);
        if (n <= 0) continue;
        for (bi = 0; bi < n; ++bi) {
            XBoxSet* box = XBoxPlotSeries_boxSetAt(bs, bi);
            double le;
            double lq;
            double med;
            double uq;
            double ue;
            uint32_t fill;
            uint32_t pen;
            double halfW;
            int cx;
            int yLe; int yLq; int yMed; int yUq; int yUe;
            int yLo; int yHi;
            int x0; int x1;
            XRect body;
            if (!box) continue;
            le = XBoxSet_at(box, XBoxSet_ValuePositions_LowerExtreme);
            lq = XBoxSet_at(box, XBoxSet_ValuePositions_LowerQuartile);
            med = XBoxSet_at(box, XBoxSet_ValuePositions_Median);
            uq = XBoxSet_at(box, XBoxSet_ValuePositions_UpperQuartile);
            ue = XBoxSet_at(box, XBoxSet_ValuePositions_UpperExtreme);
            fill = XBoxSet_brush(box) != 0 ? XBoxSet_brush(box) : seriesColor;
            pen = box->m_penColor != 0 ? box->m_penColor : fill;
            /* 类别轴语义：第 bi 个盒子落在 [bi, bi+1] 区间中心。 */
            xcv_mapPoint(self, plotR, (double)bi + 0.5, ue, &cx, &yUe);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, ue, &cx, &yUe);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, uq, &cx, &yUq);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, med, &cx, &yMed);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, lq, &cx, &yLq);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, le, &cx, &yLe);
            /* 须：上须 uq→ue，下须 le→lq。 */
            XPainter_setPen(painter, pen);
            XPainter_setPenWidth(painter,
                (int)(box->m_penWidth > 0 ? box->m_penWidth : 1));
            XPainter_drawLine(painter, cx, yUq, cx, yUe);
            XPainter_drawLine(painter, cx, yLq, cx, yLe);
            /* 须端帽。 */
            halfW = bs->m_boxWidth > 0 ? bs->m_boxWidth : 0.5;
            {
                int capW = (int)((plotR->width / (double)(n > 0 ? n : 1)) *
                                 halfW * 0.3);
                if (capW < 2) capW = 2;
                XPainter_drawLine(painter, cx - capW, yUe, cx + capW, yUe);
                XPainter_drawLine(painter, cx - capW, yLe, cx + capW, yLe);
            }
            /* 箱体：uq 到 lq。 */
            yLo = (yUq < yLq) ? yUq : yLq;
            yHi = (yUq < yLq) ? yLq : yUq;
            {
                int bodyW = (int)((plotR->width / (double)(n > 0 ? n : 1)) *
                                  halfW);
                if (bodyW < 2) bodyW = 2;
                x0 = cx - bodyW / 2;
                x1 = bodyW;
                XRect_init(&body, x0, yLo, x1, (yHi - yLo) > 0 ? (yHi - yLo) : 1);
            }
            if (bs->m_boxOutlineVisible) {
                XPainter_setBrush(painter, fill);
                XPainter_drawRect(painter, &body);
            } else {
                XPainter_fillRect(painter, &body, fill);
            }
            /* 中位线（横跨箱体）。 */
            XPainter_setPen(painter, pen);
            XPainter_setPenWidth(painter, 2);
            XPainter_drawLine(painter, body.x, yMed, body.x + body.width, yMed);
        }
    }
}

/** @brief 绘制 K 线序列（实体 + 上下影线 + 涨跌配色；对标 Qt CandlestickChartItem）。
 * @details 每个 XCandlestickSet 按 open/close 关系决定涨跌色：close>=open
 *          用 increasingColor，否则 decreasingColor。x 按 set 序号排布。
 */
static void xcv_paintCandlestick(XChartView* self, XPainter* painter,
                                 const XRect* plotR)
{
    int si;
    for (si = 0; si < self->m_chart->m_candlestickCount; ++si) {
        XCandlestickSeries* cs = self->m_chart->m_candlestickSeries[si];
        int n;
        int bi;
        if (!cs || !XAbstractSeries_isVisible(&cs->m_base)) continue;
        n = XCandlestickSeries_count(cs);
        if (n <= 0) continue;
        for (bi = 0; bi < n; ++bi) {
            XCandlestickSet* set = XCandlestickSeries_setAt(cs, bi);
            double open;
            double high;
            double low;
            double close;
            uint32_t color;
            double halfW;
            int cx;
            int yHigh; int yLow; int yOpen; int yClose;
            int x0; int bodyW;
            int yTop; int yBot;
            if (!set) continue;
            open = XCandlestickSet_open(set);
            high = XCandlestickSet_high(set);
            low = XCandlestickSet_low(set);
            close = XCandlestickSet_close(set);
            color = (close >= open) ? cs->m_increasingColor
                                    : cs->m_decreasingColor;
            if (set->m_brushColor != 0) color = set->m_brushColor;
            /* 类别轴语义：第 bi 根落在 [bi, bi+1] 区间中心。 */
            xcv_mapPoint(self, plotR, (double)bi + 0.5, high, &cx, &yHigh);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, low, &cx, &yLow);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, open, &cx, &yOpen);
            xcv_mapPoint(self, plotR, (double)bi + 0.5, close, &cx, &yClose);
            /* 上下影线（细线贯穿 high..low）。 */
            XPainter_setPen(painter, color);
            XPainter_setPenWidth(painter,
                (int)(set->m_penWidth > 0 ? set->m_penWidth : 1));
            XPainter_drawLine(painter, cx, yHigh, cx, yLow);
            /* 实体（open..close）。 */
            halfW = cs->m_bodyWidth > 0 ? cs->m_bodyWidth : 0.8;
            bodyW = (int)((plotR->width / (double)(n > 0 ? n : 1)) * halfW);
            if (bodyW < 2) bodyW = 2;
            x0 = cx - bodyW / 2;
            yTop = (yOpen < yClose) ? yOpen : yClose;
            yBot = (yOpen < yClose) ? yClose : yOpen;
            {
                XRect body;
                XRect_init(&body, x0, yTop, bodyW,
                           (yBot - yTop) > 0 ? (yBot - yTop) : 1);
                if (cs->m_bodyOutlineVisible)
                    XPainter_fillRect(painter, &body, color);
                else
                    XPainter_fillRect(painter, &body, color);
            }
            /* 帽（capsVisible 时在 open/close 处画短横线）。 */
            if (cs->m_capsVisible) {
                int capW = (int)(bodyW * (cs->m_capsWidth > 0
                                          ? cs->m_capsWidth : 0.5));
                if (capW < 2) capW = 2;
                XPainter_drawLine(painter, cx - capW, yOpen, cx + capW, yOpen);
                XPainter_drawLine(painter, cx - capW, yClose, cx + capW, yClose);
            }
        }
    }
}

/** @brief 绘制散点序列（形状标记 + 边框 + 选中色 + 点标签）。 */
static void xcv_paintScatter(XChartView* self, XPainter* painter,
                             const XRect* plotR)
{
    int si;
    for (si = 0; si < self->m_chart->m_scatterCount; ++si) {
        XScatterSeries* s = self->m_chart->m_scatterSeries[si];
        XXYSeries* xy = &s->m_base;
        uint32_t color = xy->m_color != 0
            ? xy->m_color : xcv_seriesColor(self, s, si);
        if (!XAbstractSeries_isVisible(&xy->m_base)) continue;
        {
            int pi;
            for (pi = 0; pi < xy->m_count; ++pi) {
                int sx; int sy;
                double ms;
                uint32_t fill;
                uint32_t border;
                bool selected;
                xcv_mapPoint(self, plotR, xy->m_points[pi].x,
                             xy->m_points[pi].y, &sx, &sy);
                selected = XXYSeries_isPointSelected(xy, pi);
                fill = xcv_pointColor(xy, pi, color, selected);
                border = s->m_borderColor != 0 ? s->m_borderColor : fill;
                ms = xcv_pointSize(xy, pi, xy->m_markerSize);
                if (ms <= 0) ms = 8.0;
                xcv_drawMarker(painter, sx, sy, ms, fill, border,
                    s->m_markerShape != XScatterSeriesMarkerShape_Rectangle);
            }
        }
        xcv_drawXyPoints(self, painter, plotR, xy, color, true,
                         s->m_markerShape);
    }
}

/** @brief 绘制面积序列（上边界折线 + 基线填充）。 */
static void xcv_paintArea(XChartView* self, XPainter* painter,
                          const XRect* plotR)
{
    int si;
    for (si = 0; si < self->m_chart->m_areaCount; ++si) {
        XAreaSeries* s = self->m_chart->m_areaSeries[si];
        XLineSeries* up = s->m_upper;
        uint32_t color = s->m_color != 0
            ? s->m_color : xcv_seriesColor(self, s, si);
        int pi;
        if (!XAbstractSeries_isVisible(&s->m_base) || !up ||
            up->m_base.m_count < 2) continue;
        XPainter_setBrush(painter, color);
        XPainter_setPen(painter, color);
        /* 对标 Qt QAreaSeries（areachartitem.cpp: painter->drawPath）：
           上边界折线 + 基线两步回程构成闭合多边形，一次填充。此前逐段
           矩形近似在下降段过填（填到线上方）、上升段欠填（楔形空隙）。 */
        {
            /* 根因（R-39）：填充此前用定长 poly[128] 并钳 126 点静默
             * 截断，描边却画全量——>126 点面积图填充残缺，违背 §3.2
             * 「无静默截断」声明。改为按点数动态容量：上边界全点 +
             * 基线 2 点，填充与描边同源（分配失败仅退化为不填充，
             * 不再产出残缺图形）。 */
            int count = up->m_base.m_count;
            XPoint* poly = (XPoint*)XMalloc_System(
                sizeof(XPoint) * (size_t)(count + 2));
            int used = 0;
            int bx;
            int by;
            int i;
            if (poly) {
                for (i = 0; i < count; ++i) {
                    int sx;
                    int sy;
                    xcv_mapPoint(self, plotR, up->m_base.m_points[i].x,
                                 up->m_base.m_points[i].y, &sx, &sy);
                    poly[used].x = sx;
                    poly[used].y = sy;
                    ++used;
                }
                /* 极坐标图表：基线回程沿**圆弧**走（不能直线穿过圆心，
                 * 否则扇形被切成三角形）。用 XPainterPath 组路径：
                 * 上边界为 lineTo 折线，基线为 arcTo 圆弧，闭合后填充。 */
                if (XChart_chartType(self->m_chart) == XChart_ChartType_Polar) {
                    XValueAxis* py2 = self->m_chart->m_axisY;
                    double ayLo = py2 ? py2->m_base.m_min : 0.0;
                    double aySpan = py2
                        ? (py2->m_base.m_max - py2->m_base.m_min) : 1.0;
                    double baseR;
                    double pCx = plotR->x + plotR->width / 2.0;
                    double pCy = plotR->y + plotR->height / 2.0;
                    double pMaxR = (plotR->width < plotR->height
                                    ? plotR->width : plotR->height) / 2.0;
                    XPainterPath* path = (XPainterPath*)XMalloc_System(
                        sizeof(XPainterPath));
                    if (aySpan <= 0.0) aySpan = 1.0;
                    baseR = (s->m_baseValue - ayLo) / aySpan * pMaxR;
                    if (baseR < 0.0) baseR = 0.0;
                    if (path) {
                        XRect baseR_rect;
                        double aFirst;
                        double aLast;
                        double sweepDeg;
                        XPainterPath_init(path);
                        /* 上边界折线。 */
                        for (i = 0; i < used; ++i) {
                            if (i == 0)
                                XPainterPath_moveTo(path, (float)poly[0].x,
                                                    (float)poly[0].y);
                            else
                                XPainterPath_lineTo(path, (float)poly[i].x,
                                                    (float)poly[i].y);
                        }
                        /* 基线圆弧：从末端角度回退到起点角度。 */
                        aFirst = up->m_base.m_points[0].x;
                        aLast = up->m_base.m_points[count - 1].x;
                        {
                            double axLo = self->m_chart->m_axisX
                                ? self->m_chart->m_axisX->m_base.m_min : 0.0;
                            double axSpan = self->m_chart->m_axisX
                                ? (self->m_chart->m_axisX->m_base.m_max -
                                   self->m_chart->m_axisX->m_base.m_min)
                                : 1.0;
                            double f0;
                            double f1;
                            if (axSpan <= 0.0) axSpan = 1.0;
                            f0 = (aFirst - axLo) / axSpan;
                            f1 = (aLast - axLo) / axSpan;
                            if (f1 < f0) { double tt = f0; f0 = f1; f1 = tt; }
                            /* 屏幕角（12 点顺时针）→ 数学角。 */
                            sweepDeg = (f1 - f0) * 360.0;
                            XRect_init(&baseR_rect,
                                (int)(pCx - baseR), (int)(pCy - baseR),
                                (int)(baseR * 2), (int)(baseR * 2));
                            XPainterPath_arcTo(path, &baseR_rect,
                                (float)(90.0 - f1 * 360.0),
                                (float)sweepDeg);
                        }
                        XPainterPath_closeSubpath(path);
                        XPainter_setBrush(painter, color);
                        XPainterPath_setFillRule(path,
                            XPainterFillRule_OddEven);
                        XPainter_fillPath(painter, path);
                        XPainterPath_deinit(path);
                        XFree_System(path);
                    }
                } else {
                    xcv_mapPoint(self, plotR, up->m_base.m_points[count - 1].x,
                                 s->m_baseValue, &bx, &by);
                    poly[used].x = bx;
                    poly[used].y = by;
                    ++used;
                    xcv_mapPoint(self, plotR, up->m_base.m_points[0].x,
                                 s->m_baseValue, &bx, &by);
                    poly[used].x = bx;
                    poly[used].y = by;
                    ++used;
                    XPainter_drawPolygon(painter, poly, used,
                                         XPainterFillRule_OddEven);
                }
                XFree_System(poly);
            }
        }
        {
            int px; int py; int i;
            for (i = 0; i < up->m_base.m_count - 1; ++i) {
                xcv_mapPoint(self, plotR, up->m_base.m_points[i].x,
                             up->m_base.m_points[i].y, &px, &py);
                {
                    int qx; int qy;
                    xcv_mapPoint(self, plotR, up->m_base.m_points[i + 1].x,
                                 up->m_base.m_points[i + 1].y, &qx, &qy);
                    XPainter_drawLine(painter, px, py, qx, qy);
                }
            }
        }
        /* 面积上边界点标记 + 点标签（对标 QAreaSeries 点标签）。 */
        if (s->m_pointsVisible || s->m_pointLabelsVisible) {
            int pi;
            uint32_t border = s->m_borderColor != 0
                ? s->m_borderColor : color;
            for (pi = 0; pi < up->m_base.m_count; ++pi) {
                int sx; int sy;
                xcv_mapPoint(self, plotR, up->m_base.m_points[pi].x,
                             up->m_base.m_points[pi].y, &sx, &sy);
                if (s->m_pointsVisible) {
                    xcv_drawMarker(painter, sx, sy,
                        up->m_base.m_markerSize > 0
                            ? up->m_base.m_markerSize : 8.0,
                        color, border, true);
                }
                if (s->m_pointLabelsVisible) {
#if XPAINTER_CLIP_ON
                    if (!s->m_pointLabelsClipping)
                        XPainter_setClipRect(painter, plotR,
                                             XPainterClipOperation_NoClip);
#endif /* XPAINTER_CLIP_ON */
                    xcv_applyLabelFont(painter, (const XWidget*)self,
                        XAreaSeries_pointLabelsFontFamily_2(s),
                        XAreaSeries_pointLabelsFontSize(s));
                    xcv_drawPointLabel(painter, sx, sy,
                        XAreaSeries_pointLabelsFormat_2(s),
                        up->m_base.m_points[pi].x,
                        up->m_base.m_points[pi].y,
                        s->m_pointLabelsColor != 0
                            ? s->m_pointLabelsColor
                            : self->m_chart->m_themeLabelBrush);
#if XPAINTER_CLIP_ON
                    if (!s->m_pointLabelsClipping)
                        XPainter_setClipRect(painter, plotR,
                                             XPainterClipOperation_ReplaceClip);
#endif /* XPAINTER_CLIP_ON */
                }
            }
        }
    }
}

/** @brief 绘制样条序列（Catmull-Rom 插值，每段 8 细分）。 */
static void xcv_paintSpline(XChartView* self, XPainter* painter,
                            const XRect* plotR)
{
    int si;
    for (si = 0; si < self->m_chart->m_splineCount; ++si) {
        XSplineSeries* s = self->m_chart->m_splineSeries[si];
        uint32_t color = s->m_base.m_base.m_color != 0
            ? s->m_base.m_base.m_color : xcv_seriesColor(self, s, si);
        int pi;
        if (!XAbstractSeries_isVisible(&s->m_base.m_base.m_base) ||
            s->m_base.m_base.m_count < 2) continue;
        XPainter_setPen(painter, color);
        for (pi = 0; pi < s->m_base.m_base.m_count - 1; ++pi) {
            int sub;
            /* 标准插值 Catmull-Rom：段 [P[i]→P[i+1]] 的四控制点
             * (P0,P1,P2,P3) = (P[i-1],P[i],P[i+1],P[i+2])，端点外取
             * 重复端点（与 Qt SplineChartItem::calculateControlPoints
             * 的端点控制点回退口径一致；Qt 本体走三对角 Bezier 控制
             * 点解，此处为其最小等价的参数化样条，@note）。修复
             * night #63：原实现把段终点写为 P[i+1]、P3 侧错取
             * P[i-1]，段末切线方向镜像导致相邻段过冲自交成小环。 */
            XPointF p1 = s->m_base.m_base.m_points[pi];          /* P1 段起点 */
            XPointF p2 = s->m_base.m_base.m_points[pi + 1];      /* P2 段终点 */
            XPointF p0 = pi > 0 ? s->m_base.m_base.m_points[pi - 1] : p1;  /* P0 */
            XPointF p3 = pi + 2 < s->m_base.m_base.m_count
                             ? s->m_base.m_base.m_points[pi + 2] : p2;     /* P3 */
            for (sub = 0; sub < 8; ++sub) {
                double t0 = (double)sub / 8;
                double t1 = (double)(sub + 1) / 8;
                double x0; double y0; double x1; double y1;
                int sx0; int sy0; int sx1; int sy1;
                x0 = 0.5 * ((2 * p1.x) + (-p0.x + p2.x) * t0 +
                     (2 * p0.x - 5 * p1.x + 4 * p2.x - p3.x) * t0 * t0 +
                     (-p0.x + 3 * p1.x - 3 * p2.x + p3.x) * t0 * t0 * t0);
                y0 = 0.5 * ((2 * p1.y) + (-p0.y + p2.y) * t0 +
                     (2 * p0.y - 5 * p1.y + 4 * p2.y - p3.y) * t0 * t0 +
                     (-p0.y + 3 * p1.y - 3 * p2.y + p3.y) * t0 * t0 * t0);
                x1 = 0.5 * ((2 * p1.x) + (-p0.x + p2.x) * t1 +
                     (2 * p0.x - 5 * p1.x + 4 * p2.x - p3.x) * t1 * t1 +
                     (-p0.x + 3 * p1.x - 3 * p2.x + p3.x) * t1 * t1 * t1);
                y1 = 0.5 * ((2 * p1.y) + (-p0.y + p2.y) * t1 +
                     (2 * p0.y - 5 * p1.y + 4 * p2.y - p3.y) * t1 * t1 +
                     (-p0.y + 3 * p1.y - 3 * p2.y + p3.y) * t1 * t1 * t1);
                xcv_mapPoint(self, plotR, x0, y0, &sx0, &sy0);
                xcv_mapPoint(self, plotR, x1, y1, &sx1, &sy1);
                XPainter_drawLine(painter, sx0, sy0, sx1, sy1);
            }
        }
        if (s->m_base.m_base.m_bestFitVisible)
            xcv_drawBestFitLine(self, painter, plotR, &s->m_base.m_base);
        xcv_drawXyPoints(self, painter, plotR, &s->m_base.m_base, color, false, 0);
    }
}

/** @brief 绘制图例（色块 + 序列名；行包围盒与脏区不相交时跳过）。
 *  @details [排版与绘制同源] 列数/列宽/行数全部来自 xcv_legendMeasure
 *           （与 xcv_legendPlace 同一份计算），因此每条图例都能完整落在
 *           图例区内：旧实现写死 145px 宽 + 140px 脏区估宽，长文本
 *           （"浊度1(NTU) 12.12~13.5"）被控件右缘硬裁成省略号；行数上限
 *           6 行还会吞掉第 7 条以后的条目。列优先排布：装不下就分列。 */
static void xcv_paintLegend(XChartView* self, XPainter* painter,
                            const XRect* legendR, const XRect* dirty)
{
    XcvLegendLayout lay;
    uint32_t text = xcv_color(self, XPaletteColorRole_WindowText);
    int i;
    if (!legendR) return;
    /* 图例区高 = 行数×行高（xcv_legendPlace 保证），据此反推同一份排版。 */
    xcv_legendMeasure(self, legendR->height, &lay);
    if (lay.m_count <= 0) {
        XClassDeinit((XClass*)&lay.m_font);
        return;
    }
    /* XLegend 标签色覆盖（对标 QLegend::labelColor；0=调色板默认）。 */
    if (self->m_chart->m_legend &&
        self->m_chart->m_legend->m_labelBrushColor != 0)
        text = self->m_chart->m_legend->m_labelBrushColor;
    XPainter_setFont(painter, &lay.m_font);
    for (i = 0; i < lay.m_count && i < XCV_LEGEND_MAX_ITEMS; ++i) {
        const int col = (lay.m_rows > 0) ? (i / lay.m_rows) : 0;
        const int row = (lay.m_rows > 0) ? (i % lay.m_rows) : 0;
        int x;
        int y;
        if (col >= lay.m_cols) break;
        x = legendR->x + lay.m_colX[col];
        y = legendR->y + row * XCV_LEGEND_ROW_H;
        if (!xcv_textVisible(dirty, x, y, lay.m_colW[col])) continue;
        XPainter_fillRect(painter, &(XRect){x, y, 12, 12},
                          lay.m_items[i].m_color);
        XPainter_drawText(painter, x + XCV_LEGEND_TEXT_DX, y + 10,
                          lay.m_items[i].m_text ? lay.m_items[i].m_text : "",
                          text);
    }
    /* 字体副本在函数尾恰好释放一次（对照 xcv_paintTitle/xcv_paintAxes
     * 的同一契约；R-37 曾因放在循环体内导致多轮二次释放）。 */
    XClassDeinit((XClass*)&lay.m_font);
}

/** @brief 渲染整张图表到图像（paintEvent 与 renderToImage 共用管线）。
 * @param dirty paintEvent 脏区（控件本地坐标）；NULL 表示全图离屏渲染。
 * @details 对标 Qt QWidgetPrivate::drawWidget 在派发 paintEvent 前执行
 *          setSystemClip(toBePainted) 的语义：稳态小脏区刷新（如性能
 *          悬浮层重叠）只重绘脏区内容，不再全图重画。
 *          §10.2 第一期：STATIC_LAYER_ON 时入口先算指纹，命中静态层
 *          直接 blit（受 dirty/clip 约束），未命中重建层再 blit；序列
 *          （lines/spline/area/bars/scatter/pie）照旧现绘（XY/柱五类
 *          在 dirty∩plotR 为空时整段早退，XGUI_CHART_DIRTY_CULL=0 回
 *          退；pie 在图例段不受此限），plot 裁剪
 *          语义不变；renderToImage(dirty=NULL) 公共 API 逐位语义不变
 *          （层=五件套 over 全透明，回贴=over 目标既有内容，与直画
 *          同为 source-over 结合律同轮次同舍入）。
 *          保留缓存一期（XGUI_CHART_STATIC_CACHE=1，默认关）：图例另
 *          缓进控件私有瓦片，图例段以一次 drawImage 贴回替代逐项现绘
 *          （z 序不变；脏区与瓦片区不相交整段跳过）；失效从粗——尺寸/
 *          格式失配、指纹变化、resize/updateChart/setChart 整体失效
 *          重绘。开关关/旁路/瓦片不可用逐位回退既有直画路径。 */
static bool xcv_renderToImage(XChartView* cv, XImage* image,
                              const XRect* dirty)
{
    XPainter painter;
    XPoint offset;
    XRect titleR;
    XRect plotR;
    XRect legendR;
    XRect bounds;
#if XCHARTVIEW_PROFILE
    int64_t profFpUs = 0;
    int64_t profBlitUs = 0;
    int64_t profRebuildUs = 0;
    int64_t profSeriesUs = 0;
    int64_t profLegendUs = 0;
    int64_t profT = -1;
#endif /* XCHARTVIEW_PROFILE */
#if XCHARTVIEW_STATIC_LAYER_ON
    uint64_t staticFp = 0;
    bool layerHit = false;
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    if (!cv || !image || !cv->m_chart) return false;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return false;
    }
    offset = XWidget_paintOffset((XWidget*)cv);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
#if XPAINTER_CLIP_ON
    if (dirty)
        XPainter_setClipRect(&painter, dirty,
                             XPainterClipOperation_ReplaceClip);
#endif /* XPAINTER_CLIP_ON */
    xcv_layout(cv, &titleR, &plotR, &legendR);
    /* 绘图区同步到模型（对标 QChart::plotArea；变化时发 plotAreaChanged）。 */
    XChart_setPlotArea(cv->m_chart, &(XRectF){ (float)plotR.x, (float)plotR.y,
                                               (float)plotR.width,
                                               (float)plotR.height });
    XRect_init(&bounds, 0, 0, XWidget_width((XWidget*)cv),
               XWidget_height((XWidget*)cv));
#if XCHARTVIEW_STATIC_LAYER_ON
    /* ===== 静态层：指纹命中 blit / 未命中重建（§10.2 Phase B）。 ===== */
    XCV_PROF_BEGIN();
    staticFp = xcv_staticFingerprint(cv);
    XCV_PROF_END(profFpUs);
    /* 层可用前提：背景可见（背景覆盖全控件时层内容与目标既有像素无关，
     * source-over 结合律保证回贴=直画）；背景关闭时直画结果依赖目标
     * 历史像素，层无法复现，保持直画（计时计入 rebuild 段：静态内容
     * 渲染本就是"无层重建"，两配置剖析口径一致）。 */
    layerHit = cv->m_chart->m_backgroundVisible &&
               bounds.width > 0 && bounds.height > 0 &&
               !g_xcvLayerBypass; /* A/B 旁路（回归位一致断言用）。 */
    if (layerHit) {
        /* 入口失效比对：resize 事件即时清 m_staticValid，此处再按指纹
         * 兜底（尺寸/格式变化的离屏场景、模型外观字段变化都在此命中
         * 重建）。 */
        layerHit = cv->m_staticValid && cv->m_staticFp == staticFp &&
                   !XImage_isNull(&cv->m_staticLayer) &&
                   XImage_width(&cv->m_staticLayer) == bounds.width &&
                   XImage_height(&cv->m_staticLayer) == bounds.height &&
                   XImage_format(&cv->m_staticLayer) ==
                       XImage_format(image);
        if (!layerHit) {
            XCV_PROF_BEGIN();
            layerHit = xcv_staticLayerRebuild(cv, &bounds, &titleR, &plotR,
                                              XImage_format(image));
            XCV_PROF_END(profRebuildUs);
            if (layerHit) {
                cv->m_staticFp = staticFp;
                cv->m_staticValid = true;
            }
        }
    }
    if (layerHit) {
        XCV_PROF_BEGIN();
        /* 层在绘制器坐标 (0,0) 整幅落位：绘制器已 translate 控件
         * paintOffset，裁剪处于脏区（受 dirty/clip 约束；全图渲染即
         * 无脏区裁剪整幅 blit）。光栅引擎对平移+矩形裁剪的 drawImage
         * 走按行 blit 快路径。 */
        XPainter_drawImage(&painter, &cv->m_staticLayer, 0, 0);
        XCV_PROF_END(profBlitUs);
    } else
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    {
        /* 直画回退：STATIC_LAYER=0 时与既有管线逐位一致（五件套提取为
         * 与层重建共用的 xcv_paintStaticContent，操作序列不变）；层
         * 不可用/重建失败同样到达此处。 */
        XCV_PROF_BEGIN();
        xcv_paintStaticContent(cv, &painter, &bounds, &titleR, &plotR,
                               dirty);
        XCV_PROF_END(profRebuildUs);
    }
    /* 序列域裁剪：样条过冲/散点越界不得溢出绘图区（对标 Qt Charts
     * 的 domain 裁剪语义）；与脏区取交集（无脏区时等效原 ReplaceClip）。
     * XPAINTER_CLIP_ON=0 的裁剪构建下不做裁剪。 */
#if XPAINTER_CLIP_ON
    XPainter_setClipRect(&painter, &plotR, XPainterClipOperation_IntersectClip);
#endif /* XPAINTER_CLIP_ON */
    /* 序列段：绘图区五类序列（线/样条/面积/柱/散点）照旧现绘（plot 裁剪
     * 语义不变）。
     * P0-5（2026-09-25）series 段脏区早退：本段五种序列的落笔已被上方
     * 裁剪链约束在 dirty∩plotR（入场 ReplaceClip=dirty，此处
     * IntersectClip=plotR），故 dirty 与 plotR 不相交时整段跳过输出逐位
     * 不变——稳态小脏区刷新（脏区落在标题/图例/悬浮层，绘图区外）不再
     * 为脏区外序列做点映射与栅格化。边界：dirty=NULL（renderToImage 全
     * 图离屏）与全画布脏区（整帧/首显/resize，必与 plotR 相交）均不早退。
     * 坐标空间：dirty 为 paintEvent 控件本地坐标，plotR 由 xcv_layout
     * 按控件宽高生成，同空间求交（与 xcv_paintStaticContent 内对
     * bounds/plotR 的既有求交同口径）。饼图在图例段现绘（绘图域外自由
     * 度），不隶属本段，不受影响。开关 XGUI_CHART_DIRTY_CULL=0 回退；
     * XPAINTER_CLIP_ON=0 构建无裁剪链佐证，剔除不编译、行为不变。 */
    {
        bool seriesCulled = false;
#if XPAINTER_CLIP_ON
        if (dirty && xcv_dirtyCullEnabled() &&
            !XRect_intersects(&plotR, dirty))
            seriesCulled = true;
#endif /* XPAINTER_CLIP_ON */
        XCV_PROF_BEGIN();
        if (!seriesCulled) {
            xcv_paintLines(cv, &painter, &plotR);
            xcv_paintSpline(cv, &painter, &plotR);
            xcv_paintArea(cv, &painter, &plotR);
            xcv_paintBars(cv, &painter, &plotR);
            xcv_paintBoxPlot(cv, &painter, &plotR);
            xcv_paintCandlestick(cv, &painter, &plotR);
            xcv_paintScatter(cv, &painter, &plotR);
        }
        XCV_PROF_END(profSeriesUs);
    }
    /* 图例+其余段：clip 恢复/饼图/图例/橡皮筋（饼图是数据动态部分且
     * 需绘图域外自由度，归入本段计时）。 */
    XCV_PROF_BEGIN();
#if XPAINTER_CLIP_ON
    /* 恢复脏区裁剪（饼图/图例/橡皮筋不被绘图域限制）；全图渲染保持 NoClip。 */
    if (dirty)
        XPainter_setClipRect(&painter, dirty,
                             XPainterClipOperation_ReplaceClip);
    else
        XPainter_setClipRect(&painter, &plotR,
                             XPainterClipOperation_NoClip);
#endif /* XPAINTER_CLIP_ON */
    if (cv->m_chart->m_pieSeries)
        xcv_paintPie(cv, &painter, &plotR);
#if XCHARTVIEW_STATIC_LAYER_ON
    /* 图例段（保留缓存一期，XGUI_CHART_STATIC_CACHE=1，默认关）：瓦片
     * 命中/惰性重建后一次 drawImage 贴回。z 序=直画图例（序列/饼图之
     * 上、橡皮筋之下），over 结合律保证贴回=直画；瓦片区横=图例区起点
     * 到控件右缘、纵=区高+TOP_SLACK+SLACK（字形盒可越过区底界/首行
     * 基线锚使顶带上探区顶之上，见 XCV_LEGEND_TILE_TOP_SLACK 注），
     * 脏区与瓦片区不相交整段跳过（稳态小脏区帧零图例成本，与 series
     * 段早退同纪律；命中贴回/重建都受此门控，重建惰性发生=下次可见帧）。
     * 逐位一致 gate：图例内容含半透明色（alpha<255）时预乘中间存储的
     * 两次舍入可差 ±1/通道（t218c 12px），xcv_legendTileContentOpaque
     * 不满足即回退直画（逐位=无瓦片现状）。
     * 失效从粗：指纹（图例可见性+序列名/色+主题+调色板+字体）或
     * m_legendValid（resize/updateChart/setChart 整体失效）任一不满足
     * 即重建。缓存关/A-B 旁路/半透明内容/瓦片不可用回退既有逐项现绘
     * （逐位=今天）。
     * 计时：瓦片重建与贴回计入 legend 段（profLegendUs），不新增探针、
     * 不嵌套，XCV_PROF 五段口径与输出格式不变。 */
    if (cv->m_chart->m_legend && XLegend_isVisible(cv->m_chart->m_legend)) {
        bool legendPainted = false;
        if (xcv_staticCacheEnabled() && !g_xcvLayerBypass &&
            legendR.x >= 0 && xcv_legendTileContentOpaque(cv)) {
            int tileW = bounds.width - legendR.x;
            int tileH = legendR.height + XCV_LEGEND_TILE_TOP_SLACK +
                        XCV_LEGEND_TILE_SLACK;
            XRect zone;
            /* 瓦片区顶边随 TOP_SLACK 上移（首行字形墨迹可达区之上，
             * 见 XCV_LEGEND_TILE_TOP_SLACK 注）；脏区与瓦片区不相交
             * 整段跳过的门控口径随之对齐（含字形顶带的小脏区不再漏判）。 */
            XRect_init(&zone, legendR.x, legendR.y - XCV_LEGEND_TILE_TOP_SLACK,
                       tileW, tileH);
            if (!dirty || XRect_intersects(dirty, &zone)) {
                bool tileHit =
                    cv->m_legendValid && cv->m_legendFp == staticFp &&
                    !XImage_isNull(&cv->m_legendLayer) &&
                    XImage_width(&cv->m_legendLayer) == tileW &&
                    XImage_height(&cv->m_legendLayer) == tileH &&
                    XImage_format(&cv->m_legendLayer) ==
                        XImage_format(image);
                if (!tileHit) {
                    tileHit = xcv_legendLayerRebuild(cv, &legendR, tileW,
                                                     tileH,
                                                     XImage_format(image));
                    if (tileHit) {
                        cv->m_legendFp = staticFp;
                        cv->m_legendValid = true;
                    }
                }
                if (tileHit) {
                    /* 瓦片在绘制器坐标 (legendR.x, legendR.y-TOP_SLACK)
                     * 整幅落位（与重建 translate 同一原点，首行字形顶带
                     * 随 TOP_SLACK 入瓦）：绘制器已 translate 控件
                     * paintOffset，裁剪处于脏区（同静态层 blit 的落位/
                     * 约束纪律）。 */
                    XPainter_drawImage(&painter, &cv->m_legendLayer,
                                       legendR.x,
                                       legendR.y - XCV_LEGEND_TILE_TOP_SLACK);
                    legendPainted = true;
                }
            }
        }
        if (!legendPainted)
            xcv_paintLegend(cv, &painter, &legendR, dirty);
    }
#else /* XCHARTVIEW_STATIC_LAYER_ON */
    /* 图例可见性统一走 XLegend_isVisible（XChart 没有 m_legendVisible
     * 字段——此分支此前无法编译，属裁剪构型下的历史笔误）。 */
    if (cv->m_chart->m_legend && XLegend_isVisible(cv->m_chart->m_legend))
        xcv_paintLegend(cv, &painter, &legendR, dirty);
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    /* 框选橡皮筋：拖拽中叠加半透明矩形 + 实线边框（对标 Qt 橡皮筋观感）。 */
    if (cv->m_dragging) {
        XRect* r = &cv->m_dragRect;
        if (r->width > 0 && r->height > 0) {
            XPainter_setBrush(&painter, 0x402090FFu);
            XPainter_fillRect(&painter, r, 0x402090FFu);
            XPainter_setPen(&painter, 0xFF2090FFu);
            XPainter_drawRect(&painter, r);
        }
    }
    XCV_PROF_END(profLegendUs);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
#if XCHARTVIEW_PROFILE
    xcv_profileFrame(profFpUs, profBlitUs, profRebuildUs,
                     profSeriesUs, profLegendUs);
#endif /* XCHARTVIEW_PROFILE */
    return true;
}

/** @brief paintEvent：取事件脏区委托离屏渲染管线（脏区外不重绘）。 */
static void VX_chartView_paintEvent(XWidget* self, XEvent* event)
{
    XChartView* cv = (XChartView*)self;
    XImage* image;
    XRect dirty;
    if (!cv || !event) return;
    image = XWidget_paintImage(self);
    if (!image) return;
    if (XEvent_type(event) == XEVENT_TYPE_PAINT) {
        dirty = XPaintEvent_rect((const XPaintEvent*)event);
        xcv_renderToImage(cv, image, &dirty);
    }
    else {
        xcv_renderToImage(cv, image, NULL);
    }
}

bool XChartView_renderToImage(XChartView* self, XImage* image)
{
    return xcv_renderToImage(self, image, NULL);
}

/* ==================== 框选缩放交互（对标 QChartView 鼠标语义） ==================== */

/** @brief 按下处理（虚表入口，定义见下）。 */
static void VX_chartView_mousePressEvent(XWidget* self, XEvent* event);
/** @brief 移动处理（虚表入口，定义见下）。 */
static void VX_chartView_mouseMoveEvent(XWidget* self, XEvent* event);
/** @brief 抬起处理（虚表入口，定义见下）。 */
static void VX_chartView_mouseReleaseEvent(XWidget* self, XEvent* event);
/** @brief 双击处理（虚表入口，定义见下）。 */
static void VX_chartView_mouseDoubleClickEvent(XWidget* self, XEvent* event);
/** @brief 滚轮处理（虚表入口，定义见下）。 */
static void VX_chartView_wheelEvent(XWidget* self, XEvent* event);
#if XGESTURE_ON
/** @brief 手势处理（虚表入口，定义见下；捏合缩放/平移，触屏交互）。 */
static void VX_chartView_gestureEvent(XWidget* self, XEvent* event);
#endif /* XGESTURE_ON */
/** @brief 析构处理（虚表入口，定义见下）。不随 STATIC_LAYER 裁剪：
 *         自有 m_chart 的释放（见定义处注释）在任何编译配置下都必须
 *         挂入虚表。 */
static void VX_chartView_deinit(XChartView* self);

/** @brief 尺寸变化：静态层失效（§10.2 失效挂钩；层画布在新尺寸首帧
 *         重建，尺寸/格式比对在 renderToImage 入口兜底）。图例瓦片随
 *         瓦片区（随尺寸联动）一并整体失效（保留缓存一期粗失效口径；
 *         开关关时瓦片闲置，仅布尔清零、零行为变化）。
 *  @note  [绘图区发布 2026-11-03] 同时把新尺寸算出的绘图区发布到模型
 *         （xcv_layout 内部写 chart->m_plotArea）：绘图区是模型侧
 *         plotArea/mapToValue 的唯一来源，拖拽平移/手势平移/光标锚点
 *         换算都读它——尺寸一变即发布，模型与视图保持同源（首次绘制
 *         前也成立：无头/探针场景无绘制事件）。 */
static void VX_chartView_resizeEvent(XWidget* self, XEvent* event)
{
#if XCHARTVIEW_STATIC_LAYER_ON
    XChartView* cv = (XChartView*)self;
    if (cv) {
        cv->m_staticValid = false;
        cv->m_legendValid = false;
    }
#else
    (void)self;
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    (void)event;
    xcv_layout((const XChartView*)self, NULL, NULL, NULL);  /* 发布绘图区 */
}

/** @brief 析构：释放自有图表模型与静态层/图例瓦片画布（§8.0g 逐套
 *         deinit 纪律）。 */
static void VX_chartView_deinit(XChartView* self)
{
    if (!self) return;
    /* 自有 m_chart（XChartView_init 分配；setChart 转移所有权，头文件
     * 契约「内部拥有」）必须随视图释放：此前析构不释放，窗口/对话框
     * 关闭、视图重建轮换即泄漏图表连带双轴与标题/标签字符串（约
     * 1.2KB/次）。释放方式与 XChartView_setChart 对旧模型的释放同型；
     * 置 NULL 防悬垂。本重载此前整体在 XCHARTVIEW_STATIC_LAYER_ON 内，
     * =0 裁剪构建连注册都没有，图表必然泄漏——故移出该开关（仅层画布
     * 两行留在开关内：字段本身随头文件裁剪）。 */
    if (self->m_chart) {
        XClassDelete(self->m_chart);
        self->m_chart = NULL;
    }
#if XCHARTVIEW_STATIC_LAYER_ON
    XClassDeinit(&self->m_staticLayer);
    XClassDeinit(&self->m_legendLayer);
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

XVtable* XChartView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XChartView)    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VX_chartView_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VX_chartView_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VX_chartView_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VX_chartView_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent, VX_chartView_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent, VX_chartView_mouseDoubleClickEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent, VX_chartView_wheelEvent);
#if XGESTURE_ON
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_GestureEvent, VX_chartView_gestureEvent);
#endif /* XGESTURE_ON */
    /* 析构重载不随 STATIC_LAYER 裁剪：m_chart 的释放依赖它（定义处注释）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_chartView_deinit);
    return XVTABLE_DEFAULT;
}

/* ==================== 框选缩放交互（对标 QChartView 鼠标语义） ==================== */

/**
 * @brief 把当前两轴域压入缩放栈（供框选缩放复用 zoomOut/zoomReset 语义）。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 */
static void xcv_pushCurrentDomain(XChartView* self)
{
    XChart* chart;
    XRectF* grown;
    int newCap;
    double xmin;
    double xmax;
    if (!self || !self->m_chart) return;
    chart = self->m_chart;
    if (!chart->m_axisXAny || !chart->m_axisYAny) return;
    if (!XChart_xRange(chart, &xmin, &xmax)) return;
    if (chart->m_zoomCount >= chart->m_zoomCapacity) {
        newCap = chart->m_zoomCapacity > 0 ? chart->m_zoomCapacity * 2 : 8;
        grown = (XRectF*)XMalloc_System(sizeof(XRectF) * (size_t)newCap);
        if (!grown) return;
        if (chart->m_zoomStack) {
            XMemcpy(grown, chart->m_zoomStack,
                   sizeof(XRectF) * (size_t)chart->m_zoomCapacity);
            XFree_System(chart->m_zoomStack);
        }
        chart->m_zoomStack = grown;
        chart->m_zoomCapacity = newCap;
    }
    chart->m_zoomStack[chart->m_zoomCount].x = (float)xmin;
    chart->m_zoomStack[chart->m_zoomCount].y =
        (float)chart->m_axisYAny->m_min;
    chart->m_zoomStack[chart->m_zoomCount].width = (float)(xmax - xmin);
    chart->m_zoomStack[chart->m_zoomCount].height =
        (float)(chart->m_axisYAny->m_max - chart->m_axisYAny->m_min);
    ++chart->m_zoomCount;
}

/**
 * @brief 发射 viewportChanged 信号（用户交互改变视口；参数列表由信号槽
 *        机制接管，勿在此释放）。
 *
 * @param self   目标视图指针。
 * @param reason 视口变更原因（XChartView_ViewportChange）。
 * @return 无返回值。
 */
static void xcv_emitViewportChanged(XChartView* self, int reason)
{
    XVarList* args;
    if (!self) return;
    if (!((XObject*)self)->m_signalSlot) return;
    args = XVarList_Create(XVar(int, reason));
    if (!args) return;
    XObject_emitSignal((XObject*)self,
                       XSignal(XChartView_viewportChanged_signal),
                       args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

/**
 * @brief 视图点 → X 域锚点（滚轮缩放围绕光标用）。
 * @details 光标横向比例→X 域值；轴 reverse 时比例翻转（与 xcv_mapPoint
 *          同口径）。ratio 出参为锚点在 X 域中的相对位置（缩放前后
 *          保持该位置 ⇒ 锚点停在光标下）。
 * @param self 目标视图指针。 @param pos 视图局部坐标。 @param outAnchor 出参：锚点数据值。 @param outRatio 出参：锚点相对位置（0..1）。
 * @return 无返回值。
 */
static void xcv_cursorAnchorX(const XChartView* self, XPoint pos,
                               double* outAnchor, double* outRatio)
{
    XRect plotR;
    XAbstractAxis* ax;
    double min;
    double max;
    double w;
    double p;
    double vfrac;
    if (outAnchor) *outAnchor = 0.0;
    if (outRatio) *outRatio = 0.5;
    if (!self || !self->m_chart) return;
    ax = self->m_chart->m_axisXAny;   /* 日期时间轴时 m_axisX 为 NULL */
    if (!ax) return;
    xcv_layout(self, NULL, &plotR, NULL);
    if (plotR.width <= 0) return;
    min = ax->m_min;
    max = ax->m_max;
    w = max - min;
    if (w <= 0.0) return;
    p = (double)(pos.x - plotR.x) / (double)plotR.width;
    if (p < 0.0) p = 0.0;
    if (p > 1.0) p = 1.0;
    vfrac = ax->m_reverse ? (1.0 - p) : p;
    if (outAnchor) *outAnchor = min + vfrac * w;
    if (outRatio) *outRatio = vfrac;
}

/** @brief 命中检测：找距像素点最近的 XY 序列点（阈值 10px）。
 *  @note  [映射基准=绘图区] 必须用 xcv_layout 算出的绘图区矩形做映射，
 *         才能与 xcv_paintLines/xcv_mapPoint 的落笔位置重合，进而与用户
 *         鼠标位置对应。此前按**整个控件矩形**映射（从 (0,0) 起算），
 *         命中点整体偏移一个左边距/上边距，悬停气泡落在错误位置甚至
 *         永远命中不到（绘图区左上留白 48/34px 远超 10px 阈值）。 */
static XAbstractSeries* xcv_hitTest(XChartView* self, int px, int py,
                                    int* outIndex, double* outX, double* outY)
{
    XChart* chart;
    int si;
    int pi;
    int best = -1;
    XAbstractSeries* bestS = NULL;
    int bestDist = 10 * 10;
    double bestX = 0.0;
    double bestY = 0.0;
    XRect plotR;
    if (!self || !self->m_chart) return NULL;
    chart = self->m_chart;
    xcv_layout(self, NULL, &plotR, NULL);
    for (si = 0; si < chart->m_lineCount; ++si) {
        XLineSeries* ls = chart->m_lineSeries[si];
        if (!XAbstractSeries_isVisible((XAbstractSeries*)&ls->m_base.m_base))
            continue;
        for (pi = 0; pi < ls->m_base.m_count; ++pi) {
            int sx; int sy; int dx; int dy; int d2;
            xcv_mapPoint(self, &plotR, ls->m_base.m_points[pi].x,
                         ls->m_base.m_points[pi].y, &sx, &sy);
            dx = sx - px; dy = sy - py;
            d2 = dx * dx + dy * dy;
            if (d2 < bestDist) {
                bestDist = d2;
                best = pi;
                bestS = (XAbstractSeries*)&ls->m_base.m_base;
                bestX = ls->m_base.m_points[pi].x;
                bestY = ls->m_base.m_points[pi].y;
            }
        }
    }
    for (si = 0; si < chart->m_scatterCount; ++si) {
        XScatterSeries* ss = chart->m_scatterSeries[si];
        if (!XAbstractSeries_isVisible((XAbstractSeries*)&ss->m_base.m_base))
            continue;
        for (pi = 0; pi < ss->m_base.m_count; ++pi) {
            int sx; int sy; int dx; int dy; int d2;
            xcv_mapPoint(self, &plotR, ss->m_base.m_points[pi].x,
                         ss->m_base.m_points[pi].y, &sx, &sy);
            dx = sx - px; dy = sy - py;
            d2 = dx * dx + dy * dy;
            if (d2 < bestDist) {
                bestDist = d2;
                best = pi;
                bestS = (XAbstractSeries*)&ss->m_base.m_base;
                bestX = ss->m_base.m_points[pi].x;
                bestY = ss->m_base.m_points[pi].y;
            }
        }
    }
    for (si = 0; si < chart->m_splineCount; ++si) {
        XSplineSeries* ss = chart->m_splineSeries[si];
        if (!XAbstractSeries_isVisible((XAbstractSeries*)&ss->m_base.m_base.m_base))
            continue;
        for (pi = 0; pi < ss->m_base.m_base.m_count; ++pi) {
            int sx; int sy; int dx; int dy; int d2;
            xcv_mapPoint(self, &plotR, ss->m_base.m_base.m_points[pi].x,
                         ss->m_base.m_base.m_points[pi].y, &sx, &sy);
            dx = sx - px; dy = sy - py;
            d2 = dx * dx + dy * dy;
            if (d2 < bestDist) {
                bestDist = d2;
                best = pi;
                bestS = (XAbstractSeries*)&ss->m_base.m_base.m_base;
                bestX = ss->m_base.m_base.m_points[pi].x;
                bestY = ss->m_base.m_base.m_points[pi].y;
            }
        }
    }
    if (bestS) {
        *outIndex = best;
        *outX = bestX;
        *outY = bestY;
    }
    return bestS;
}

/** @brief 发射 XY 序列双 double 信号（点击/按压/释放）。 */
static void xcv_emitXySignal(XAbstractSeries* series, size_t signal,
                             double x, double y)
{
    double vx = x;
    double vy = y;
    XVarList* args = XVarList_Create(XVar(double, vx), XVar(double, vy));
    if (!args) return;
    if (series && ((XObject*)series)->m_signalSlot)
        XObject_emitSignal((XObject*)series, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    else
        XVarList_delete(args);
}

/** @brief 发射 XY 序列 hovered 信号（x, y, state）。 */
static void xcv_emitHoverSignal(XAbstractSeries* series, size_t signal,
                                double x, double y, bool state)
{
    double vx = x;
    double vy = y;
    int vs = state ? 1 : 0;
    XVarList* args = XVarList_Create(XVar(double, vx), XVar(double, vy),
                                     XVar(int, vs));
    if (!args) return;
    if (series && ((XObject*)series)->m_signalSlot)
        XObject_emitSignal((XObject*)series, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    else
        XVarList_delete(args);
}

/**
 * @brief 悬停状态在册校验 + 旧悬停点数据坐标恢复（R-102/R-103 合并修复）。
 *
 * 根因：
 * - R-102：悬停离开此前以硬编码 (0.0,0.0) 发射 hovered(point,false)，
 *   接收方无从得知离开点；同序列 A→B 换点也不给旧点发 false。视图
 *   结构已缓存 m_hoverSeries+m_hoverIndex，离开点坐标无需新增字段，
 *   在离开时机按「序列+下标」回查即得（对标 Qt Charts 逐点 hovered
 *   携带离开点坐标的载荷语义）。
 * - R-103：m_hoverSeries 是跨事件借用指针，序列被 removeSeries/
 *   removeAllSeries 删除后无失效联动（XChart 侧无回挂通知），下次
 *   mouseMove 会在已释放对象上发射信号（UAF）。本函数以「在册查找」
 *   兼作有效性自证：序列仍在图表三张 XY 表（line/spline/scatter，
 *   与 xcv_hitTest 同口径）中才返回坐标；查无即已删除，返回 false，
 *   调用方据此跳过离开发射并直接清悬停状态。
 *
 * @param chart  当前图表（悬停借用指针的属主）。
 * @param series 待校验的悬停序列借用指针。
 * @param index  悬停点下标。
 * @param outX   输出点 X（命中时有效）。
 * @param outY   输出点 Y（命中时有效）。
 * @return 序列在册且下标有效返回 true。
 */
static bool xcv_hoverPointData(const XChart* chart,
                               const XAbstractSeries* series, int index,
                               double* outX, double* outY)
{
    int i;
    if (!chart || !series || index < 0) return false;
    for (i = 0; i < chart->m_lineCount; ++i) {
        const XLineSeries* ls = chart->m_lineSeries[i];
        if ((const XAbstractSeries*)&ls->m_base.m_base == series) {
            if (index >= ls->m_base.m_count) return false;
            *outX = ls->m_base.m_points[index].x;
            *outY = ls->m_base.m_points[index].y;
            return true;
        }
    }
    for (i = 0; i < chart->m_splineCount; ++i) {
        const XSplineSeries* ss = chart->m_splineSeries[i];
        if ((const XAbstractSeries*)&ss->m_base.m_base.m_base == series) {
            if (index >= ss->m_base.m_base.m_count) return false;
            *outX = ss->m_base.m_base.m_points[index].x;
            *outY = ss->m_base.m_base.m_points[index].y;
            return true;
        }
    }
    for (i = 0; i < chart->m_scatterCount; ++i) {
        const XScatterSeries* cs = chart->m_scatterSeries[i];
        if ((const XAbstractSeries*)&cs->m_base.m_base == series) {
            if (index >= cs->m_base.m_count) return false;
            *outX = cs->m_base.m_points[index].x;
            *outY = cs->m_base.m_points[index].y;
            return true;
        }
    }
    return false;
}

/** @brief 橡皮筋是否启用（对标 QChartView 去掉 ClickThrough 位后的模式非空）。 */
static bool xcv_rubberBandActive(const XChartView* cv)
{
    if (!cv) return false;
    return (cv->m_rubberBand & (XChartView_RubberBand_VerticalRubberBand |
                                XChartView_RubberBand_HorizontalRubberBand |
                                XChartView_RubberBand_RectangleRubberBand)) != 0;
}

/** @brief 按下：橡皮筋模式下（且按点在绘图区内、无点击穿透命中）记录起点并抓取鼠标。 */
static void VX_chartView_mousePressEvent(XWidget* self, XEvent* event)
{
    XChartView* cv = (XChartView*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!cv || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) return;
    pos = XMouseEvent_position(me);
    /* 拖拽平移：NoRubberBand + panEnabled 时左键按下即进入平移
     * （框选模式开启时框选优先，两模式互斥）。 */
    if (!xcv_rubberBandActive(cv) && cv->m_panEnabled &&
        xcv_inPlotArea(cv, pos.x, pos.y)) {
        cv->m_panning = true;
        cv->m_panLast = pos;
        cv->m_panNotified = false;   /* 本次平移首个移动帧再发信号。 */
        XWidget_grabMouse(self);
        XEvent_accept(event);
        return;
    }
    if (!xcv_rubberBandActive(cv) ||
        !xcv_inPlotArea(cv, pos.x, pos.y)) {
        int idx;
        double hx;
        double hy;
        XAbstractSeries* hit = xcv_hitTest(cv, pos.x, pos.y,
            &idx, &hx, &hy);
        if (hit)
            xcv_emitXySignal(hit,
                (size_t)XXYSeries_pressed_signal((XXYSeries*)hit, hx, hy),
                hx, hy);
        XEvent_accept(event);
        return;
    }
    /* ClickThrough：命中可点击序列时穿透到图表（对标 Qt 6.2+）。 */
    if (cv->m_rubberBand & XChartView_RubberBand_ClickThroughRubberBand) {
        int idx;
        double hx;
        double hy;
        XAbstractSeries* hit = xcv_hitTest(cv, pos.x, pos.y,
            &idx, &hx, &hy);
        if (hit) {
            xcv_emitXySignal(hit,
                (size_t)XXYSeries_pressed_signal((XXYSeries*)hit, hx, hy),
                hx, hy);
            XEvent_accept(event);
            return;
        }
    }
    cv->m_dragging = true;
    cv->m_dragStart = pos;
    XRect_init(&cv->m_dragRect, cv->m_dragStart.x, cv->m_dragStart.y, 0, 0);
    XWidget_grabMouse(self);
    XEvent_accept(event);
}

/** @brief 移动：更新橡皮筋矩形（Vertical/Horizontal 锁轴）并重绘。 */
static void VX_chartView_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XChartView* cv = (XChartView*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!cv || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE)
        return;
    me = (XMouseEvent*)event;
    if (cv->m_panning) {
        /* 平移拖拽：鼠标位移换算为**域绝对单位**滚动（拖多少移多少）。
           时间轴模式：只平移横轴（纵轴交给应用侧自动量程）。
           注：XChart_scroll/scrollX 的入参是域绝对单位（Qt QChart::scroll
           口径），此处按「像素/绘图区宽 × 域宽」换算。
           [域宽走泛化读取] X 轴可能是日期时间轴（m_axisX 为 NULL），
           故用 XChart_xRange 取域宽，单位随轴类型（日期轴＝毫秒）。 */
        XRectF plot = XChart_plotArea(cv->m_chart);
        XPoint now = XMouseEvent_position(me);
        double xmin = 0.0;
        double xmax = 0.0;
        if (plot.width > 1.0 && cv->m_chart &&
            XChart_xRange(cv->m_chart, &xmin, &xmax)) {
            double dxAbs = -(double)(now.x - cv->m_panLast.x) / plot.width *
                           (xmax - xmin);
            if (cv->m_timeAxisMode) {
                /* 仅横轴：拖多少移多少（左右拖拽看历史）。 */
                XChart_scrollX(cv->m_chart, dxAbs);
            } else if (cv->m_chart->m_axisY) {
                double dyAbs = (double)(now.y - cv->m_panLast.y) /
                               plot.height *
                               (cv->m_chart->m_axisY->m_base.m_max -
                                cv->m_chart->m_axisY->m_base.m_min);
                /* X/Y 域同平移（拖拽语义）；增量小步滚动保持跟手。 */
                XChart_scroll(cv->m_chart, dxAbs, dyAbs);
            }
            if (!cv->m_panNotified) {
                /* 首次有效位移才报平移（纯点击不报，避免应用侧误判
                   视口被接管而停止自动跟随）。 */
                cv->m_panNotified = true;
                xcv_emitViewportChanged(cv, XChartView_ViewportChange_Pan);
            }
        }
        cv->m_panLast = now;
        XWidget_update(self);
        XEvent_accept(event);
        return;
    }
    if (!cv->m_dragging) {
        /* 悬停命中：进入/离开发射 hovered。 */
        int idx;
        double hx;
        double hy;
        XAbstractSeries* hit = xcv_hitTest(cv,
            XMouseEvent_position(me).x, XMouseEvent_position(me).y,
            &idx, &hx, &hy);
        /* 离开载荷（R-102）：先按缓存的下标回查旧悬停点数据坐标；
         * 查询兼作在册校验（R-103）——旧序列已被删除时返回 false，
         * 下面跳过离开发射（不得再触已释放对象），仅清悬停状态。 */
        {
            double leaveX = 0.0;
            double leaveY = 0.0;
            bool haveOld = false;
            if (cv->m_hovering && cv->m_hoverSeries)
                haveOld = xcv_hoverPointData(cv->m_chart,
                                             cv->m_hoverSeries,
                                             cv->m_hoverIndex,
                                             &leaveX, &leaveY);
            if (hit && (hit != cv->m_hoverSeries ||
                        idx != cv->m_hoverIndex || !cv->m_hovering)) {
                /* 同序列 A→B 换点同样先给旧点发 false（此前仅跨序列
                 * 才发，旧点永远收不到离开通知）。 */
                if (haveOld)
                    xcv_emitHoverSignal(cv->m_hoverSeries,
                        (size_t)XXYSeries_hovered_signal((XXYSeries*)cv->m_hoverSeries,
                                                         leaveX, leaveY,
                                                         false),
                        leaveX, leaveY, false);
                cv->m_hoverSeries = hit;
                cv->m_hoverIndex = idx;
                cv->m_hovering = true;
                xcv_emitHoverSignal(hit, (size_t)XXYSeries_hovered_signal((XXYSeries*)hit, hx, hy, true), hx, hy, true);
            } else if (!hit && cv->m_hovering) {
                if (haveOld)
                    xcv_emitHoverSignal(cv->m_hoverSeries,
                        (size_t)XXYSeries_hovered_signal((XXYSeries*)cv->m_hoverSeries,
                                                         leaveX, leaveY,
                                                         false),
                        leaveX, leaveY, false);
                cv->m_hoverSeries = NULL;
                cv->m_hoverIndex = -1;
                cv->m_hovering = false;
            }
        }
        XEvent_accept(event);
        return;
    }
    pos = XMouseEvent_position(me);
    {
        /* 锁轴语义（对标 QChartView::mouseMoveEvent）：
           Vertical 位缺失 → 起点 Y 锁到绘图区顶、高度=绘图区高；
           Horizontal 位缺失 → 起点 X 锁到绘图区左、宽度=绘图区宽。 */
        XRect plotR;
        int x0;
        int y0;
        int w;
        int h;
        int x1;
        int y1;
        xcv_layout(cv, NULL, &plotR, NULL);
        x0 = cv->m_dragStart.x;
        y0 = cv->m_dragStart.y;
        w = pos.x - x0;
        h = pos.y - y0;
        if (!(cv->m_rubberBand & XChartView_RubberBand_VerticalRubberBand)) {
            y0 = plotR.y;
            h = plotR.height;
        }
        if (!(cv->m_rubberBand & XChartView_RubberBand_HorizontalRubberBand)) {
            x0 = plotR.x;
            w = plotR.width;
        }
        x1 = x0 + w;
        y1 = y0 + h;
        cv->m_dragRect.x = x0 < x1 ? x0 : x1;
        cv->m_dragRect.y = y0 < y1 ? y0 : y1;
        cv->m_dragRect.width = x0 < x1 ? x1 - x0 : x0 - x1;
        cv->m_dragRect.height = y0 < y1 ? y1 - y0 : y0 - y1;
    }
    XWidget_update(self);
    XEvent_accept(event);
}

/** @brief 抬起：左键把橡皮筋矩形映射为数据域并放大；右键缩小。 */
static void VX_chartView_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XChartView* cv = (XChartView*)self;
    XMouseEvent* me;
    XAbstractAxis* ax;
    XValueAxis* ay;
    XRect plotR;
    double minX;
    double maxX;
    double minY;
    double maxY;
    double rx;
    double ry;
    if (!cv || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton &&
        XMouseEvent_button(me) != XMouseButton_RightButton)
        return;
    if (cv->m_panning) {
        /* 平移结束：释放抓取并发射 release 语义（无序列命中路径）。 */
        if (XMouseEvent_button(me) == XMouseButton_LeftButton) {
            cv->m_panning = false;
            XWidget_releaseMouse(self);
            XEvent_accept(event);
            return;
        }
    }
    if (!cv->m_dragging) {
        int idx;
        double hx;
        double hy;
        XAbstractSeries* hit = xcv_hitTest(cv,
            XMouseEvent_position(me).x, XMouseEvent_position(me).y,
            &idx, &hx, &hy);
        if (hit) {
            xcv_emitXySignal(hit,
                (size_t)XXYSeries_clicked_signal((XXYSeries*)hit, hx, hy), hx, hy);
            xcv_emitXySignal(hit,
                (size_t)XXYSeries_released_signal((XXYSeries*)hit, hx, hy), hx, hy);
        }
        XEvent_accept(event);
        return;
    }
    cv->m_dragging = false;
    XWidget_releaseMouse(self);
    ax = cv->m_chart ? cv->m_chart->m_axisXAny : NULL;   /* 日期轴时数值槽为 NULL */
    ay = cv->m_chart ? cv->m_chart->m_axisY : NULL;
    if (!ax || !ay) return;
    xcv_layout(cv, NULL, &plotR, NULL);
    minX = ax->m_min;
    maxX = ax->m_max;
    minY = ay->m_base.m_min;
    maxY = ay->m_base.m_max;
    rx = maxX - minX;
    ry = maxY - minY;
    if (rx <= 0.0 || ry <= 0.0 || plotR.width <= 0 || plotR.height <= 0)
        return;
    if (XMouseEvent_button(me) == XMouseButton_LeftButton) {
        XRect r = cv->m_dragRect;
        if (r.width < 8 || r.height < 8) {
            XWidget_update(self);
            return;
        }
        /* 锁轴模式：矩形补齐到绘图区尺寸（对标 QChartView::mouseReleaseEvent）。 */
        if (!(cv->m_rubberBand & XChartView_RubberBand_RectangleRubberBand)) {
            if (cv->m_rubberBand & XChartView_RubberBand_VerticalRubberBand) {
                r.x = plotR.x;
                r.width = plotR.width;
            } else if (cv->m_rubberBand & XChartView_RubberBand_HorizontalRubberBand) {
                r.y = plotR.y;
                r.height = plotR.height;
            }
        }
        /* 矩形端点 → 数据域（XChart::mapToValue 的布局内联实现）；
         * 轴 reverse 时按翻转映射取值（与 xcv_mapPoint 互逆），翻转后
         * 端点值序颠倒，setRange 拒绝 min>max，故先归一 min/max。 */
        {
            double v0x = ax->m_reverse
                ? maxX - (double)(r.x - plotR.x) /
                  (double)plotR.width * rx
                : minX + (double)(r.x - plotR.x) /
                  (double)plotR.width * rx;
            double v1x = ax->m_reverse
                ? maxX - (double)(r.x + r.width - plotR.x) /
                  (double)plotR.width * rx
                : minX + (double)(r.x + r.width - plotR.x) /
                  (double)plotR.width * rx;
            double v0y = ay->m_base.m_reverse
                ? minY + (double)(r.y - plotR.y) /
                  (double)plotR.height * ry
                : maxY - (double)(r.y - plotR.y) /
                  (double)plotR.height * ry;
            double v1y = ay->m_base.m_reverse
                ? minY + (double)(r.y + r.height - plotR.y) /
                  (double)plotR.height * ry
                : maxY - (double)(r.y + r.height - plotR.y) /
                  (double)plotR.height * ry;
            /* 压栈框选前的当前域（保持 zoomReset/zoomOut 语义一致）。 */
            xcv_pushCurrentDomain(cv);
            /* X 侧按轴类型分派（日期轴的域单位是毫秒）。 */
            XChart_setXRange(cv->m_chart, v0x < v1x ? v0x : v1x,
                             v0x < v1x ? v1x : v0x);
            XValueAxis_setRange(ay, v0y < v1y ? v0y : v1y,
                                v0y < v1y ? v1y : v0y);
        }
    } else if (XMouseEvent_button(me) == XMouseButton_RightButton) {
        /* 右键：缩小（锁轴模式下按半档扩展对应轴）。 */
        if (cv->m_rubberBand & XChartView_RubberBand_VerticalRubberBand) {
            double expand = ry * 0.5;
            xcv_pushCurrentDomain(cv);
            XValueAxis_setRange(ay, minY - expand, maxY + expand);
        } else if (cv->m_rubberBand & XChartView_RubberBand_HorizontalRubberBand) {
            double expand = rx * 0.5;
            xcv_pushCurrentDomain(cv);
            XChart_setXRange(cv->m_chart, minX - expand, maxX + expand);
        } else {
            XChart_zoomOut(cv->m_chart);
        }
    }
    XWidget_update(self);
    XEvent_accept(event);
}

/** @brief 双击：左键放大一档，Shift+左键复位（对标 Qt Charts 交互语义扩展）。 */
static void VX_chartView_mouseDoubleClickEvent(XWidget* self, XEvent* event)
{
    XChartView* cv = (XChartView*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!cv || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_accept(event);
        return;
    }
    pos = XMouseEvent_position(me);
    if (XMouseEvent_modifiers(me) & XKeyboardModifier_ShiftModifier) {
        XChart_zoomReset(cv->m_chart);
        xcv_emitViewportChanged(cv, XChartView_ViewportChange_Reset);
    } else if (cv->m_timeAxisMode) {
        /* 时间轴模式：双击只放大横轴（纵轴交给应用侧自动量程）。 */
        XChart_zoomX(cv->m_chart, 2.0);
        xcv_emitViewportChanged(cv, XChartView_ViewportChange_Zoom);
    } else {
        XChart_zoomIn(cv->m_chart);
        xcv_emitViewportChanged(cv, XChartView_ViewportChange_Zoom);
    }
    {
        int idx;
        double hx;
        double hy;
        XAbstractSeries* hit = xcv_hitTest(cv, pos.x, pos.y,
            &idx, &hx, &hy);
        if (hit)
            xcv_emitXySignal(hit,
                (size_t)XXYSeries_doubleClicked_signal((XXYSeries*)hit, hx, hy),
                hx, hy);
    }
    XWidget_update(self);
    XEvent_accept(event);
}

/** @brief 滚轮：普通滚动映射为域滚动（120 角度 = 5% 域宽）；Ctrl+滚轮缩放。
 *  @note  时间轴模式（趋势图口径）：滚轮＝**缩放横轴**，围绕光标处的
 *         时间值缩放（纵轴交给应用侧自动量程）；Ctrl 修饰不改变语义。 */
static void VX_chartView_wheelEvent(XWidget* self, XEvent* event)
{
    XChartView* cv = (XChartView*)self;
    XWheelEvent* we;
    if (!cv || !event || XEvent_type(event) != XEVENT_TYPE_WHEEL) return;
    we = (XWheelEvent*)event;
    {
        XPoint delta = XWheelEvent_angleDelta(we);
        XKeyboardModifiers mods = XWheelEvent_modifiers(we);
        if (cv->m_timeAxisMode) {
            /* 时间轴模式：滚轮=缩放横轴（光标锚点；纵轴不动）。 */
            double factor = 0.0;
            if (delta.y > 0) factor = 1.25;
            else if (delta.y < 0) factor = 0.8;
            if (factor > 0.0) {
                double anchor = 0.0;
                double ratio = 0.5;
                xcv_cursorAnchorX(cv, XWheelEvent_position(we),
                                  &anchor, &ratio);
                XChart_zoomXAt(cv->m_chart, factor, anchor, ratio);
                xcv_emitViewportChanged(cv, XChartView_ViewportChange_Zoom);
            }
        } else if (mods & XKeyboardModifier_ControlModifier) {
            /* Ctrl+滚轮：以绘图区中心缩放（向上放大一档，向下缩小）；
             * wheelZoomXOnly 时仅缩 X 轴（Y 域交给自动量程）。 */
            if (delta.y > 0) {
                if (cv->m_wheelZoomXOnly) XChart_zoomX(cv->m_chart, 1.25);
                else XChart_zoomIn(cv->m_chart);
            } else if (delta.y < 0) {
                if (cv->m_wheelZoomXOnly) XChart_zoomX(cv->m_chart, 0.8);
                else XChart_zoomOut(cv->m_chart);
            }
        } else {
            /* 普通滚轮＝域滚动（Qt Charts 无滚轮滚动，此为框架扩展）：
               偏移量按 Qt QChart::scroll 口径以**域绝对单位**给出——
               每 120 角度滚动 5% 域宽。域宽走泛化读取（日期轴＝毫秒）。 */
            double xmin = 0.0;
            double xmax = 0.0;
            double dxAbs = 0.0;
            if (cv->m_chart &&
                XChart_xRange(cv->m_chart, &xmin, &xmax))
                dxAbs = (double)delta.x / (120.0 * 20.0) * (xmax - xmin);
            if (cv->m_chart && cv->m_chart->m_axisY) {
                double dyAbs =
                    ((delta.y != 0) ? (double)delta.y : (double)delta.x) /
                    (120.0 * 20.0) *
                    (cv->m_chart->m_axisY->m_base.m_max -
                     cv->m_chart->m_axisY->m_base.m_min);
                XChart_scroll(cv->m_chart, dxAbs, dyAbs);
            } else if (dxAbs != 0.0) {
                XChart_scrollX(cv->m_chart, dxAbs);
            }
        }
    }
    XWidget_update(self);
    XEvent_accept(event);
}

#if XGESTURE_ON
/** @brief 手势：捏合缩放（时间轴模式＝X 轴；否则双轴）+ 平移（delta 域滚动）。
 *  @note  识别器由 setTouchGesturesEnabled 挂。单指拖拽另有一条路径：
 *         框架 touch→mouse 仿真把单指拖拽合成左键按下+移动，图表的
 *         鼠标平移分支已处理（与真实鼠标同构）——故 Pan 手势在此
 *         **只在鼠标平移未在进行时**生效，避免一路平移两遍（双倍速）。 */
static void VX_chartView_gestureEvent(XWidget* self, XEvent* event)
{
    XChartView* cv = (XChartView*)self;
    XGestureEvent* ge;
    XGestureEventType type;
    XGestureState state;
    if (!cv || !event || XEvent_type(event) != XEVENT_TYPE_GESTURE) return;
    ge = (XGestureEvent*)event;
    type = XGestureEvent_gestureType(ge);
    state = XGestureEvent_state(ge);
    if (!cv->m_touchZoom) { XEvent_ignore(event); return; }
    if (type == XGestureEventType_Pinch) {
        /* 捏合：本帧 scaleFactor 逐帧应用（Started 清累积标志，
         * Finished/Canceled 收口）。以绘图区中心为焦点缩 X（或双轴）。 */
        float factor = XGestureEvent_scaleFactor(ge);
        if (state == XGestureState_Started) {
            cv->m_pinching = true;
        } else if (state == XGestureState_Updated) {
            if (factor > 0.05f && factor < 20.0f) {
                if (cv->m_timeAxisMode || cv->m_wheelZoomXOnly)
                    XChart_zoomX(cv->m_chart, (double)factor);
                else
                    XChart_zoom(cv->m_chart, (double)factor);
                xcv_emitViewportChanged(cv, XChartView_ViewportChange_Zoom);
                XWidget_update(self);
            }
        } else if (state == XGestureState_Finished ||
                   state == XGestureState_Canceled) {
            cv->m_pinching = false;
        }
        XEvent_accept(event);
        return;
    }
    if (type == XGestureEventType_Pan) {
        /* 平移：delta（本帧增量，控件局部 px）→ 绘图区比例域滚动。
         * 单指 Pan 亦进（触屏单指拖图=桌面拖拽同语义）。 */
        XRectF plot = XChart_plotArea(cv->m_chart);
        XPoint d = XGestureEvent_delta(ge);
        if (state == XGestureState_Started)
            cv->m_panNotified = false;   /* 新一轮平移：允许再报一次信号。 */
        if (state == XGestureState_Updated && plot.width > 1.0 &&
            cv->m_chart && (d.x != 0 || d.y != 0)) {
            /* 鼠标平移已在进行（touch→mouse 仿真路径）⇒ 本手势跳过，
             * 避免同一根手指把视口平移两遍。 */
            if (!cv->m_panning) {
                double xmin = 0.0;
                double xmax = 0.0;
                double dxAbs = 0.0;
                if (XChart_xRange(cv->m_chart, &xmin, &xmax))
                    dxAbs = -(double)d.x / plot.width * (xmax - xmin);
                if (cv->m_timeAxisMode) {
                    /* 时间轴模式：只左右平移横轴。 */
                    XChart_scrollX(cv->m_chart, dxAbs);
                } else if (cv->m_chart->m_axisY) {
                    double dyAbs = (double)d.y / plot.height *
                                   (cv->m_chart->m_axisY->m_base.m_max -
                                    cv->m_chart->m_axisY->m_base.m_min);
                    XChart_scroll(cv->m_chart, dxAbs, dyAbs);
                }
                if (!cv->m_panNotified) {
                    cv->m_panNotified = true;
                    xcv_emitViewportChanged(cv, XChartView_ViewportChange_Pan);
                }
                XWidget_update(self);
            }
        }
        XEvent_accept(event);
        return;
    }
    XEvent_ignore(event);
}
#endif /* XGESTURE_ON */

void XChartView_init(XChartView* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XChartView);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_chart = XChart_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    /* 标记为占位图表（setChart 首次替换它时同步释放，见字段注释）。 */
    self->m_chartPlaceholder = (self->m_chart != NULL);
    self->m_rubberBand = XChartView_RubberBand_NoRubberBand;
#if XCHARTVIEW_STATIC_LAYER_ON
    /* 静态层画布绑定 XImage 类元数据（空图像；首帧渲染按需分配）。 */
    XImage_init(&self->m_staticLayer);
    /* 图例保留瓦片画布（XGUI_CHART_STATIC_CACHE=1 才启用；空图像，
     * 首个可见帧按需分配）。 */
    XImage_init(&self->m_legendLayer);
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    XWidget_resize((XWidget*)self, 320, 240);
}

XChartView* XChartView_create_ex(XMemoryType memory, XWidget* parent,
                                 XWidgetFlags flags)
{
    XChartView* self = (XChartView*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XChartView_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

XChart* XChartView_chart(const XChartView* self)
{ return self ? self->m_chart : NULL; }

void XChartView_setChart(XChartView* self, XChart* chart)
{
    if (!self || chart == self->m_chart) return;
    if (self->m_chart) {
        /* 占位图表（init 预建、从未装入过用户图表）无外部引用、不可能
           处于发射帧内，同步删除即可。若也走 deleteLater，无事件循环
           场景（无头导出/探针/单测）该事件永不兑现 → 每次 setChart 泄漏
           一个空图表（实测 2990B/轮）。 */
        if (self->m_chartPlaceholder)
            XClassDelete(self->m_chart);
        else
            /* 旧图表的系列 hovered/clicked 等 Direct 发射链可能在途（用户
               槽内换图表时正处发射帧）；同步删会在发射帧返回途中释放结构
               体。悬停状态仍同步清除（R-103 根因不变），结构体延迟回收。 */
            XObject_deleteLater((XObject*)self->m_chart);
    }
    /* 新装入的图表由用户经 setChart 交入（可能处于发射帧内），一律按
     * 非占位处置，故标记清零。 */
    self->m_chartPlaceholder = false;
    /* 根因（R-103）：setChart 删除旧图表（连带全部序列）后，跨事件
     * 借用的 m_hoverSeries 即悬垂——对标 Qt Charts「交互项随序列删除
     * 即时销毁」，删除属主图表时同步清悬停状态；removeSeries 路径的
     * 失效由 mouseMove 侧 xcv_hoverPointData 在册校验兜底。 */
    self->m_hoverSeries = NULL;
    self->m_hoverIndex = -1;
    self->m_hovering = false;
    self->m_chart = chart;
#if XCHARTVIEW_STATIC_LAYER_ON
    /* 保留缓存一期粗失效（XGUI_CHART_STATIC_CACHE=1，默认关）：set
     * model 整体失效两画布，下帧惰性重建；开关关本段不编译、语义零
     * 变化（既有路径靠指纹比对失效，不受影响）。 */
    if (xcv_staticCacheEnabled()) {
        self->m_staticValid = false;
        self->m_legendValid = false;
    }
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    XWidget_update((XWidget*)self);
}

void XChartView_setRubberBand(XChartView* self, XChartView_RubberBands rubberBands)
{
    if (!self) return;
    self->m_rubberBand = rubberBands;
    self->m_dragging = false;
}

XChartView_RubberBands XChartView_rubberBand(const XChartView* self)
{
    return self ? self->m_rubberBand
                : XChartView_RubberBand_NoRubberBand;
}

void XChartView_setPanEnabled(XChartView* self, bool enabled)
{
    if (!self) return;
    self->m_panEnabled = enabled;
    if (!enabled) self->m_panning = false;
}

bool XChartView_panEnabled(const XChartView* self)
{
    return self ? self->m_panEnabled : false;
}

void XChartView_setWheelZoomXOnly(XChartView* self, bool xAxisOnly)
{
    if (!self) return;
    self->m_wheelZoomXOnly = xAxisOnly;
}

bool XChartView_wheelZoomXOnly(const XChartView* self)
{
    return self ? self->m_wheelZoomXOnly : false;
}

void XChartView_setTouchGesturesEnabled(XChartView* self, bool enabled)
{
#if XGESTURE_ON
    if (!self || self->m_touchZoom == enabled) return;
    self->m_touchZoom = enabled;
    if (enabled) {
        /* 挂捏合+平移识别器（对象由视图拥有，deinit 释放；订阅即把
         * 识别器 target 绑到本控件——触摸帧沿父链分发到持有者）。 */
        XGestureRecognizer* pinch = (XGestureRecognizer*)
            XPinchGestureRecognizer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                              (XObject*)self);
        XGestureRecognizer* pan = (XGestureRecognizer*)
            XPanGestureRecognizer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            (XObject*)self);
        if (pinch) XWidget_grabGesture(&self->m_base, pinch);
        if (pan) XWidget_grabGesture(&self->m_base, pan);
    } else {
        XWidget_clearGestureRecognizers(&self->m_base);
    }
#else
    (void)self; (void)enabled;
#endif /* XGESTURE_ON */
}

bool XChartView_touchGesturesEnabled(const XChartView* self)
{
    return self ? self->m_touchZoom : false;
}

void XChartView_setTimeAxisMode(XChartView* self, bool enabled)
{
    if (!self) return;
    self->m_timeAxisMode = enabled;
}

bool XChartView_timeAxisMode(const XChartView* self)
{
    return self ? self->m_timeAxisMode : false;
}

void* XChartView_viewportChanged_signal(XChartView* self, int reason)
{
    (void)self;
    (void)reason;
    return (void*)(size_t)XChartView_viewportChanged_signal;
}

void XChartView_updateChart(XChartView* self)
{
#if XCHARTVIEW_STATIC_LAYER_ON
    /* 保留缓存一期粗失效（XGUI_CHART_STATIC_CACHE=1，默认关）：数据/
     * 模型变化整体失效两画布，下帧惰性重绘（指纹契约刻意不含数据点与
     * 饼图切片标签，图例入瓦片后其变化靠本粗失效兜底）。开关关本段不
     * 编译，既有路径零开销零语义变化；交互帧（框选拖拽等）走
     * XWidget_update 不经此处，缓存不受影响。 */
    if (self && xcv_staticCacheEnabled()) {
        self->m_staticValid = false;
        self->m_legendValid = false;
    }
#endif /* XCHARTVIEW_STATIC_LAYER_ON */
    if (self) XWidget_update((XWidget*)self);
}

#endif /* XCHARTS_ON */

#endif /* XGUI_ON */
